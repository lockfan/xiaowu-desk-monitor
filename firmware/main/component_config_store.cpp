#include "component_config_store.hpp"

#include <cstring>
#include "component_storage.hpp"
#include "esp_memory_utils.h"
#include "freertos/FreeRTOS.h"
#include "freertos/portmacro.h"
#include "freertos/semphr.h"

namespace component_config {
namespace store {
namespace {
constexpr char SLOT_KEYS[2][8] = {"cfg-s0", "cfg-s1"};
constexpr char SELECTOR_KEY[] = "cfg-active";
constexpr uint32_t SLOT_MAGIC = 0x31465343; // CSF1
constexpr uint32_t SELECTOR_MAGIC = 0x31534343; // CCS1
constexpr uint16_t FORMAT_VERSION = 1;

#pragma pack(push, 1)
struct SlotHeader {
    uint32_t magic;
    uint16_t version;
    uint16_t header_size;
    uint32_t revision;
    uint32_t snapshot_size;
    uint32_t snapshot_crc32;
    uint8_t slot;
    uint8_t reserved[3];
};
struct Selector {
    uint32_t magic;
    uint16_t version;
    uint8_t slot;
    uint8_t reserved;
    uint32_t revision;
    uint32_t crc32;
};
#pragma pack(pop)
static_assert(sizeof(SlotHeader) == SLOT_HEADER_BYTES);
static_assert(sizeof(Selector) == 16);

StaticSemaphore_t store_mutex_storage;
SemaphoreHandle_t store_mutex = xSemaphoreCreateMutexStatic(&store_mutex_storage);

void clear(void *ptr, size_t bytes) {
    volatile uint8_t *p = static_cast<volatile uint8_t *>(ptr);
    while (bytes--) *p++ = 0;
}

uint32_t crc32(const uint8_t *data, size_t size) {
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < size; ++i) {
        crc ^= data[i];
        for (unsigned bit = 0; bit < 8; ++bit)
            crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
    }
    return ~crc;
}

uint32_t crc32_slot(SlotHeader header, const uint8_t *snapshot, size_t size) {
    header.snapshot_crc32 = 0;
    uint32_t crc = 0xFFFFFFFFu;
    const auto update = [&crc](const uint8_t *data, size_t length) {
        for (size_t i = 0; i < length; ++i) {
            crc ^= data[i];
            for (unsigned bit = 0; bit < 8; ++bit)
                crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
        }
    };
    update(reinterpret_cast<const uint8_t *>(&header), sizeof(header));
    update(snapshot, size);
    return ~crc;
}

bool overlaps(const void *left, size_t left_size, const void *right, size_t right_size) {
    const uintptr_t left_begin = reinterpret_cast<uintptr_t>(left);
    const uintptr_t right_begin = reinterpret_cast<uintptr_t>(right);
    if (left_size > UINTPTR_MAX - left_begin || right_size > UINTPTR_MAX - right_begin)
        return true;
    const uintptr_t left_end = left_begin + left_size;
    const uintptr_t right_end = right_begin + right_size;
    return left_begin < right_end && right_begin < left_end;
}

bool malformed(esp_err_t result) {
    return result == ESP_ERR_INVALID_STATE || result == ESP_ERR_INVALID_SIZE ||
           result == ESP_ERR_INVALID_CRC;
}

esp_err_t lock_store() {
    if (!store_mutex || xSemaphoreTake(store_mutex, portMAX_DELAY) != pdTRUE)
        return ESP_ERR_TIMEOUT;
    return ESP_OK;
}
void unlock_store() { xSemaphoreGive(store_mutex); }

esp_err_t read_selector(Selector &selector, bool &found) {
    uint8_t encoded[STORAGE_ENVELOPE_BYTES + sizeof(Selector)]{};
    size_t actual = 0;
    found = false;
    esp_err_t result = component::settings_manager_read_blob_bounded(
        SELECTOR_KEY, encoded, sizeof(encoded), sizeof(Selector), sizeof(Selector), actual, found);
    if (result == ESP_OK && found) {
        std::memcpy(&selector, encoded, sizeof(selector));
        if (selector.magic != SELECTOR_MAGIC || selector.version != FORMAT_VERSION ||
            selector.slot > 1 || selector.reserved != 0 ||
            selector.crc32 != crc32(encoded, offsetof(Selector, crc32)))
            result = ESP_ERR_INVALID_CRC;
    }
    clear(encoded, sizeof(encoded));
    return result;
}

esp_err_t write_selector(uint8_t slot, uint32_t revision) {
    uint8_t encoded[STORAGE_ENVELOPE_BYTES + sizeof(Selector)]{};
    Selector selector{};
    selector.magic = SELECTOR_MAGIC;
    selector.version = FORMAT_VERSION;
    selector.slot = slot;
    selector.revision = revision;
    selector.crc32 = crc32(reinterpret_cast<const uint8_t *>(&selector),
                           offsetof(Selector, crc32));
    std::memcpy(encoded + STORAGE_ENVELOPE_BYTES, &selector, sizeof(selector));
    const esp_err_t result = component::settings_manager_write_blob(
        SELECTOR_KEY, encoded, sizeof(selector), sizeof(encoded));
    clear(encoded, sizeof(encoded));
    return result;
}

// On success leaves only the snapshot at buffer[0..snapshot_size). On malformed
// or absent keys it clears the staging area and reports present separately.
esp_err_t read_slot(uint8_t slot, uint8_t *buffer, size_t capacity,
                    Validator validator, void *context, bool &present,
                    size_t &snapshot_size, uint32_t &revision) {
    present = false;
    snapshot_size = 0;
    revision = 0;
    size_t record_size = 0;
    bool found = false;
    esp_err_t result = component::settings_manager_read_blob_bounded(
        SLOT_KEYS[slot], buffer, capacity, SLOT_HEADER_BYTES,
        MAX_SLOT_BLOB_BYTES, record_size, found);
    present = found;
    if (result != ESP_OK) {
        clear(buffer, capacity);
        return result;
    }
    if (!found) return ESP_OK;
    if (record_size < sizeof(SlotHeader)) {
        clear(buffer, capacity);
        return ESP_ERR_INVALID_SIZE;
    }
    SlotHeader header{};
    std::memcpy(&header, buffer, sizeof(header));
    const size_t payload_size = record_size - sizeof(header);
    if (header.magic != SLOT_MAGIC || header.version != FORMAT_VERSION ||
        header.header_size != sizeof(SlotHeader) || header.slot != slot ||
        header.reserved[0] || header.reserved[1] || header.reserved[2] ||
        header.snapshot_size != payload_size || payload_size == 0 ||
        payload_size > MAX_SNAPSHOT_BYTES) {
        clear(buffer, capacity);
        return ESP_ERR_INVALID_SIZE;
    }
    std::memmove(buffer, buffer + sizeof(header), payload_size);
    clear(buffer + payload_size, capacity - payload_size);
    if (crc32_slot(header, buffer, payload_size) != header.snapshot_crc32) {
        clear(buffer, capacity);
        return ESP_ERR_INVALID_CRC;
    }
    if (!validator(buffer, payload_size, context)) {
        clear(buffer, capacity);
        return ESP_ERR_INVALID_STATE;
    }
    snapshot_size = payload_size;
    revision = header.revision;
    return ESP_OK;
}

esp_err_t recover_unique_slot(uint8_t *buffer, size_t capacity,
                              Validator validator, void *context,
                              bool allow_empty, int &slot_out,
                              size_t &snapshot_size, uint32_t &revision) {
    bool present[2]{};
    bool valid[2]{};
    size_t sizes[2]{};
    uint32_t revisions[2]{};
    esp_err_t first_error = ESP_OK;
    for (uint8_t slot = 0; slot < 2; ++slot) {
        const esp_err_t result = read_slot(slot, buffer, capacity, validator, context,
                                           present[slot], sizes[slot], revisions[slot]);
        valid[slot] = result == ESP_OK && present[slot];
        if (result != ESP_OK && !malformed(result) && first_error == ESP_OK)
            first_error = result;
    }
    if (first_error != ESP_OK) return first_error;
    const unsigned valid_count = static_cast<unsigned>(valid[0]) + static_cast<unsigned>(valid[1]);
    if (valid_count == 0) {
        if (!present[0] && !present[1] && allow_empty) {
            slot_out = -1;
            snapshot_size = 0;
            revision = 0;
            clear(buffer, capacity);
            return ESP_OK;
        }
        return (present[0] || present[1]) ? ESP_ERR_INVALID_CRC : ESP_ERR_NOT_FOUND;
    }
    if (valid_count != 1) return ESP_ERR_INVALID_STATE;
    const uint8_t selected = valid[0] ? 0 : 1;
    bool restored_present = false;
    const esp_err_t result = read_slot(selected, buffer, capacity, validator, context,
                                       restored_present, snapshot_size, revision);
    if (result != ESP_OK || !restored_present) return result == ESP_OK ? ESP_ERR_INVALID_STATE : result;
    slot_out = selected;
    return ESP_OK;
}

esp_err_t select_current(uint8_t *buffer, size_t capacity,
                         Validator validator, void *context,
                         bool allow_empty, int &slot_out,
                         size_t &snapshot_size, uint32_t &revision) {
    Selector selector{};
    bool selector_found = false;
    const esp_err_t selector_result = read_selector(selector, selector_found);
    if (selector_result == ESP_OK && selector_found) {
        bool present = false;
        const esp_err_t result = read_slot(selector.slot, buffer, capacity, validator, context,
                                           present, snapshot_size, revision);
        if (result != ESP_OK) return result;
        if (!present || revision != selector.revision) {
            clear(buffer, capacity);
            return ESP_ERR_INVALID_STATE;
        }
        slot_out = selector.slot;
        return ESP_OK;
    }
    if (selector_result != ESP_OK && !malformed(selector_result)) return selector_result;
    return recover_unique_slot(buffer, capacity, validator, context, allow_empty,
                               slot_out, snapshot_size, revision);
}
} // namespace

esp_err_t load(uint8_t *buffer, size_t buffer_capacity,
               size_t minimum_snapshot_size, Validator validator, void *context,
               size_t &snapshot_size, uint32_t &revision) {
    snapshot_size = 0;
    revision = 0;
    if (!buffer || !validator || minimum_snapshot_size == 0 ||
        minimum_snapshot_size > MAX_SNAPSHOT_BYTES ||
        buffer_capacity < REQUIRED_BUFFER_BYTES || !esp_ptr_external_ram(buffer))
        return ESP_ERR_INVALID_ARG;
    esp_err_t result = lock_store();
    if (result != ESP_OK) return result;
    int selected = -1;
    result = select_current(buffer, buffer_capacity, validator, context, false,
                            selected, snapshot_size, revision);
    if (result == ESP_OK && snapshot_size < minimum_snapshot_size) {
        clear(buffer, buffer_capacity);
        snapshot_size = 0;
        revision = 0;
        result = ESP_ERR_INVALID_SIZE;
    }
    unlock_store();
    return result;
}

esp_err_t commit(uint8_t *snapshot_buffer, size_t snapshot_capacity,
                 uint8_t *work_buffer, size_t work_capacity,
                 size_t snapshot_size, Validator validator, void *context,
                 uint32_t &revision) {
    revision = 0;
    if (!snapshot_buffer || !work_buffer || !validator || snapshot_size == 0 ||
        snapshot_size > MAX_SNAPSHOT_BYTES || snapshot_capacity < snapshot_size ||
        work_capacity < REQUIRED_BUFFER_BYTES || !esp_ptr_external_ram(snapshot_buffer) ||
        !esp_ptr_external_ram(work_buffer) ||
        overlaps(snapshot_buffer, snapshot_capacity, work_buffer, work_capacity)) {
        if (snapshot_buffer && esp_ptr_external_ram(snapshot_buffer)) clear(snapshot_buffer, snapshot_capacity);
        if (work_buffer && esp_ptr_external_ram(work_buffer)) clear(work_buffer, work_capacity);
        return ESP_ERR_INVALID_ARG;
    }
    if (!validator(snapshot_buffer, snapshot_size, context)) {
        clear(snapshot_buffer, snapshot_capacity);
        clear(work_buffer, work_capacity);
        return ESP_ERR_INVALID_ARG;
    }
    esp_err_t result = lock_store();
    if (result != ESP_OK) {
        clear(snapshot_buffer, snapshot_capacity);
        clear(work_buffer, work_capacity);
        return result;
    }
    int active_slot = -1;
    size_t prior_size = 0;
    uint32_t prior_revision = 0;
    result = select_current(work_buffer, work_capacity, validator, context, true,
                            active_slot, prior_size, prior_revision);
    if (result == ESP_OK) {
        if (prior_revision == UINT32_MAX) result = ESP_ERR_INVALID_SIZE;
        else revision = prior_revision + 1;
    }
    const uint8_t target_slot = active_slot < 0 ? 0 : static_cast<uint8_t>(1 - active_slot);
    if (result == ESP_OK) {
        const size_t record_size = sizeof(SlotHeader) + snapshot_size;
        if (record_size > MAX_SLOT_BLOB_BYTES) result = ESP_ERR_INVALID_SIZE;
        else {
            std::memcpy(work_buffer + STORAGE_ENVELOPE_BYTES + sizeof(SlotHeader),
                        snapshot_buffer, snapshot_size);
            SlotHeader header{};
            header.magic = SLOT_MAGIC;
            header.version = FORMAT_VERSION;
            header.header_size = sizeof(SlotHeader);
            header.revision = revision;
            header.snapshot_size = static_cast<uint32_t>(snapshot_size);
            header.slot = target_slot;
            header.snapshot_crc32 = crc32_slot(
                header, work_buffer + STORAGE_ENVELOPE_BYTES + sizeof(header), snapshot_size);
            std::memcpy(work_buffer + STORAGE_ENVELOPE_BYTES, &header, sizeof(header));
            result = component::settings_manager_write_blob(
                SLOT_KEYS[target_slot], work_buffer, record_size,
                work_capacity);
            if (result == ESP_OK) result = write_selector(target_slot, revision);
        }
    }
    if (result != ESP_OK) revision = 0;
    clear(snapshot_buffer, snapshot_capacity);
    clear(work_buffer, work_capacity);
    unlock_store();
    return result;
}

} // namespace store
} // namespace component_config
