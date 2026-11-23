#include "resource_telemetry.hpp"

#include <inttypes.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

namespace resource_telemetry {
namespace {
constexpr char TAG[] = "waterline";
constexpr uint32_t INTERNAL_CAPS = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
constexpr uint32_t DMA_CAPS = MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA | MALLOC_CAP_8BIT;
constexpr uint32_t PSRAM_CAPS = MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT;

unsigned stack_free_bytes(const char *task_name) {
    TaskHandle_t task = xTaskGetHandle(task_name);
    return task ? static_cast<unsigned>(uxTaskGetStackHighWaterMark(task) * sizeof(StackType_t)) : 0;
}
} // namespace

void sample_waterline() {
    ESP_LOGI(TAG,
        "heap uptime_ms=%" PRIu64
        " internal_free=%u internal_largest=%u internal_min=%u"
        " dma_free=%u dma_largest=%u dma_min=%u"
        " psram_free=%u psram_largest=%u psram_min=%u",
        static_cast<uint64_t>(esp_timer_get_time() / 1000),
        static_cast<unsigned>(heap_caps_get_free_size(INTERNAL_CAPS)),
        static_cast<unsigned>(heap_caps_get_largest_free_block(INTERNAL_CAPS)),
        static_cast<unsigned>(heap_caps_get_minimum_free_size(INTERNAL_CAPS)),
        static_cast<unsigned>(heap_caps_get_free_size(DMA_CAPS)),
        static_cast<unsigned>(heap_caps_get_largest_free_block(DMA_CAPS)),
        static_cast<unsigned>(heap_caps_get_minimum_free_size(DMA_CAPS)),
        static_cast<unsigned>(heap_caps_get_free_size(PSRAM_CAPS)),
        static_cast<unsigned>(heap_caps_get_largest_free_block(PSRAM_CAPS)),
        static_cast<unsigned>(heap_caps_get_minimum_free_size(PSRAM_CAPS)));
    ESP_LOGI(TAG, "stack_bytes main=%u httpd=%u nimble_host=%u wifi=%u",
        stack_free_bytes("main"), stack_free_bytes("httpd"),
        stack_free_bytes("nimble_host"), stack_free_bytes("wifi"));
    ESP_LOGI(TAG, "stack_bytes component-stora=%u network-schedul=%u component-runti=%u",
        stack_free_bytes("component-stora"), stack_free_bytes("network-schedul"),
        stack_free_bytes("component-runti"));
    ESP_LOGI(TAG, "stack_bytes image_store=%u bambu-lan-state=%u",
        stack_free_bytes("image_store"), stack_free_bytes("bambu-lan-state"));
}
} // namespace resource_telemetry
