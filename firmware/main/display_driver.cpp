#include "display_driver.hpp"
#include "display_frame.hpp"
#include "display_shutdown.hpp"
#include "display_partial_protocol.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "soc/gpio_struct.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"


namespace {
constexpr gpio_num_t MOSI = GPIO_NUM_4, SCLK = GPIO_NUM_5, CS = GPIO_NUM_10;
constexpr gpio_num_t DC = GPIO_NUM_9, RST = GPIO_NUM_6, PANEL_BUSY = GPIO_NUM_38;
constexpr uint32_t E6_FRAME_BYTES = 172800;
constexpr uint32_t GDEY_GRAY4_FRAME_BYTES = 96000;
constexpr uint32_t GDEY_GRAY4_PLANE_BYTES = 48000;
constexpr uint32_t PIXELS_PER_PLANE_BYTE = 8;
constexpr size_t SPI_CHUNK_BYTES = 64; // Hardware FIFO; no DMA or PSRAM transactions.
constexpr int SPI_CLOCK_HZ = 2000000; // Early Arduino demo: MSBFIRST, SPI_MODE0.
spi_device_handle_t panel_spi = nullptr;
bool pins_ready = false;
std::atomic<uint32_t> panel_generation{0};
SemaphoreHandle_t display_mutex = nullptr;
portMUX_TYPE detection_mux = portMUX_INITIALIZER_UNLOCKED;
DisplayDetection last_detection{};
void pause_ms(uint32_t ms) { vTaskDelay(std::max<TickType_t>(1, pdMS_TO_TICKS(ms))); }
uint32_t now_ms() { return static_cast<uint32_t>(esp_timer_get_time() / 1000); }
esp_err_t configure_busy_input(bool reset_pad) {
    if (reset_pad) {
        const esp_err_t reset = gpio_reset_pin(PANEL_BUSY);
        if (reset != ESP_OK) return reset;
    }
    gpio_config_t input{};
    input.pin_bit_mask = 1ULL << PANEL_BUSY;
    input.mode = GPIO_MODE_INPUT;
    input.pull_up_en = GPIO_PULLUP_ENABLE;
    input.pull_down_en = GPIO_PULLDOWN_DISABLE;
    input.intr_type = GPIO_INTR_DISABLE;
    return gpio_config(&input);
}

esp_err_t configure_panel_idle_pins() {
    // Park the complete panel bus before enabling output mode. CS high blocks
    // commands and RST low holds the controller disabled while idle; static-low
    // SCLK/MOSI prevent floating bus edges from looking like traffic. An
    // explicit display transaction releases reset in initialize_transport().
    esp_err_t result = gpio_set_level(CS, 1);
    if (result != ESP_OK) return result;
    if ((result = gpio_set_level(DC, 0)) != ESP_OK ||
        (result = gpio_set_level(RST, 0)) != ESP_OK ||
        (result = gpio_set_level(SCLK, 0)) != ESP_OK ||
        (result = gpio_set_level(MOSI, 0)) != ESP_OK) return result;

    gpio_config_t pins{};
    pins.pin_bit_mask = (1ULL << CS) | (1ULL << DC) | (1ULL << RST) |
                        (1ULL << SCLK) | (1ULL << MOSI);
    pins.mode = GPIO_MODE_OUTPUT;
    pins.pull_up_en = GPIO_PULLUP_DISABLE;
    pins.pull_down_en = GPIO_PULLDOWN_DISABLE;
    pins.intr_type = GPIO_INTR_DISABLE;
    result = gpio_config(&pins);
    if (result == ESP_OK) {
        ESP_LOGI("display", "Panel bus parked idle without SPI/refresh: CS=1 DC=0 RST=0-held SCLK=0 MOSI=0");
    }
    return result;
}

void store_detection(const DisplayDetection &detection) {
    portENTER_CRITICAL(&detection_mux);
    last_detection = detection;
    portEXIT_CRITICAL(&detection_mux);
}

esp_err_t release_spi_transport() {
    if (panel_spi) {
        const esp_err_t result = spi_bus_remove_device(panel_spi);
        if (result != ESP_OK) return result;
        panel_spi = nullptr;
    }
    if (pins_ready) {
        const esp_err_t result = spi_bus_free(SPI2_HOST);
        if (result != ESP_OK) return result;
        pins_ready = false;
    }
    return ESP_OK;
}

esp_err_t wait_ready(uint32_t timeout_ms, const char *stage);

esp_err_t wait_ready(uint32_t timeout_ms = 60000, const char *stage = "unspecified") {
    const uint32_t start = now_ms();
    uint32_t next_report_ms = 5000;
    ESP_LOGI("display", "BUSY wait begin stage=%s level=%d timeout_ms=%lu",
             stage, gpio_get_level(PANEL_BUSY), static_cast<unsigned long>(timeout_ms));
    while (gpio_get_level(PANEL_BUSY) == 0) {
        const uint32_t elapsed = now_ms() - start;
        if (elapsed >= timeout_ms) {
            ESP_LOGE("display", "BUSY stayed low for %lu ms", static_cast<unsigned long>(timeout_ms));
            return ESP_ERR_TIMEOUT;
        }
        if (elapsed >= next_report_ms) {
            ESP_LOGW("display", "BUSY wait progress stage=%s elapsed_ms=%lu level=%d",
                     stage, static_cast<unsigned long>(elapsed), gpio_get_level(PANEL_BUSY));
            next_report_ms += 5000;
        }
        pause_ms(2);
    }
    ESP_LOGI("display", "BUSY wait ready stage=%s elapsed_ms=%lu level=1",
             stage, static_cast<unsigned long>(now_ms() - start));
    return ESP_OK;
}

esp_err_t transfer(const uint8_t *bytes, size_t length, bool data, bool hold_cs = false) {
    gpio_set_level(DC, data);
    gpio_set_level(CS, 0);
    spi_transaction_t transaction{};
    transaction.length = length * 8;
    transaction.tx_buffer = bytes;
    const esp_err_t result = spi_device_polling_transmit(panel_spi, &transaction);
    if (result != ESP_OK) {
        gpio_set_level(CS, 1);
        ESP_LOGE("display", "Hardware SPI transfer failed bytes=%u err=%s",
                 unsigned(length), esp_err_to_name(result));
        return result;
    }
    if (!hold_cs) gpio_set_level(CS, 1);
    return ESP_OK;
}
esp_err_t command(uint8_t value) { return transfer(&value, 1, false); }
esp_err_t data(uint8_t value) { return transfer(&value, 1, true); }

struct ShutdownIO {
    bool command(uint8_t value) { return ::command(value) == ESP_OK; }
    bool data(uint8_t value) { return ::data(value) == ESP_OK; }
    void pause(uint32_t ms) { pause_ms(ms); }
    bool wait_power_off() { return wait_ready(1000, "power-off") == ESP_OK; }
    void park_bus() {
        gpio_set_level(CS, 1);
        // SPI retains ownership of MOSI/SCLK; mode 0 keeps the clock idle low.
        gpio_set_level(DC, 0);
        // Keep RST high. The next explicit update uses the existing hard reset.
    }
};

struct Uc8179ShutdownIO {
    bool command(uint8_t value) { return ::command(value) == ESP_OK; }
    bool data(uint8_t value) { return ::data(value) == ESP_OK; }
    void pause(uint32_t ms) { pause_ms(ms); }
    bool wait_power_off() { return wait_ready(60000, "uc8179-power-off") == ESP_OK; }
    void park_bus() {
        gpio_set_level(CS, 1);
        gpio_set_level(DC, 0);
    }
};

esp_err_t initialize_transport() {
    ++panel_generation; // Called only under the display owner lock; invalidate prior baselines.
    esp_err_t result = ESP_OK;
    if (!pins_ready) {
        gpio_config_t out{};
        out.pin_bit_mask = (1ULL << CS) | (1ULL << DC) | (1ULL << RST);
        out.mode = GPIO_MODE_INPUT_OUTPUT;
        if (gpio_config(&out) != ESP_OK) return ESP_FAIL;
        if (configure_busy_input(false) != ESP_OK) return ESP_FAIL;
        gpio_set_level(CS, 1); gpio_set_level(DC, 1); gpio_set_level(RST, 1);
        spi_bus_config_t bus{};
        bus.mosi_io_num = MOSI;
        bus.miso_io_num = -1;
        bus.sclk_io_num = SCLK;
        bus.quadwp_io_num = -1;
        bus.quadhd_io_num = -1;
        bus.max_transfer_sz = SPI_CHUNK_BYTES;
        result = spi_bus_initialize(SPI2_HOST, &bus, SPI_DMA_DISABLED);
        if (result != ESP_OK) return result;
        pins_ready = true;
    }
    if (!panel_spi) {
        spi_device_interface_config_t device{};
        device.clock_speed_hz = SPI_CLOCK_HZ;
        device.mode = 0;
        device.spics_io_num = -1; // Manual CS, continuous across the entire frame, as in demo.
        device.queue_size = 1;
        result = spi_bus_add_device(SPI2_HOST, &device, &panel_spi);
        if (result != ESP_OK) return result;
        ESP_LOGI("display", "Transport hardware SPI2 2000000Hz mode0 MSB-first; manual CS; DMA disabled");
    }
    return ESP_OK;
}

esp_err_t initialize() {
    esp_err_t result = initialize_transport();
    if (result != ESP_OK) return result;
    ESP_LOGI("display", "Panel reset pulse=1 begin");
    gpio_set_level(RST, 0); pause_ms(20);
    gpio_set_level(RST, 1); pause_ms(10);
    ESP_LOGI("display", "Panel reset pulse=1 complete");
    ESP_LOGI("display", "Panel reset pulse=2 begin");
    gpio_set_level(RST, 0); pause_ms(20);
    gpio_set_level(RST, 1); pause_ms(10);
    ESP_LOGI("display", "Panel reset pulse=2 complete");
    result = wait_ready(60000, "reset");
    if (result == ESP_OK) result = command(0xE9);
    if (result == ESP_OK) result = data(0x01);
    // With unreliable BUSY feedback, do not start RAM writes immediately after init.
    if (result == ESP_OK) pause_ms(100);
    return result;
}

esp_err_t initialize_uc8179_gray4() {
    const esp_err_t transport = initialize_transport();
    if (transport != ESP_OK) return transport;
    gpio_set_level(RST, 0);
    pause_ms(10);
    gpio_set_level(RST, 1);
    pause_ms(10);
    esp_err_t result = wait_ready(60000, "gdey-reset");
    if (result != ESP_OK) return result;

    // Good Display's official FP4G four-gray initialization sequence.
    if ((result = command(0x00)) != ESP_OK || (result = data(0x1F)) != ESP_OK) return result;
    if ((result = command(0x50)) != ESP_OK || (result = data(0x10)) != ESP_OK ||
        (result = data(0x07)) != ESP_OK) return result;
    if ((result = command(0x04)) != ESP_OK) return result;
    pause_ms(10);
    if ((result = wait_ready(60000, "gdey-power-on")) != ESP_OK) return result;
    if ((result = command(0x06)) != ESP_OK || (result = data(0x27)) != ESP_OK ||
        (result = data(0x27)) != ESP_OK || (result = data(0x18)) != ESP_OK ||
        (result = data(0x17)) != ESP_OK) return result;
    if ((result = command(0xE0)) != ESP_OK || (result = data(0x02)) != ESP_OK ||
        (result = command(0xE5)) != ESP_OK || (result = data(0x5F)) != ESP_OK) return result;
    return ESP_OK;
}

esp_err_t initialize_uc8179_mono1_full() {
    const esp_err_t transport = initialize_transport();
    if (transport != ESP_OK) return transport;
    gpio_set_level(RST, 0);
    pause_ms(10);
    gpio_set_level(RST, 1);
    pause_ms(10);
    esp_err_t result = wait_ready(60000, "gdey-mono1-reset");
    if (result != ESP_OK) return result;

    // Good Display's official full black-and-white initialization (EPD_Init),
    // not the 0xE5=0x5F four-gray waveform or 0x5A fast waveform.
    if ((result = command(0x01)) != ESP_OK || (result = data(0x07)) != ESP_OK ||
        (result = data(0x07)) != ESP_OK || (result = data(0x3F)) != ESP_OK ||
        (result = data(0x3F)) != ESP_OK) return result;
    if ((result = command(0x06)) != ESP_OK || (result = data(0x17)) != ESP_OK ||
        (result = data(0x17)) != ESP_OK || (result = data(0x28)) != ESP_OK ||
        (result = data(0x17)) != ESP_OK) return result;
    if ((result = command(0x04)) != ESP_OK) return result;
    pause_ms(100);
    if ((result = wait_ready(60000, "gdey-mono1-power-on")) != ESP_OK) return result;
    if ((result = command(0x00)) != ESP_OK || (result = data(0x1F)) != ESP_OK) return result;
    if ((result = command(0x61)) != ESP_OK || (result = data(0x03)) != ESP_OK ||
        (result = data(0x20)) != ESP_OK || (result = data(0x01)) != ESP_OK ||
        (result = data(0xE0)) != ESP_OK) return result;
    if ((result = command(0x15)) != ESP_OK || (result = data(0x00)) != ESP_OK) return result;
    if ((result = command(0x50)) != ESP_OK || (result = data(0x10)) != ESP_OK ||
        (result = data(0x07)) != ESP_OK) return result;
    if ((result = command(0x60)) != ESP_OK || (result = data(0x22)) != ESP_OK) return result;
    return ESP_OK;
}

uint8_t gray4_plane_byte(const uint8_t *frame, uint32_t plane_byte, bool low_bit_plane) {
    uint8_t packed = 0;
    const uint32_t first_pixel = plane_byte * PIXELS_PER_PLANE_BYTE;
    for (uint32_t bit = 0; bit < PIXELS_PER_PLANE_BYTE; ++bit) {
        const uint32_t pixel = first_pixel + bit;
        const uint8_t level = static_cast<uint8_t>((frame[pixel >> 2] >> (6 - ((pixel & 3) * 2))) & 0x03);
        const bool set = low_bit_plane ? (level & 0x01) != 0 : (level & 0x02) != 0;
        packed = static_cast<uint8_t>((packed << 1) | (set ? 1 : 0));
    }
    // The UC8179 RAM data is active low in the vendor demo.
    return static_cast<uint8_t>(~packed);
}

esp_err_t write_gray4_plane(const uint8_t *frame, bool low_bit_plane) {
    alignas(4) std::array<uint8_t, SPI_CHUNK_BYTES> scratch{};
    for (uint32_t written = 0; written < GDEY_GRAY4_PLANE_BYTES;) {
        const size_t count = std::min<size_t>(scratch.size(), GDEY_GRAY4_PLANE_BYTES - written);
        for (size_t i = 0; i < count; ++i) scratch[i] = gray4_plane_byte(frame, written + i, low_bit_plane);
        const esp_err_t result = transfer(scratch.data(), count, true,
                                          written + count < GDEY_GRAY4_PLANE_BYTES);
        if (result != ESP_OK) return result;
        written += count;
        if ((written % 4096) == 0) pause_ms(1);
    }
    return ESP_OK;
}

esp_err_t write_mono1_white_old_plane() {
    alignas(4) std::array<uint8_t, SPI_CHUNK_BYTES> scratch{};
    for (uint32_t written = 0; written < GDEY_GRAY4_PLANE_BYTES;) {
        const size_t count = std::min<size_t>(scratch.size(), GDEY_GRAY4_PLANE_BYTES - written);
        scratch.fill(0x00); // Official MONO1 RAM convention: 0 is white.
        const esp_err_t result = transfer(scratch.data(), count, true,
                                          written + count < GDEY_GRAY4_PLANE_BYTES);
        if (result != ESP_OK) return result;
        written += count;
        if ((written % 4096) == 0) pause_ms(1);
    }
    return ESP_OK;
}

esp_err_t write_mono1_new_plane_from_gray4(const uint8_t *frame) {
    alignas(4) std::array<uint8_t, SPI_CHUNK_BYTES> scratch{};
    for (uint32_t written = 0; written < GDEY_GRAY4_PLANE_BYTES;) {
        const size_t count = std::min<size_t>(scratch.size(), GDEY_GRAY4_PLANE_BYTES - written);
        for (size_t i = 0; i < count; ++i) {
            scratch[i] = display_frame::gray4_binary_to_mono1_byte(frame, written + i);
        }
        const esp_err_t result = transfer(scratch.data(), count, true,
                                          written + count < GDEY_GRAY4_PLANE_BYTES);
        if (result != ESP_OK) return result;
        written += count;
        if ((written % 4096) == 0) pause_ms(1);
    }
    return ESP_OK;
}
}

esp_err_t park_display_interface_idle() {
    return configure_panel_idle_pins();
}

void initialize_display_state() {
    DisplayDetection assumed_online{};
    assumed_online.checked = true;
    assumed_online.present = true;
    assumed_online.busy_present = false;
    store_detection(assumed_online);

    if (!display_mutex) display_mutex = xSemaphoreCreateMutex();
    if (!display_mutex) {
        ESP_LOGE("display", "Display operation mutex allocation failed");
    }
}

DisplayDetection get_display_detection() {
    portENTER_CRITICAL(&detection_mux);
    const DisplayDetection result = last_detection;
    portEXIT_CRITICAL(&detection_mux);
    return result;
}

esp_err_t detect_display(DisplayDetection &result) {
    result = get_display_detection();
    ESP_LOGI("display", "Screen status snapshot checked=%d assumed_online=%d",
             result.checked, result.present);
    return ESP_OK;
}

esp_err_t display_six_color(const uint8_t *frame, size_t bytes, DisplayTiming &timing) {
    if (!frame || bytes != E6_FRAME_BYTES) return ESP_ERR_INVALID_SIZE;
    if (!display_mutex || xSemaphoreTake(display_mutex, portMAX_DELAY) != pdTRUE) return ESP_ERR_INVALID_STATE;
    timing = {};
    const uint32_t started = now_ms();
    // Every initialized transaction, including early errors, reaches shutdown.
    esp_err_t result = [&]() -> esp_err_t {
    esp_err_t result = initialize();
    if (result != ESP_OK) return result;
    const uint32_t write_started = now_ms();
    ESP_LOGI("display", "Stage write frame bytes=%lu", static_cast<unsigned long>(bytes));
    if ((result = command(0x10)) != ESP_OK || (result = wait_ready(60000, "frame-command")) != ESP_OK) return result;
    alignas(4) std::array<uint8_t, SPI_CHUNK_BYTES> scratch{};
    for (uint32_t written = 0; written < E6_FRAME_BYTES;) {
        const size_t count = std::min<size_t>(scratch.size(), E6_FRAME_BYTES - written);
        memcpy(scratch.data(), frame + written, count);
        result = transfer(scratch.data(), count, true, written + count < E6_FRAME_BYTES);
        if (result != ESP_OK) break;
        written += count;
        // Keep idle tasks and radio scheduled while preserving frame CS low.
        if ((written % 4096) == 0) pause_ms(1);
    }
    if (result != ESP_OK) return result;
    timing.write_ms = now_ms() - write_started;
    ESP_LOGI("display", "Stage frame write complete bytes=%lu write_ms=%lu",
             static_cast<unsigned long>(bytes), static_cast<unsigned long>(timing.write_ms));
    ESP_LOGI("display", "Stage power-on command begin cmd=0x04");
    if ((result = command(0x04)) != ESP_OK) {
        ESP_LOGE("display", "Stage power-on command failed err=%s", esp_err_to_name(result));
        return result;
    }
    ESP_LOGI("display", "Stage power-on command sent cmd=0x04");
    // Historical PON is about 92 ms. Allow conservative settling before DRF.
    pause_ms(200);
    ESP_LOGI("display", "Stage power-on settle complete");
    if ((result = wait_ready(60000, "power-on")) != ESP_OK) return result;
    pause_ms(10);
    const uint32_t wave_started = now_ms();
    ESP_LOGI("display", "Stage refresh command begin");
    if ((result = command(0x12)) != ESP_OK || (result = data(0)) != ESP_OK) return result;
    pause_ms(10);
    const auto sample_busy = []() { return gpio_get_level(PANEL_BUSY); };
    while (gpio_get_level(PANEL_BUSY) != 0) {
        if (now_ms() - wave_started >= 1000) {
            ESP_LOGW("display", "BUSY assertion missing; holding image worker for up to 60000 ms");
            break;
        }
        if (sample_busy() == 0) break;
        pause_ms(2);
    }
    bool observed_busy = sample_busy() == 0;
    if (!observed_busy) {
        // A real ~30 s waveform was observed by the user despite a constant-high
        // input. Keep the operation exclusive for the full protection period.
        // A timer is never treated as proof that the panel finished correctly.
        while (now_ms() - wave_started < 60000) {
            if (sample_busy() == 0) { observed_busy = true; break; }
            pause_ms(10);
        }
    }
    if (!observed_busy) {
        ESP_LOGW("display", "No BUSY confirmation after 60000 ms; panel image unverified, shutting down");
        return ESP_ERR_INVALID_RESPONSE;
    }
    ESP_LOGI("display", "Refresh PANEL_BUSY asserted");
    // A late BUSY assertion must not extend the 60 s waveform safety deadline.
    const uint32_t elapsed = now_ms() - wave_started;
    if (elapsed >= 60000) return ESP_ERR_TIMEOUT;
    if ((result = wait_ready(60000 - elapsed, "refresh-complete")) != ESP_OK) return result;
    timing.waveform_ms = now_ms() - wave_started;
    return ESP_OK;
    }();
    if (pins_ready) {
        ShutdownIO io;
        const auto shutdown = shutdown_jd7601(io);
        ESP_LOGI("display", "Shutdown power_off_sent=%d ready_level=%d deep_sleep_sent=%d BUSY=%d",
                 shutdown.power_off_sent, shutdown.power_off_ready, shutdown.sleep_sent,
                 gpio_get_level(PANEL_BUSY));
        if (!shutdown.power_off_sent || !shutdown.power_off_ready || !shutdown.sleep_sent) {
            ESP_LOGE("display", "Shutdown not fully confirmed; controller commands cannot disconnect physical VCC");
            if (result == ESP_OK) result = ESP_FAIL;
        }
    }
    timing.total_ms = now_ms() - started;
    ESP_LOGI("display", "Result %s write_ms=%lu waveform_ms=%lu total_ms=%lu",
             esp_err_to_name(result),
             static_cast<unsigned long>(timing.write_ms), static_cast<unsigned long>(timing.waveform_ms),
             static_cast<unsigned long>(timing.total_ms));
    xSemaphoreGive(display_mutex);
    return result;
}

esp_err_t display_gray4(const uint8_t *frame, size_t bytes, DisplayTiming &timing, uint32_t *generation) {
    if (generation) *generation = 0;
    if (!frame || bytes != GDEY_GRAY4_FRAME_BYTES) return ESP_ERR_INVALID_SIZE;
    if (!display_mutex || xSemaphoreTake(display_mutex, portMAX_DELAY) != pdTRUE) return ESP_ERR_INVALID_STATE;
    timing = {};
    const uint32_t started = now_ms();
    const uint32_t transaction_generation = panel_generation.load() + 1;
    const bool mono1 = display_frame::gray4_frame_is_black_or_white(frame, bytes);
    const char *const mode = mono1 ? "mono1" : "gray4";
    bool refresh_command_sent = false;
    esp_err_t result = [&]() -> esp_err_t {
        esp_err_t status = mono1 ? initialize_uc8179_mono1_full() : initialize_uc8179_gray4();
        if (status != ESP_OK) return status;
        const uint32_t write_started = now_ms();
        if (mono1) {
            ESP_LOGI("display", "GDEY075T7 frame classified as mono1 source_bytes=%lu output_bytes=%lu",
                     static_cast<unsigned long>(bytes), static_cast<unsigned long>(GDEY_GRAY4_PLANE_BYTES));
            if ((status = command(0x10)) != ESP_OK || (status = write_mono1_white_old_plane()) != ESP_OK) return status;
            if ((status = command(0x13)) != ESP_OK || (status = write_mono1_new_plane_from_gray4(frame)) != ESP_OK) return status;
        } else {
            ESP_LOGI("display", "GDEY075T7 frame classified as gray4 source_bytes=%lu, planes=%lu+%lu",
                     static_cast<unsigned long>(bytes), static_cast<unsigned long>(GDEY_GRAY4_PLANE_BYTES),
                     static_cast<unsigned long>(GDEY_GRAY4_PLANE_BYTES));
            if ((status = command(0x10)) != ESP_OK || (status = write_gray4_plane(frame, true)) != ESP_OK) return status;
            if ((status = command(0x13)) != ESP_OK || (status = write_gray4_plane(frame, false)) != ESP_OK) return status;
        }
        timing.write_ms = now_ms() - write_started;
        ESP_LOGI("display", "GDEY075T7 %s RAM write complete source_bytes=%lu plane_bytes=%lu write_ms=%lu",
                 mode,
                 static_cast<unsigned long>(bytes), static_cast<unsigned long>(GDEY_GRAY4_PLANE_BYTES),
                 static_cast<unsigned long>(timing.write_ms));

        const uint32_t wave_started = now_ms();
        if ((status = command(0x12)) != ESP_OK) return status;
        refresh_command_sent = true;
        pause_ms(1); // UC8179 specifies at least 200 us after DISPLAY REFRESH.
        bool observed_busy = gpio_get_level(PANEL_BUSY) == 0;
        const uint32_t assertion_deadline = now_ms() + 1000;
        while (!observed_busy && now_ms() < assertion_deadline) {
            pause_ms(2);
            observed_busy = gpio_get_level(PANEL_BUSY) == 0;
        }
        if (!observed_busy) {
            ESP_LOGW("display", "GDEY075T7 refresh BUSY assertion not seen; observing up to 60000 ms without assuming completion");
            while (now_ms() - wave_started < 60000) {
                if (gpio_get_level(PANEL_BUSY) == 0) { observed_busy = true; break; }
                pause_ms(10);
            }
        }
        if (!observed_busy) {
            ESP_LOGE("display", "GDEY075T7 refresh not confirmed: BUSY never asserted");
            return ESP_ERR_INVALID_RESPONSE;
        }
        const uint32_t elapsed = now_ms() - wave_started;
        if (elapsed >= 60000) return ESP_ERR_TIMEOUT;
        if ((status = wait_ready(60000 - elapsed, mono1 ? "gdey-mono1-refresh-complete" : "gdey-gray4-refresh-complete")) != ESP_OK) return status;
        timing.waveform_ms = now_ms() - wave_started;
        return ESP_OK;
    }();

    if (pins_ready && result != ESP_OK) {
        // Do not issue any follow-up controller commands after a failed
        // initialization or unconfirmed waveform. In particular, a BUSY-low
        // power-on timeout must not enter a second BUSY wait for POWER_OFF.
        gpio_set_level(CS, 1);
        gpio_set_level(DC, 0);
        ESP_LOGE("display", "UC8179 transaction failed (%s, refresh_command_sent=%d); skipped shutdown commands and parked SPI bus",
                 esp_err_to_name(result), refresh_command_sent);
    } else if (pins_ready) {
        Uc8179ShutdownIO io;
        const auto shutdown = shutdown_uc8179(io);
        ESP_LOGI("display", "UC8179 shutdown power_off_sent=%d ready_level=%d deep_sleep_sent=%d BUSY=%d",
                 shutdown.power_off_sent, shutdown.power_off_ready, shutdown.sleep_sent,
                 gpio_get_level(PANEL_BUSY));
        if (!shutdown.power_off_sent || !shutdown.power_off_ready || !shutdown.sleep_sent) {
            ESP_LOGE("display", "UC8179 shutdown not fully confirmed; no physical VCC switch is available");
            if (result == ESP_OK) result = ESP_FAIL;
        }
    }
    timing.total_ms = now_ms() - started;
    if (result == ESP_OK && transaction_generation != panel_generation.load()) result = ESP_ERR_INVALID_STATE;
    if (result == ESP_OK && generation) *generation = transaction_generation;
    ESP_LOGI("display", "GDEY075T7 mode=%s result=%s write_ms=%lu waveform_ms=%lu total_ms=%lu",
             mode, esp_err_to_name(result), static_cast<unsigned long>(timing.write_ms),
             static_cast<unsigned long>(timing.waveform_ms), static_cast<unsigned long>(timing.total_ms));
    xSemaphoreGive(display_mutex);
    return result;
}

esp_err_t display_mono_demo(const uint8_t *old_frame, const uint8_t *new_frame,
                           display_diff::Windows windows, bool full,
                           uint32_t expected_generation, uint32_t &generation,
                           DisplayTiming &timing) {
    if (!new_frame || !windows.safe || !windows.count || windows.count>display_diff::max_windows || (!full && !old_frame)) return ESP_ERR_INVALID_ARG;
    for(size_t i=0;i<windows.count;++i) if(!display_diff::valid(windows.rects[i])) return ESP_ERR_INVALID_ARG;
    if (!display_mutex || xSemaphoreTake(display_mutex, pdMS_TO_TICKS(100)) != pdTRUE) return ESP_ERR_INVALID_STATE;
    timing = {}; generation = 0;
    const uint32_t started = now_ms();
    if (!full && expected_generation != panel_generation) {
        xSemaphoreGive(display_mutex);
        return ESP_ERR_INVALID_STATE;
    }
    struct IO {
        esp_err_t error = ESP_OK;
        bool command(uint8_t value) { error = ::command(value); return error == ESP_OK; }
        bool data(uint8_t value) { error = ::data(value); return error == ESP_OK; }
        bool bytes(const uint8_t *p, size_t n) {
            // Never pass PSRAM into the SPI transaction. Reuse the FIFO-sized
            // stack scratch and synchronous transfers, as in the static path.
            alignas(4) uint8_t scratch[SPI_CHUNK_BYTES];
            memcpy(scratch, p, n);
            error = transfer(scratch, n, true);
            if (++transfers % 64 == 0) pause_ms(1);
            return error == ESP_OK;
        }
        unsigned transfers = 0;
    } io;
    // initialize_transport increments exactly once. Derive from the admitted
    // generation rather than sampling after init, so a concurrent mode/profile
    // change during power-up cannot become the new accepted baseline.
    const uint32_t transaction_generation = (full ? panel_generation.load() : expected_generation) + 1;
    bool refresh_command_sent = false;
    esp_err_t result = [&]() -> esp_err_t {
        esp_err_t status;
        if (full) {
            status = initialize_uc8179_mono1_full();
        } else {
            status = initialize_transport();
            if (status != ESP_OK) return status;
            // Official EPD_Init_Part sequence, kept separate from FP4G.
            gpio_set_level(RST, 0); pause_ms(10);
            gpio_set_level(RST, 1); pause_ms(10);
            if ((status = wait_ready(60000, "demo-partial-reset")) != ESP_OK) return status;
            if (!io.command(0x00) || !io.data(0x1F) || !io.command(0x04)) return io.error;
            pause_ms(100);
            if ((status = wait_ready(60000, "demo-partial-power")) != ESP_OK) return status;
            if (!io.command(0xE0) || !io.data(0x02) || !io.command(0xE5) || !io.data(0x6E)) return io.error;
        }
        if (status != ESP_OK) return status;
        const display_diff::Rect screen{0, 0, 800, 480};
        const uint32_t write_started = now_ms();
        uint32_t partial_write_ms=0;
        if (full) {
            if (!io.command(0x10)) return io.error;
            if ((status = write_mono1_white_old_plane()) != ESP_OK) return status;
            if (!write_uc8179_mono_plane(io, 0x13, new_frame, screen)) return io.error;
        } else {
            // Reset/deep sleep may have lost controller RAM. Rehydrate BOTH
            // planes from the last confirmed image before selecting the window.
            const uint32_t restore_started=now_ms();
            if (!write_uc8179_mono_plane(io, 0x10, old_frame, screen) ||
                !write_uc8179_mono_plane(io, 0x13, old_frame, screen)) return io.error;
            // Set the partial-window interval before the per-window update loop.
            if (!io.command(0x50) || !io.data(0xA8) || !io.data(0x07)) return io.error;
            partial_write_ms+=now_ms()-restore_started;
            for(size_t i=0;i<windows.count;++i) {
                const auto window=windows.rects[i];
                const auto refresh_and_wait = [&]() -> esp_err_t {
                    const uint32_t wave_started=now_ms();
                    const int busy_before = gpio_get_level(PANEL_BUSY);
                    ESP_LOGI("display", "UC8179 refresh request window=%u/%u rect=%u,%u %ux%u busy_before=%d",
                        unsigned(i+1), unsigned(windows.count), window.x, window.y,
                        window.w, window.h,busy_before);
                    if(!io.command(0x12)) return io.error;
                    refresh_command_sent=true;
                    pause_ms(1); bool observed_busy=false;
                    while(now_ms()-wave_started<60000) {
                        if(gpio_get_level(PANEL_BUSY)==0) { observed_busy=true; break; }
                        pause_ms(2);
                    }
                    if(!observed_busy) {
                        ESP_LOGE("display", "UC8179 refresh never entered BUSY window=%u/%u elapsed_ms=%lu busy=%d",
                            unsigned(i+1), unsigned(windows.count),
                            static_cast<unsigned long>(now_ms()-wave_started), gpio_get_level(PANEL_BUSY));
                        return ESP_ERR_INVALID_RESPONSE;
                    }
                    ESP_LOGI("display", "UC8179 refresh entered BUSY window=%u/%u after_ms=%lu",
                        unsigned(i+1), unsigned(windows.count),
                        static_cast<unsigned long>(now_ms()-wave_started));
                    const uint32_t elapsed=now_ms()-wave_started;
                    if(elapsed>=60000) return ESP_ERR_TIMEOUT;
                    const esp_err_t ready=wait_ready(60000-elapsed,"demo-refresh-complete");
                    timing.waveform_ms+=now_ms()-wave_started;
                    return ready;
                };
                // Clear only the pixel-derived, byte-aligned field window,
                // then restore its target pixels from the complete new frame.
                // Refill just the selected 0x13 RAM window after setting the
                // UC8179 partial coordinates, following the vendor's EPD_Dis_Part
                // order. The full old plane remains the last confirmed baseline.
                // The caller splits around protected rectangles.
                uint32_t region_write_started=now_ms();
                if(!write_uc8179_window(io,window)||
                   !write_uc8179_mono_plane(io,0x13,old_frame,window,true))return io.error;
                partial_write_ms+=now_ms()-region_write_started;
                status=refresh_and_wait(); if(status!=ESP_OK)return status;
                region_write_started=now_ms();
                if (!write_uc8179_window(io,window) ||
                    !write_uc8179_mono_plane(io,0x13,new_frame,window)) return io.error;
                partial_write_ms+=now_ms()-region_write_started;
                status=refresh_and_wait(); if(status!=ESP_OK)return status;
                ESP_LOGI("display","Demo field window mode=clear-redraw index=%u/%u at %u,%u %ux%u",unsigned(i+1),unsigned(windows.count),window.x,window.y,window.w,window.h);
            }
        }
        timing.write_ms = full ? now_ms() - write_started : partial_write_ms;
        if(full) {
            const uint32_t wave_started = now_ms();
            if (!io.command(0x12)) return io.error;
            refresh_command_sent=true;
            pause_ms(1);
            bool observed_busy = false;
            while (now_ms() - wave_started < 60000) {
                if (gpio_get_level(PANEL_BUSY) == 0) { observed_busy = true; break; }
                pause_ms(2);
            }
            if (!observed_busy) return ESP_ERR_INVALID_RESPONSE;
            const uint32_t elapsed = now_ms() - wave_started;
            if (elapsed >= 60000) return ESP_ERR_TIMEOUT;
            if ((status = wait_ready(60000 - elapsed, "demo-refresh-complete")) != ESP_OK) return status;
            timing.waveform_ms = now_ms() - wave_started;
        }
        if (!full && !io.command(0x92)) return io.error;
        return ESP_OK;
    }();
    if (pins_ready && result != ESP_OK) {
        // Match the gray4 failure path: do not compound any failed controller
        // transaction with another power-off command and BUSY wait.
        gpio_set_level(CS, 1);
        gpio_set_level(DC, 0);
        ESP_LOGE("display", "UC8179 partial/full transaction failed (%s, refresh_command_sent=%d); skipped shutdown commands and parked SPI bus",
                 esp_err_to_name(result), refresh_command_sent);
    } else if (pins_ready) {
        Uc8179ShutdownIO shutdown_io;
        const auto shutdown = shutdown_uc8179(shutdown_io);
        ESP_LOGI("display", "UC8179 mono shutdown power_off_sent=%d power_off_ready=%d deep_sleep_sent=%d BUSY=%d",
            shutdown.power_off_sent, shutdown.power_off_ready, shutdown.sleep_sent,
            gpio_get_level(PANEL_BUSY));
        if (!shutdown.power_off_sent || !shutdown.power_off_ready || !shutdown.sleep_sent) {
            ESP_LOGE("display", "UC8179 mono sleep unconfirmed; stop automatic updates; no physical VCC switch is available");
            if(result==ESP_OK) result=ESP_FAIL;
        }
    }
    timing.total_ms = now_ms() - started;
    if (result == ESP_OK && transaction_generation != panel_generation.load()) result = ESP_ERR_INVALID_STATE;
    if (result == ESP_OK) generation = transaction_generation;
    ESP_LOGI("display", "Demo full=%d windows=%u first=%u,%u %ux%u result=%s write_ms=%lu waveform_ms=%lu total_ms=%lu generation=%lu",
        full, unsigned(windows.count), windows.rects[0].x, windows.rects[0].y, windows.rects[0].w, windows.rects[0].h, esp_err_to_name(result),
        (unsigned long)timing.write_ms, (unsigned long)timing.waveform_ms,
        (unsigned long)timing.total_ms, (unsigned long)generation);
    xSemaphoreGive(display_mutex);
    return result;
}

esp_err_t display_mono_fields(const uint8_t *old_frame, const uint8_t *new_frame,
                              const display_diff::Field *old_fields, size_t old_count,
                              const display_diff::Field *new_fields, size_t new_count,
                              const display_diff::Rect *protected_rects, size_t protected_count,
                              uint32_t expected_generation, uint32_t &generation,
                              DisplayTiming &timing) {
    generation = 0;
    timing = {};
    if (!old_frame || !new_frame || !display_baseline_current(expected_generation))
        return ESP_ERR_INVALID_STATE;
    const auto windows = display_diff::field_windows(old_frame, new_frame,
        old_fields, old_count, new_fields, new_count, protected_rects, protected_count);
    if (!windows.safe) return ESP_ERR_INVALID_STATE;
    if (!windows.count) {
        generation = expected_generation;
        return ESP_OK;
    }
    return display_mono_demo(old_frame, new_frame, windows, false,
        expected_generation, generation, timing);
}

void invalidate_display_baseline() { ++panel_generation; }
bool display_baseline_current(uint32_t generation) {
    return generation != 0 && generation == panel_generation.load();
}
