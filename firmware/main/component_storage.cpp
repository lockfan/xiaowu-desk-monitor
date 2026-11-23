#include "component_storage.hpp"
#include "fault_injection.hpp"
#include "esp_heap_caps.h"
#include "esp_memory_utils.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "esp_log.h"

namespace component {
namespace {
constexpr char SETTINGS_NAMESPACE[] = "dashcfg";
constexpr char SETTINGS_PARTITION[] = "component_nvs";
constexpr uint32_t SETTINGS_ENVELOPE_MAGIC = 0x43534731; // CSG1
constexpr uint16_t SETTINGS_ENVELOPE_VERSION = 1;
constexpr uint8_t SETTINGS_ENVELOPE_LIVE = 1;
constexpr uint8_t SETTINGS_ENVELOPE_TOMBSTONE = 2;
struct SettingsEnvelope {
    uint32_t magic;
    uint16_t version;
    uint8_t state;
    uint8_t reserved;
    uint32_t payload_size;
};
static_assert(sizeof(SettingsEnvelope) == 12);
bool settings_partition_initialized = false;
StaticSemaphore_t writer_memory;
SemaphoreHandle_t writer_mutex = xSemaphoreCreateMutexStatic(&writer_memory);
StaticSemaphore_t active_workset_mutex_memory;
SemaphoreHandle_t active_workset_mutex = xSemaphoreCreateMutexStatic(&active_workset_mutex_memory);
storage_policy::ActiveWorksetState active_workset;
StaticSemaphore_t workspace_init_memory;
SemaphoreHandle_t workspace_init_mutex = xSemaphoreCreateMutexStatic(&workspace_init_memory);
portMUX_TYPE workspace_state_mux = portMUX_INITIALIZER_UNLOCKED;
storage_policy::WorkspaceLeaseState workspace_lease;
uint8_t *workspace_memory = nullptr;
constexpr size_t SETTINGS_WORK_CAPACITY = 4;
constexpr uint32_t SETTINGS_WORKER_STACK_BYTES = 4096;
struct SettingsWorkItem {
    const void *owner = nullptr;
    SettingsWorkCallback callback = nullptr;
    SettingsWorkCompletionCallback completion = nullptr;
    void *context = nullptr;
};
SettingsWorkItem settings_work[SETTINGS_WORK_CAPACITY]{};
StaticSemaphore_t settings_work_mutex_memory;
SemaphoreHandle_t settings_work_mutex = xSemaphoreCreateMutexStatic(&settings_work_mutex_memory);
TaskHandle_t settings_worker_task = nullptr;
#if CONFIG_MSP_ENABLE_FAULT_INJECTION_SELFTEST
bool fail_workspace_allocation = false;
bool fail_settings_blob_allocation = false;
bool fail_snapshot_allocation = false;
bool fail_probe_nvs_write = false;
constexpr char FAULT_TEST_KEY[] = "__fi_probe";
#endif

void secure_clear(void *memory, size_t size) {
    volatile uint8_t *bytes = static_cast<volatile uint8_t *>(memory);
    while (size--) *bytes++ = 0;
}

void settings_worker_main(void *) {
    for (;;) {
        (void)ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        for (;;) {
            SettingsWorkItem item{};
            bool found = false;
            if (!settings_work_mutex || xSemaphoreTake(settings_work_mutex, portMAX_DELAY) != pdTRUE)
                break;
            for (auto &candidate : settings_work) {
                if (!candidate.callback) continue;
                item = candidate;
                candidate = {};
                found = true;
                break;
            }
            xSemaphoreGive(settings_work_mutex);
            if (!found) break;
            const esp_err_t result = item.callback(item.context);
            if (item.completion) item.completion(item.context, result);
            ESP_LOGI("component-storage", "Deferred settings work finished: result=%s",
                     esp_err_to_name(result));
            if (result != ESP_OK)
                ESP_LOGW("component-storage", "Deferred settings work failed: result=%s",
                         esp_err_to_name(result));
        }
    }
}

esp_err_t ensure_settings_worker() {
    if (settings_worker_task) return ESP_OK;
    if (xTaskCreate(settings_worker_main, "component-storage", SETTINGS_WORKER_STACK_BYTES,
                    nullptr, 2, &settings_worker_task) != pdPASS) {
        settings_worker_task = nullptr;
        ESP_LOGW("component-storage", "Deferred settings worker unavailable; scheduled persistence remains pending");
        return ESP_ERR_NO_MEM;
    }
    ESP_LOGI("component-storage", "Deferred settings worker ready: stack_bytes=%u slots=%u",
             static_cast<unsigned>(SETTINGS_WORKER_STACK_BYTES),
             static_cast<unsigned>(SETTINGS_WORK_CAPACITY));
    return ESP_OK;
}

esp_err_t open_legacy_settings(nvs_open_mode_t mode, nvs_handle_t *handle) {
    const esp_err_t result = nvs_open(SETTINGS_NAMESPACE, mode, handle);
    return result == ESP_ERR_NVS_NOT_FOUND ? ESP_ERR_NVS_NOT_FOUND : result;
}

// A new-partition record is authoritative when present. The envelope keeps
// replacement and deletion atomic per key while old raw blobs remain readable.
esp_err_t read_partition_envelope(const char *key, void *output, size_t capacity,
                                 size_t minimum_size, size_t &actual_size,
                                 bool &found, bool &authoritative) {
    actual_size = 0;
    found = false;
    authoritative = false;
    if (!settings_partition_initialized) return ESP_OK;

    nvs_handle_t handle{};
    esp_err_t result = nvs_open_from_partition(SETTINGS_PARTITION, SETTINGS_NAMESPACE,
                                               NVS_READONLY, &handle);
    if (result == ESP_ERR_NVS_NOT_FOUND) return ESP_OK;
    if (result != ESP_OK) return result;
    size_t stored_size = 0;
    result = nvs_get_blob(handle, key, nullptr, &stored_size);
    if (result == ESP_ERR_NVS_NOT_FOUND) {
        nvs_close(handle);
        return ESP_OK;
    }
    if (result != ESP_OK) {
        nvs_close(handle);
        return result;
    }
    authoritative = true;
    if (stored_size < sizeof(SettingsEnvelope) ||
        stored_size > sizeof(SettingsEnvelope) + SETTINGS_WORKSPACE_CAPACITY) {
        nvs_close(handle);
        return ESP_ERR_INVALID_SIZE;
    }
    auto *encoded = static_cast<uint8_t *>(heap_caps_malloc(
        stored_size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (!encoded) {
        nvs_close(handle);
        return ESP_ERR_NO_MEM;
    }
    result = nvs_get_blob(handle, key, encoded, &stored_size);
    nvs_close(handle);
    if (result == ESP_OK) {
        SettingsEnvelope header{};
        std::memcpy(&header, encoded, sizeof(header));
        if (header.magic != SETTINGS_ENVELOPE_MAGIC ||
            header.version != SETTINGS_ENVELOPE_VERSION || header.reserved != 0) {
            result = ESP_ERR_INVALID_STATE;
        } else if (header.state == SETTINGS_ENVELOPE_TOMBSTONE) {
            if (header.payload_size != 0 || stored_size != sizeof(header)) result = ESP_ERR_INVALID_STATE;
        } else if (header.state == SETTINGS_ENVELOPE_LIVE) {
            const size_t payload_size = stored_size - sizeof(header);
            if (header.payload_size != payload_size || payload_size > SETTINGS_WORKSPACE_CAPACITY) {
                result = ESP_ERR_INVALID_SIZE;
            } else if (payload_size < minimum_size || payload_size > capacity) {
                result = ESP_ERR_INVALID_SIZE;
            } else {
                if (output && payload_size) std::memcpy(output, encoded + sizeof(header), payload_size);
                actual_size = payload_size;
                found = true;
            }
        } else {
            result = ESP_ERR_INVALID_STATE;
        }
    }
    secure_clear(encoded, stored_size);
    heap_caps_free(encoded);
    return result;
}

esp_err_t read_legacy_blob_size(const char *key, size_t &size, bool &found) {
    size = 0;
    found = false;
    nvs_handle_t handle{};
    esp_err_t result = open_legacy_settings(NVS_READONLY, &handle);
    if (result == ESP_ERR_NVS_NOT_FOUND) return ESP_OK;
    if (result != ESP_OK) return result;
    size_t actual = 0;
    result = nvs_get_blob(handle, key, nullptr, &actual);
    if (result == ESP_OK) {
        found = true;
        size = actual;
    } else if (result == ESP_ERR_NVS_NOT_FOUND) {
        result = ESP_OK;
    }
    nvs_close(handle);
    return result;
}

esp_err_t read_legacy_blob_bounded(const char *key, void *output, size_t capacity,
                                   size_t minimum_size, size_t &actual_size, bool &found) {
    actual_size = 0;
    found = false;
    nvs_handle_t handle{};
    esp_err_t result = open_legacy_settings(NVS_READONLY, &handle);
    if (result == ESP_ERR_NVS_NOT_FOUND) return ESP_OK;
    if (result != ESP_OK) return result;
    size_t stored = 0;
    result = nvs_get_blob(handle, key, nullptr, &stored);
    if (result == ESP_OK && (stored < minimum_size || stored > capacity)) result = ESP_ERR_INVALID_SIZE;
    if (result == ESP_OK) {
        actual_size = stored;
        result = nvs_get_blob(handle, key, output, &stored);
    }
    if (result == ESP_ERR_NVS_NOT_FOUND) result = ESP_OK;
    else if (result == ESP_OK) found = true;
    nvs_close(handle);
    return result;
}

esp_err_t erase_legacy_blob(const char *key) {
    nvs_handle_t handle{};
    esp_err_t result = open_legacy_settings(NVS_READWRITE, &handle);
    if (result == ESP_ERR_NVS_NOT_FOUND) return ESP_OK;
    if (result != ESP_OK) return result;
    result = nvs_erase_key(handle, key);
    if (result == ESP_ERR_NVS_NOT_FOUND) result = ESP_OK;
    if (result == ESP_OK) result = nvs_commit(handle);
    nvs_close(handle);
    return result;
}

esp_err_t ensure_workspace_memory() {
    if (workspace_memory) return ESP_OK;
    if (!workspace_init_mutex || xSemaphoreTake(workspace_init_mutex, pdMS_TO_TICKS(250)) != pdTRUE)
        return ESP_ERR_TIMEOUT;
    if (!workspace_memory) {
#if CONFIG_MSP_ENABLE_FAULT_INJECTION_SELFTEST
        if (component::fault_injection::consume_workspace_allocation_failure()) {
            xSemaphoreGive(workspace_init_mutex);
            return ESP_ERR_NO_MEM;
        }
#endif
        workspace_memory = static_cast<uint8_t *>(heap_caps_malloc(
            SETTINGS_WORKSPACE_CAPACITY, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    }
    xSemaphoreGive(workspace_init_mutex);
    return workspace_memory ? ESP_OK : ESP_ERR_NO_MEM;
}
}
esp_err_t settings_writer_enter() {
    if (writer_mutex && xSemaphoreTake(writer_mutex, pdMS_TO_TICKS(250)) == pdTRUE) return ESP_OK;
    ESP_LOGW("component-storage", "Settings writer lock timed out");
    return ESP_ERR_TIMEOUT;
}
void settings_writer_exit() { xSemaphoreGive(writer_mutex); }
void settings_report_invalid(const char *key, esp_err_t error) {
    ESP_LOGE("component-storage", "Settings %s rejected (%s); component disabled, NVS preserved",
             key, esp_err_to_name(error));
}

esp_err_t settings_storage_init() {
    if (settings_partition_initialized) {
        (void)ensure_settings_worker();
        return ESP_OK;
    }
    const esp_err_t result = nvs_flash_init_partition(SETTINGS_PARTITION);
    if (result != ESP_OK) {
        ESP_LOGE("component-storage",
                 "Component settings partition unavailable: label=%s error=%s; legacy reads remain enabled, writes are blocked; no erase attempted",
                 SETTINGS_PARTITION, esp_err_to_name(result));
        return result;
    }
    settings_partition_initialized = true;
    (void)ensure_settings_worker();
    return ESP_OK;
}

esp_err_t settings_work_submit(const void *owner, SettingsWorkCallback callback, void *context) {
    return settings_work_submit_with_completion(owner, callback, nullptr, context);
}

esp_err_t settings_work_submit_with_completion(const void *owner, SettingsWorkCallback callback,
                                               SettingsWorkCompletionCallback completion,
                                               void *context) {
    if (!owner || !callback) return ESP_ERR_INVALID_ARG;
    if (!settings_worker_task || !settings_work_mutex) return ESP_ERR_INVALID_STATE;
    if (xSemaphoreTake(settings_work_mutex, 0) != pdTRUE) return ESP_ERR_TIMEOUT;
    SettingsWorkItem *target = nullptr;
    for (auto &candidate : settings_work) {
        if (candidate.callback && candidate.owner == owner) {
            target = &candidate;
            break;
        }
        if (!candidate.callback && !target) target = &candidate;
    }
    if (!target) {
        xSemaphoreGive(settings_work_mutex);
        return ESP_ERR_NO_MEM;
    }
    *target = {owner, callback, completion, context};
    xSemaphoreGive(settings_work_mutex);
    xTaskNotifyGive(settings_worker_task);
    return ESP_OK;
}

esp_err_t settings_blob_size(const char *key, size_t &size, bool &found) {
    size = 0;
    found = false;
    if (!key) return ESP_ERR_INVALID_ARG;
    esp_err_t result = settings_writer_enter();
    if (result != ESP_OK) return result;
    size_t actual = 0;
    bool authoritative = false;
    result = read_partition_envelope(key, nullptr, SETTINGS_WORKSPACE_CAPACITY, 0,
                                     actual, found, authoritative);
    if (result == ESP_OK && authoritative) size = found ? actual : 0;
    else if (result == ESP_OK) result = read_legacy_blob_size(key, size, found);
    settings_writer_exit();
    return result;
}

esp_err_t active_workset_register(ActiveKind kind, size_t count) {
    if (!active_workset_mutex || xSemaphoreTake(active_workset_mutex, pdMS_TO_TICKS(250)) != pdTRUE)
        return ESP_ERR_TIMEOUT;
    const bool registered = active_workset.register_count(kind, count);
    const bool ready = active_workset.ready();
    const uint8_t total = active_workset.total();
    const bool conflict = active_workset.over_capacity();
    xSemaphoreGive(active_workset_mutex);
    if (!registered) return ESP_ERR_INVALID_STATE;
    if (ready) {
        if (conflict) {
            ESP_LOGE("component-storage", "Active component capacity conflict: %u/%u; existing settings preserved; additions are blocked, same-count edits and reductions are allowed",
                     static_cast<unsigned>(total), static_cast<unsigned>(storage_policy::ActiveWorksetState::LIMIT));
        } else {
            ESP_LOGI("component-storage", "Active component set loaded: %u/%u",
                     static_cast<unsigned>(total), static_cast<unsigned>(storage_policy::ActiveWorksetState::LIMIT));
        }
    }
    return ESP_OK;
}

esp_err_t active_workset_lock() {
    if (active_workset_mutex && xSemaphoreTake(active_workset_mutex, pdMS_TO_TICKS(250)) == pdTRUE)
        return ESP_OK;
    ESP_LOGW("component-storage", "Active workset lock timed out");
    return ESP_ERR_TIMEOUT;
}

esp_err_t active_workset_admit_locked(ActiveKind kind, size_t next_count) {
    if (!active_workset.ready()) return ESP_ERR_INVALID_STATE;
    if (active_workset.can_replace(kind, next_count)) return ESP_OK;
    ESP_LOGW("component-storage",
             "Active component update rejected: kind=%u current=%u requested=%u total=%u limit=%u",
             static_cast<unsigned>(kind), static_cast<unsigned>(active_workset.count(kind)),
             static_cast<unsigned>(next_count), static_cast<unsigned>(active_workset.total()),
             static_cast<unsigned>(storage_policy::ActiveWorksetState::LIMIT));
    return ESP_ERR_INVALID_SIZE;
}

void active_workset_publish_locked(ActiveKind kind, size_t next_count) {
    if (!active_workset.publish_count(kind, next_count)) {
        ESP_LOGE("component-storage", "Active component set publication failed: kind=%u count=%u",
                 static_cast<unsigned>(kind), static_cast<unsigned>(next_count));
    }
    const uint8_t total = active_workset.total();
    if (total <= storage_policy::ActiveWorksetState::LIMIT)
        ESP_LOGI("component-storage", "Active component set updated: %u/%u",
                 static_cast<unsigned>(total),
                 static_cast<unsigned>(storage_policy::ActiveWorksetState::LIMIT));
    else
        ESP_LOGW("component-storage", "Active component capacity conflict remains after reduction: %u/%u",
                 static_cast<unsigned>(total),
                 static_cast<unsigned>(storage_policy::ActiveWorksetState::LIMIT));
}

void active_workset_unlock() {
    if (active_workset_mutex) xSemaphoreGive(active_workset_mutex);
}

void *settings_blob_allocate(size_t size) {
#if CONFIG_MSP_ENABLE_FAULT_INJECTION_SELFTEST
    if (component::fault_injection::consume_settings_blob_allocation_failure()) return nullptr;
#endif
    return heap_caps_malloc(size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
}
void settings_blob_free(void *memory) { heap_caps_free(memory); }

esp_err_t workspace_acquire(const void *owner, size_t required, uint32_t &generation, void *&memory) {
    memory = nullptr;
    if (!owner || required == 0 || required > SETTINGS_WORKSPACE_CAPACITY) return ESP_ERR_INVALID_SIZE;
    const esp_err_t allocated = ensure_workspace_memory();
    if (allocated != ESP_OK) return allocated;
    bool acquired = false;
    const int64_t now = esp_timer_get_time();
    portENTER_CRITICAL(&workspace_state_mux);
    acquired = workspace_lease.acquire(reinterpret_cast<uintptr_t>(owner), now,
                                       SETTINGS_WORKSPACE_LEASE_US, generation);
    if (acquired) memory = workspace_memory;
    portEXIT_CRITICAL(&workspace_state_mux);
    return acquired ? ESP_OK : ESP_ERR_INVALID_STATE;
}

esp_err_t workspace_access_begin(const void *owner, uint32_t generation, void *&memory) {
    memory = nullptr;
    if (!owner || !workspace_memory) return ESP_ERR_INVALID_STATE;
    bool entered = false;
    const int64_t now = esp_timer_get_time();
    portENTER_CRITICAL(&workspace_state_mux);
    entered = workspace_lease.enter(reinterpret_cast<uintptr_t>(owner), generation, now,
                                    SETTINGS_WORKSPACE_LEASE_US);
    if (entered) memory = workspace_memory;
    portEXIT_CRITICAL(&workspace_state_mux);
    return entered ? ESP_OK : ESP_ERR_INVALID_STATE;
}

void workspace_access_end(const void *owner, uint32_t generation) {
    if (!owner) return;
    portENTER_CRITICAL(&workspace_state_mux);
    (void)workspace_lease.exit(reinterpret_cast<uintptr_t>(owner), generation);
    portEXIT_CRITICAL(&workspace_state_mux);
}

void workspace_touch(const void *owner, uint32_t generation, int64_t now_us) {
    if (!owner) return;
    portENTER_CRITICAL(&workspace_state_mux);
    (void)workspace_lease.touch(reinterpret_cast<uintptr_t>(owner), generation, now_us);
    portEXIT_CRITICAL(&workspace_state_mux);
}

void workspace_release(const void *owner, uint32_t generation) {
    if (!owner) return;
    portENTER_CRITICAL(&workspace_state_mux);
    (void)workspace_lease.release(reinterpret_cast<uintptr_t>(owner), generation);
    portEXIT_CRITICAL(&workspace_state_mux);
}

void workspace_clear_and_release(const void *owner, uint32_t generation) {
    if (!owner || !workspace_memory) return;
    bool reclaiming = false;
    portENTER_CRITICAL(&workspace_state_mux);
    reclaiming = workspace_lease.begin_reclaim(reinterpret_cast<uintptr_t>(owner), generation);
    portEXIT_CRITICAL(&workspace_state_mux);
    if (!reclaiming) return;
    std::memset(workspace_memory, 0, SETTINGS_WORKSPACE_CAPACITY);
    workspace_access_end(owner, generation);
    workspace_release(owner, generation);
}

esp_err_t settings_read_blob(const char *key, void *output, size_t size, bool &found) {
    if (!size) return ESP_ERR_INVALID_SIZE;
    size_t actual_size = 0;
    const esp_err_t result = settings_read_blob_bounded(key, output, size, size, actual_size, found);
    return result == ESP_OK && found && actual_size != size ? ESP_ERR_INVALID_SIZE : result;
}
esp_err_t settings_read_blob_bounded(const char *key, void *output, size_t capacity,
                                     size_t minimum_size, size_t &actual_size, bool &found) {
    found = false;
    actual_size = 0;
    if (!key || !output || !capacity || minimum_size > capacity) return ESP_ERR_INVALID_ARG;
    esp_err_t result = settings_writer_enter();
    if (result != ESP_OK) return result;
    bool authoritative = false;
    result = read_partition_envelope(key, output, capacity, minimum_size,
                                     actual_size, found, authoritative);
    if (result == ESP_OK && !authoritative)
        result = read_legacy_blob_bounded(key, output, capacity, minimum_size, actual_size, found);
    settings_writer_exit();
    return result;
}

esp_err_t settings_manager_read_blob_bounded(const char *key, uint8_t *buffer,
                                             size_t buffer_capacity,
                                             size_t minimum_size, size_t maximum_size,
                                             size_t &actual_size, bool &found) {
    actual_size = 0;
    found = false;
    if (!key || !buffer || maximum_size == 0 || maximum_size > SETTINGS_MANAGER_BLOB_MAX_BYTES ||
        minimum_size > maximum_size || buffer_capacity < SETTINGS_MANAGER_ENVELOPE_BYTES + maximum_size)
        return ESP_ERR_INVALID_ARG;
    // The manager keeps the full staging area in PSRAM. This API does not
    // allocate an envelope-sized duplicate or fall back to internal memory.
    if (maximum_size > SETTINGS_WORKSPACE_CAPACITY && !esp_ptr_external_ram(buffer))
        return ESP_ERR_INVALID_ARG;

    esp_err_t result = settings_writer_enter();
    if (result != ESP_OK) return result;
    if (!settings_partition_initialized) {
        settings_writer_exit();
        return ESP_ERR_INVALID_STATE;
    }

    nvs_handle_t handle{};
    result = nvs_open_from_partition(SETTINGS_PARTITION, SETTINGS_NAMESPACE,
                                     NVS_READONLY, &handle);
    if (result == ESP_ERR_NVS_NOT_FOUND) {
        settings_writer_exit();
        return ESP_OK;
    }
    if (result != ESP_OK) {
        settings_writer_exit();
        return result;
    }
    size_t stored_size = 0;
    result = nvs_get_blob(handle, key, nullptr, &stored_size);
    if (result == ESP_ERR_NVS_NOT_FOUND) {
        result = ESP_OK;
        nvs_close(handle);
        settings_writer_exit();
        return result;
    }
    if (result == ESP_OK) found = true; // Preserve physical presence even if its envelope is corrupt.
    if (result == ESP_OK && (stored_size < sizeof(SettingsEnvelope) ||
        stored_size > SETTINGS_MANAGER_ENVELOPE_BYTES + maximum_size ||
        stored_size > buffer_capacity)) result = ESP_ERR_INVALID_SIZE;
    if (result == ESP_OK) result = nvs_get_blob(handle, key, buffer, &stored_size);
    nvs_close(handle);
    if (result == ESP_OK) {
        SettingsEnvelope header{};
        std::memcpy(&header, buffer, sizeof(header));
        if (header.magic != SETTINGS_ENVELOPE_MAGIC ||
            header.version != SETTINGS_ENVELOPE_VERSION || header.reserved != 0 ||
            header.state != SETTINGS_ENVELOPE_LIVE) {
            result = ESP_ERR_INVALID_STATE;
        } else {
            const size_t payload_size = stored_size - sizeof(header);
            if (header.payload_size != payload_size || payload_size < minimum_size ||
                payload_size > maximum_size) {
                result = ESP_ERR_INVALID_SIZE;
            } else {
                std::memmove(buffer, buffer + sizeof(header), payload_size);
                secure_clear(buffer + payload_size, sizeof(header));
                actual_size = payload_size;
                found = true;
            }
        }
    }
    if (result != ESP_OK) {
        const size_t clear_size = buffer_capacity < stored_size ? buffer_capacity : stored_size;
        if (clear_size) secure_clear(buffer, clear_size);
        actual_size = 0;
    }
    settings_writer_exit();
    return result;
}

esp_err_t settings_manager_write_blob(const char *key, uint8_t *buffer,
                                      size_t payload_size, size_t buffer_capacity) {
    if (!key || !buffer || payload_size == 0 || payload_size > SETTINGS_MANAGER_BLOB_MAX_BYTES ||
        buffer_capacity < SETTINGS_MANAGER_ENVELOPE_BYTES + payload_size)
        return ESP_ERR_INVALID_SIZE;
    // Large snapshots must stay in caller-owned PSRAM. Small selector metadata
    // may use a small local buffer; no full-snapshot internal allocation occurs.
    if (payload_size > SETTINGS_WORKSPACE_CAPACITY && !esp_ptr_external_ram(buffer))
        return ESP_ERR_INVALID_ARG;
    if (!settings_partition_initialized) {
        ESP_LOGE("component-storage", "Manager NVS write blocked: component partition %s is unavailable; legacy data preserved",
                 SETTINGS_PARTITION);
        return ESP_ERR_INVALID_STATE;
    }
    esp_err_t result = settings_writer_enter();
    if (result != ESP_OK) return result;
    if (!settings_partition_initialized) {
        settings_writer_exit();
        return ESP_ERR_INVALID_STATE;
    }

    SettingsEnvelope header{};
    header.magic = SETTINGS_ENVELOPE_MAGIC;
    header.version = SETTINGS_ENVELOPE_VERSION;
    header.state = SETTINGS_ENVELOPE_LIVE;
    header.payload_size = static_cast<uint32_t>(payload_size);
    std::memcpy(buffer, &header, sizeof(header));
    const size_t stored_size = sizeof(header) + payload_size;

    nvs_handle_t handle{};
    result = nvs_open_from_partition(SETTINGS_PARTITION, SETTINGS_NAMESPACE,
                                     NVS_READWRITE, &handle);
    if (result == ESP_OK) {
        result = nvs_set_blob(handle, key, buffer, stored_size);
        if (result == ESP_OK) result = nvs_commit(handle);
        nvs_close(handle);
    }
    secure_clear(buffer, sizeof(header));
    if (result != ESP_OK) {
        ESP_LOGE("component-storage", "Manager NVS write failed: key=%s payload_bytes=%u error=%s",
                 key, static_cast<unsigned>(payload_size), esp_err_to_name(result));
    }
    settings_writer_exit();
    return result;
}

esp_err_t settings_write_blob(const char *key, const void *input, size_t size) {
    if (!key || (input && (!size || size > SETTINGS_WORKSPACE_CAPACITY)) || (!input && size != 0))
        return ESP_ERR_INVALID_SIZE;
    if (!settings_partition_initialized) {
        ESP_LOGE("component-storage", "NVS write blocked: component partition %s is unavailable; legacy data preserved",
                 SETTINGS_PARTITION);
        return ESP_ERR_INVALID_STATE;
    }
    const size_t encoded_size = sizeof(SettingsEnvelope) + (input ? size : 0);
    auto *encoded = static_cast<uint8_t *>(heap_caps_malloc(
        encoded_size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (!encoded) return ESP_ERR_NO_MEM;
    SettingsEnvelope header{};
    header.magic = SETTINGS_ENVELOPE_MAGIC;
    header.version = SETTINGS_ENVELOPE_VERSION;
    header.state = input ? SETTINGS_ENVELOPE_LIVE : SETTINGS_ENVELOPE_TOMBSTONE;
    header.payload_size = input ? static_cast<uint32_t>(size) : 0;
    std::memcpy(encoded, &header, sizeof(header));
    if (input) std::memcpy(encoded + sizeof(header), input, size);

    nvs_handle_t handle{};
    esp_err_t result = nvs_open_from_partition(SETTINGS_PARTITION, SETTINGS_NAMESPACE,
                                               NVS_READWRITE, &handle);
    if (result != ESP_OK) {
        ESP_LOGE("component-storage", "NVS open failed: partition=%s key=%s error=%s",
                 SETTINGS_PARTITION, key,
                 esp_err_to_name(result));
        secure_clear(encoded, encoded_size);
        heap_caps_free(encoded);
        return result;
    }
#if CONFIG_MSP_ENABLE_FAULT_INJECTION_SELFTEST
    if (component::fault_injection::consume_probe_nvs_write_failure(key)) result = ESP_FAIL;
    else result = nvs_set_blob(handle, key, encoded, encoded_size);
#else
    result = nvs_set_blob(handle, key, encoded, encoded_size);
#endif
    if (result != ESP_OK) {
        ESP_LOGE("component-storage", "NVS set failed: partition=%s key=%s payload_bytes=%u stored_bytes=%u error=%s",
                 SETTINGS_PARTITION, key, static_cast<unsigned>(size),
                 static_cast<unsigned>(encoded_size), esp_err_to_name(result));
    }
    if (result == ESP_OK) {
        result = nvs_commit(handle);
        if (result != ESP_OK)
            ESP_LOGE("component-storage", "NVS commit failed: partition=%s key=%s error=%s",
                     SETTINGS_PARTITION, key, esp_err_to_name(result));
    }
    nvs_close(handle);
    secure_clear(encoded, encoded_size);
    heap_caps_free(encoded);
    if (result != ESP_OK) {
        return result;
    }

    // A complete, authoritative envelope is durable before the legacy copy is
    // reclaimed. If cleanup fails, reads still prefer the new copy.
    const esp_err_t cleanup = erase_legacy_blob(key);
    if (cleanup != ESP_OK)
        ESP_LOGW("component-storage", "Legacy NVS copy retained: key=%s error=%s; new settings copy is authoritative",
                 key, esp_err_to_name(cleanup));
    return result;
}

#if CONFIG_MSP_ENABLE_FAULT_INJECTION_SELFTEST
namespace fault_injection {
void fail_next_settings_blob_allocation() { fail_settings_blob_allocation = true; }
void fail_next_workspace_allocation() { fail_workspace_allocation = true; }
void fail_next_snapshot_allocation() { fail_snapshot_allocation = true; }
void fail_next_probe_nvs_write() { fail_probe_nvs_write = true; }
bool consume_settings_blob_allocation_failure() {
    const bool fail = fail_settings_blob_allocation;
    fail_settings_blob_allocation = false;
    return fail;
}
bool consume_workspace_allocation_failure() {
    const bool fail = fail_workspace_allocation;
    fail_workspace_allocation = false;
    return fail;
}
bool consume_snapshot_allocation_failure() {
    const bool fail = fail_snapshot_allocation;
    fail_snapshot_allocation = false;
    return fail;
}
bool consume_probe_nvs_write_failure(const char *key) {
    if (!fail_probe_nvs_write || !key || std::strcmp(key, FAULT_TEST_KEY) != 0) return false;
    fail_probe_nvs_write = false;
    return true;
}
}
#endif
} // namespace component
