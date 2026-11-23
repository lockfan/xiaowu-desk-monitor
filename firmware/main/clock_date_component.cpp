#include "clock_date_component.hpp"
#include "fault_injection.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <ctime>
#include "cJSON.h"
#include "component_runtime.hpp"
#include "component_config_manager.hpp"
#include "component_storage.hpp"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/portmacro.h"
#include "freertos/semphr.h"
#include "time_service.hpp"
#include "wifi_provisioning/manager.h"

namespace {
constexpr char TAG[] = "clock-date";
constexpr char NVS_KEY[] = "clock_v1";
constexpr uint32_t STORE_MAGIC = 0x434C4B31; // CLK1
constexpr uint8_t STORE_VERSION = 1;
constexpr uint32_t UNSYNCED_RETRY_MS = 60000;

struct ClockRecord {
    uint8_t used;
    uint8_t language;
    char id[CLOCK_DATE_ID_MAX_BYTES + 1];
};
static_assert(sizeof(ClockRecord) == 67, "ClockRecord must stay a compact, fixed-size NVS record");

component::DataBuffer<ClockDateSnapshot, CLOCK_DATE_MAX_INSTANCES> latest_data;
bool initialized = false;

struct ClockConfigScratch {
    ClockDateConfig *configs = nullptr;
    uint32_t *revisions = nullptr;
    StaticSemaphore_t mutex_storage{};
    SemaphoreHandle_t mutex = xSemaphoreCreateMutexStatic(&mutex_storage);
    bool init() const { return mutex != nullptr; }
    bool ensure() {
        if (!configs) configs = static_cast<ClockDateConfig *>(heap_caps_calloc(
            CLOCK_DATE_MAX_INSTANCES, sizeof(ClockDateConfig), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
        if (!revisions) revisions = static_cast<uint32_t *>(heap_caps_calloc(
            CLOCK_DATE_MAX_INSTANCES, sizeof(uint32_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
        if (ready()) return true;
        release();
        return false;
    }
    bool ready() const { return configs && revisions; }
    void release() {
        if (configs) { std::memset(configs, 0, sizeof(ClockDateConfig) * CLOCK_DATE_MAX_INSTANCES); heap_caps_free(configs); configs = nullptr; }
        if (revisions) { std::memset(revisions, 0, sizeof(uint32_t) * CLOCK_DATE_MAX_INSTANCES); heap_caps_free(revisions); revisions = nullptr; }
    }
    bool lock(TickType_t timeout = portMAX_DELAY) { return mutex && xSemaphoreTake(mutex, timeout) == pdTRUE; }
    void unlock() { if (mutex) xSemaphoreGive(mutex); }
};
ClockConfigScratch clock_config_scratch{};
struct ClockConfigScratchLease {
    ClockConfigScratch &scratch = clock_config_scratch;
    bool held = scratch.lock();
    ~ClockConfigScratchLease() { if (held) scratch.unlock(); }
    explicit operator bool() const { return held; }
};

esp_err_t copy_manager_configs(ClockConfigScratch &scratch, size_t &count) {
    esp_err_t result = ESP_OK;
    count = 0;
    if (!scratch.ready()) {
        result = component_config::copy_clock_configs(nullptr, nullptr, 0, count);
        if (result != ESP_OK || count == 0) return result;
        if (count > CLOCK_DATE_MAX_INSTANCES) return ESP_ERR_INVALID_SIZE;
        if (!scratch.ensure()) return ESP_ERR_NO_MEM;
    }
    result = component_config::copy_clock_configs(scratch.configs, scratch.revisions,
        CLOCK_DATE_MAX_INSTANCES, count);
    if (result == ESP_OK && count == 0) scratch.release();
    return result;
}

bool valid_id(const char *id) {
    if (!id) return false;
    const size_t length = std::strlen(id);
    if (length == 0 || length > CLOCK_DATE_ID_MAX_BYTES) return false;
    for (size_t i = 0; i < length; ++i) {
        const char ch = id[i];
        if (!((ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') ||
              (ch >= '0' && ch <= '9') || ch == '_' || ch == '-')) return false;
    }
    return true;
}

esp_err_t encode_config(const ClockDateConfig &config, ClockRecord &record) {
    if (!std::memchr(config.id, '\0', sizeof(config.id)) ||
        !std::memchr(config.time_zone, '\0', sizeof(config.time_zone)) ||
        !valid_id(config.id)) return ESP_ERR_INVALID_ARG;
    if (!time_service_timezone_supported(config.time_zone)) return ESP_ERR_NOT_SUPPORTED;
    const auto language = static_cast<uint8_t>(config.language);
    if (language > static_cast<uint8_t>(ClockDateLanguage::English)) return ESP_ERR_INVALID_ARG;
    const size_t id_length = std::strlen(config.id);
    memset(&record, 0, sizeof(record));
    record.used = 1;
    record.language = language;
    std::memcpy(record.id, config.id, id_length + 1);
    return ESP_OK;
}

// A separate fixed-size zone table keeps identifiers bounded and the on-flash
// record format independent from compiler string/padding layout.
struct StoredClock {
    ClockRecord record;
    char zone[81];
};
struct ClockStoreV1 {
    uint32_t magic;
    uint8_t version;
    uint8_t count;
    uint16_t reserved;
    StoredClock records[CLOCK_DATE_MAX_INSTANCES];
};
constexpr size_t persisted_store_size(const ClockStoreV1 &store) {
    return offsetof(ClockStoreV1, records) + static_cast<size_t>(store.count) * sizeof(StoredClock);
}
// Keep multi-kilobyte transaction buffers out of provisioning/task stacks.
// The shared replace transaction owns the persist scratch during a commit.
static_assert(sizeof(ClockStoreV1) == 2672, "Preserve clock_v1 NVS layout");
component::Settings<ClockStoreV1> settings;
component::ReplaceTransaction<StoredClock, CLOCK_DATE_MAX_INSTANCES, ClockStoreV1> transaction;

void sort_records(StoredClock *values, size_t count) {
    for (size_t i = 1; i < count; ++i) {
        StoredClock value = values[i];
        size_t position = i;
        while (position > 0 && std::strcmp(values[position - 1].record.id, value.record.id) > 0) {
            values[position] = values[position - 1];
            --position;
        }
        values[position] = value;
    }
}

esp_err_t apply_records(StoredClock *source, size_t count, ClockStoreV1 &store) {
    sort_records(source, count);
    std::memset(&store, 0, sizeof(store));
    store.magic = STORE_MAGIC;
    store.version = STORE_VERSION;
    store.count = static_cast<uint8_t>(count);
    if (count) std::memcpy(store.records, source, count * sizeof(StoredClock));
    bool changed = false;
    const esp_err_t result = component::active_workset_replace(
        component::ActiveKind::ClockDate, count, [&]() {
            return settings.replace_bounded(store, persisted_store_size(store), changed, false,
                                            [](const ClockStoreV1 &, uint32_t) {});
        });
    if (result != ESP_OK) return result;
    if (changed) component_runtime_notify(COMPONENT_EVENT_CONFIG_CHANGED);
    ESP_LOGI(TAG, "Clock/date settings %s: instances=%u", changed ? "saved" : "unchanged",
             static_cast<unsigned>(count));
    return ESP_OK;
}

bool make_localized_snapshot(size_t index, const StoredClock &record, time_t utc,
                             const tm &local, ClockDateSnapshot &snapshot) {
    const bool english = record.record.language == static_cast<uint8_t>(ClockDateLanguage::English);
    const int written = std::snprintf(snapshot.time, sizeof(snapshot.time), "%02d:%02d", local.tm_hour, local.tm_min);
    if (written != 5) return false;
    snapshot.unix_seconds = static_cast<int64_t>(utc);
    snapshot.synchronized = time_service_is_synchronized();
    snapshot.valid = true;
    if (english) {
        static constexpr const char *WEEKDAYS[] = {"Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"};
        static constexpr const char *MONTHS[] = {"January", "February", "March", "April", "May", "June", "July", "August", "September", "October", "November", "December"};
        if (local.tm_wday < 0 || local.tm_wday > 6 || local.tm_mon < 0 || local.tm_mon > 11) return false;
        const int date_written = std::snprintf(snapshot.date, sizeof(snapshot.date), "%s, %d %s",
            WEEKDAYS[local.tm_wday], local.tm_mday, MONTHS[local.tm_mon]);
        if (date_written < 0 || static_cast<size_t>(date_written) >= sizeof(snapshot.date)) return false;
    } else {
        static constexpr const char *WEEKDAYS[] = {"星期日", "星期一", "星期二", "星期三", "星期四", "星期五", "星期六"};
        if (local.tm_wday < 0 || local.tm_wday > 6 || local.tm_mon < 0 || local.tm_mon > 11) return false;
        const int date_written = std::snprintf(snapshot.date, sizeof(snapshot.date), "%s，%d月%d日",
            WEEKDAYS[local.tm_wday], local.tm_mon + 1, local.tm_mday);
        if (date_written < 0 || static_cast<size_t>(date_written) >= sizeof(snapshot.date)) return false;
    }
    return index < CLOCK_DATE_MAX_INSTANCES;
}

uint32_t next_minute_delay_ms(const tm &local, int32_t microseconds) {
    const int64_t remaining_us = static_cast<int64_t>(60 - local.tm_sec) * 1000000 - microseconds;
    const int64_t rounded_ms = std::max<int64_t>(1, (remaining_us + 999) / 1000);
    return static_cast<uint32_t>(std::min<int64_t>(rounded_ms, 60000));
}

uint32_t clock_job(void *, uint32_t) {
    ClockConfigScratchLease lease{};
    if (!lease) return UNSYNCED_RETRY_MS;
    ClockConfigScratch &scratch = lease.scratch;
    size_t count = 0;
    if (copy_manager_configs(scratch, count) != ESP_OK || count > CLOCK_DATE_MAX_INSTANCES)
        return UNSYNCED_RETRY_MS;
    time_t utc{};
    int32_t microseconds{};
    const bool time_available = time_service_get_utc(utc, microseconds);
    uint32_t next_delay = UINT32_MAX;
    bool any_configured = false;
    for (size_t index = 0; index < count; ++index) {
        StoredClock record{};
        const ClockDateConfig &config = scratch.configs[index];
        record.record.used = 1;
        record.record.language = static_cast<uint8_t>(config.language);
        std::strncpy(record.record.id, config.id, sizeof(record.record.id) - 1);
        std::strncpy(record.zone, config.time_zone, sizeof(record.zone) - 1);
        const uint32_t generation = scratch.revisions[index];
        any_configured = true;
        ClockDateSnapshot previous{};
        component::DataMeta previous_meta{};
        if (!latest_data.copy(index, generation, previous, previous_meta)) latest_data.reset(index, generation);
        if (!time_available) {
            latest_data.fail(index, generation, "time-not-synced");
            next_delay = std::min(next_delay, UNSYNCED_RETRY_MS);
            continue;
        }
        tm local{};
        const esp_err_t conversion = time_service_to_local(utc, record.zone, local);
        if (conversion != ESP_OK) {
            latest_data.fail(index, generation, "time-zone-conversion");
            next_delay = std::min(next_delay, conversion == ESP_ERR_TIMEOUT ? 1000U : UNSYNCED_RETRY_MS);
            continue;
        }
        ClockDateSnapshot snapshot{};
        if (!make_localized_snapshot(index, record, utc, local, snapshot)) {
            next_delay = std::min(next_delay, UNSYNCED_RETRY_MS);
            continue;
        }
        latest_data.publish(index, generation, snapshot, component::Source::SystemTime,
                            esp_timer_get_time(), 90LL * 1000000);
        next_delay = std::min(next_delay, next_minute_delay_ms(local, microseconds));
    }
    return any_configured ? std::max<uint32_t>(20, next_delay) : 0;
}

esp_err_t decode_config(const cJSON *json, ClockDateConfig &config) {
    const cJSON *id = cJSON_GetObjectItemCaseSensitive(json, "id");
    const cJSON *language = cJSON_GetObjectItemCaseSensitive(json, "language");
    const cJSON *zone = cJSON_GetObjectItemCaseSensitive(json, "timeZone");
    if (!cJSON_IsString(id) || !cJSON_IsString(language) || !cJSON_IsString(zone) ||
        !id->valuestring || !language->valuestring || !zone->valuestring ||
        std::strlen(id->valuestring) > CLOCK_DATE_ID_MAX_BYTES || std::strlen(zone->valuestring) > 80) {
        return ESP_ERR_INVALID_ARG;
    }
    std::memset(&config, 0, sizeof(config));
    std::strncpy(config.id, id->valuestring, sizeof(config.id) - 1);
    std::strncpy(config.time_zone, zone->valuestring, sizeof(config.time_zone) - 1);
    if (std::strcmp(language->valuestring, "default") == 0) config.language = ClockDateLanguage::Default;
    else if (std::strcmp(language->valuestring, "zh") == 0) config.language = ClockDateLanguage::Chinese;
    else if (std::strcmp(language->valuestring, "en") == 0) config.language = ClockDateLanguage::English;
    else return ESP_ERR_INVALID_ARG;
    if (!valid_id(config.id)) return ESP_ERR_INVALID_ARG;
    if (!time_service_timezone_supported(config.time_zone)) return ESP_ERR_NOT_SUPPORTED;
    return ESP_OK;
}

bool add_bool(cJSON *response, const char *key, bool value) {
    return cJSON_AddBoolToObject(response, key, value) != nullptr;
}

esp_err_t clock_config_handler(uint32_t, const uint8_t *input, ssize_t input_len,
                               uint8_t **output, ssize_t *output_len, void *) {
    if (!input || !output || !output_len || input_len <= 0 || input_len > 512) return ESP_ERR_INVALID_ARG;
    *output = nullptr;
    *output_len = 0;
    cJSON *request = cJSON_ParseWithLength(reinterpret_cast<const char *>(input), static_cast<size_t>(input_len));
    if (!request || !cJSON_IsObject(request)) {
        cJSON_Delete(request);
        return ESP_ERR_INVALID_ARG;
    }
    const cJSON *op = cJSON_GetObjectItemCaseSensitive(request, "op");
    if (!cJSON_IsString(op) || !op->valuestring) {
        cJSON_Delete(request);
        return ESP_ERR_INVALID_ARG;
    }
    char operation[24]{};
    const size_t operation_length = std::strlen(op->valuestring);
    if (operation_length == 0 || operation_length >= sizeof(operation)) {
        cJSON_Delete(request);
        return ESP_ERR_INVALID_ARG;
    }
    std::memcpy(operation, op->valuestring, operation_length + 1);
    esp_err_t result = ESP_OK;
    if (std::strcmp(operation, "replace-begin") == 0) {
        result = clock_date_component_replace_begin();
    } else if (std::strcmp(operation, "replace-put") == 0) {
        ClockDateConfig config{};
        result = decode_config(request, config);
        if (result == ESP_OK) result = clock_date_component_replace_put(config);
    } else if (std::strcmp(operation, "replace-commit") == 0) {
        result = clock_date_component_replace_commit();
    } else if (std::strcmp(operation, "replace-abort") == 0) {
        clock_date_component_replace_abort();
    } else {
        result = ESP_ERR_INVALID_ARG;
    }
    cJSON_Delete(request);

    const char *error = result == ESP_ERR_NOT_SUPPORTED ? "unsupported-time-zone" :
        result == ESP_ERR_INVALID_SIZE ? "active-limit" :
        result == ESP_ERR_NO_MEM ? "capacity" : result == ESP_ERR_INVALID_ARG ? "invalid-config" :
        result == ESP_ERR_INVALID_STATE ? "transaction-state" : result == ESP_OK ? nullptr : "storage";
    cJSON *response = cJSON_CreateObject();
    if (!response) return ESP_ERR_NO_MEM;
    bool ok = add_bool(response, "ok", result == ESP_OK);
    if (ok && error) ok = cJSON_AddStringToObject(response, "error", error) != nullptr;
    if (ok) ok = cJSON_AddStringToObject(response, "op", operation) != nullptr;
    char *json = ok ? cJSON_PrintUnformatted(response) : nullptr;
    cJSON_Delete(response);
    if (!json) return ESP_ERR_NO_MEM;
    *output = reinterpret_cast<uint8_t *>(json);
    *output_len = static_cast<ssize_t>(std::strlen(json));
    return ESP_OK;
}
}

#if CONFIG_MSP_ENABLE_FAULT_INJECTION_SELFTEST
esp_err_t clock_date_fault_test_response_lifetime() {
    constexpr char request[] = "{\"op\":\"fi-invalid-op\"}";
    uint8_t *output = nullptr;
    ssize_t output_length = 0;
    const esp_err_t handler_result = clock_config_handler(
        0, reinterpret_cast<const uint8_t *>(request), sizeof(request) - 1,
        &output, &output_length, nullptr);
    bool passed = false;
    if (handler_result == ESP_OK && output && output_length > 0) {
        cJSON *response = cJSON_ParseWithLength(reinterpret_cast<const char *>(output),
                                                static_cast<size_t>(output_length));
        const cJSON *ok = cJSON_GetObjectItemCaseSensitive(response, "ok");
        const cJSON *op = cJSON_GetObjectItemCaseSensitive(response, "op");
        const cJSON *error = cJSON_GetObjectItemCaseSensitive(response, "error");
        passed = cJSON_IsBool(ok) && !cJSON_IsTrue(ok) && cJSON_IsString(op) && op->valuestring &&
                 std::strcmp(op->valuestring, "fi-invalid-op") == 0 && cJSON_IsString(error) &&
                 std::strcmp(error->valuestring, "invalid-config") == 0;
        cJSON_Delete(response);
    }
    cJSON_free(output);
    return passed ? ESP_OK : ESP_FAIL;
}
#endif

namespace {
esp_err_t validate_store(const ClockStoreV1 &store) {
    if (store.magic != STORE_MAGIC || store.version != STORE_VERSION ||
        store.count > CLOCK_DATE_MAX_INSTANCES) return ESP_ERR_INVALID_STATE;
    for (size_t i = 0; i < store.count; ++i) {
        if (store.records[i].record.used != 1 ||
            store.records[i].record.id[CLOCK_DATE_ID_MAX_BYTES] != '\0' ||
            store.records[i].zone[sizeof(store.records[i].zone) - 1] != '\0') {
            return ESP_ERR_INVALID_STATE;
        }
        ClockDateConfig config{};
        std::strncpy(config.id, store.records[i].record.id, sizeof(config.id) - 1);
        config.language = static_cast<ClockDateLanguage>(store.records[i].record.language);
        std::strncpy(config.time_zone, store.records[i].zone, sizeof(config.time_zone) - 1);
        ClockRecord validation{};
        if (!store.records[i].record.used || encode_config(config, validation) != ESP_OK ||
            validation.language != store.records[i].record.language) return ESP_ERR_INVALID_STATE;
        for (size_t j = 0; j < i; ++j) {
            if (std::strcmp(store.records[i].record.id, store.records[j].record.id) == 0) return ESP_ERR_INVALID_STATE;
        }
    }
    return ESP_OK;
}

esp_err_t validate_persisted_store(const ClockStoreV1 &store, size_t stored_size) {
    const esp_err_t valid = validate_store(store);
    if (valid != ESP_OK) return valid;
    if (stored_size != sizeof(ClockStoreV1) && stored_size != persisted_store_size(store))
        return ESP_ERR_INVALID_SIZE;
    return ESP_OK;
}
}

esp_err_t clock_date_component_init() {
    if (initialized) return ESP_ERR_INVALID_STATE;
    if (!clock_config_scratch.init()) return ESP_ERR_NO_MEM;
    esp_err_t result = settings.load_bounded(NVS_KEY, offsetof(ClockStoreV1, records), validate_persisted_store);
    if (result != ESP_OK) return result;
    result = latest_data.init();
    if (result != ESP_OK) return result;
    result = component_runtime_register(clock_job, nullptr, 0,
        COMPONENT_EVENT_CONFIG_CHANGED | COMPONENT_EVENT_TIME_SYNCED);
    if (result != ESP_OK) return result;
    initialized = true;
    uint8_t count = 0;
    settings.read([&](const ClockStoreV1 &store, uint32_t) { count = store.count; });
    result = component::active_workset_register(component::ActiveKind::ClockDate, count);
    if (result != ESP_OK) {
        initialized = false;
        return result;
    }
    ESP_LOGI(TAG, "Loaded bounded clock/date config: instances=%u capacity=%u",
             static_cast<unsigned>(count), static_cast<unsigned>(CLOCK_DATE_MAX_INSTANCES));
    return ESP_OK;
}

esp_err_t clock_date_component_replace_begin() { return transaction.begin(); }

esp_err_t clock_date_component_replace_put(const ClockDateConfig &config) {
    StoredClock candidate{};
    const esp_err_t result = encode_config(config, candidate.record);
    if (result != ESP_OK) return result;
    std::strncpy(candidate.zone, config.time_zone, sizeof(candidate.zone) - 1);
    return transaction.put(candidate, [](const StoredClock &value) { return value.record.id; });
}

esp_err_t clock_date_component_replace_commit() {
    return transaction.commit([](StoredClock *values, size_t count, ClockStoreV1 &store) {
        return apply_records(values, count, store);
    });
}

void clock_date_component_replace_abort() { transaction.abort(); }

esp_err_t clock_date_component_get(const char *id, ClockDateConfig &config,
                                   ClockDateSnapshot &snapshot, bool &found,
                                   component::DataMeta *metadata) {
    if (!valid_id(id)) return ESP_ERR_INVALID_ARG;
    snapshot = ClockDateSnapshot{};
    if (metadata) *metadata = component::DataMeta{};
    found = false;
    ClockConfigScratchLease lease{};
    if (!lease) return ESP_ERR_NO_MEM;
    ClockConfigScratch &scratch = lease.scratch;
    size_t count = 0;
    const esp_err_t copied = copy_manager_configs(scratch, count);
    if (copied != ESP_OK) return copied;
    if (count > CLOCK_DATE_MAX_INSTANCES) return ESP_ERR_INVALID_SIZE;
    size_t index = 0;
    for (; index < count; ++index) {
        if (std::strcmp(scratch.configs[index].id, id) == 0) {
            config = scratch.configs[index];
            component::DataMeta meta{};
            (void)latest_data.copy(index, scratch.revisions[index], snapshot, meta);
            if (metadata) *metadata = meta;
            if (!meta.valid || meta.stale) snapshot.valid = false;
            found = true;
            break;
        }
    }
    if (!found) return ESP_OK;
    if (!snapshot.valid) return ESP_ERR_NOT_FINISHED;
    return ESP_OK;
}

esp_err_t clock_date_component_copy_views(ClockDateComponentView *views, size_t capacity,
                                          size_t &count) {
    count = 0;
    if (!initialized) return ESP_ERR_INVALID_STATE;
    if (!views && capacity != 0) return ESP_ERR_INVALID_ARG;
    if (!views) return component_config::copy_clock_configs(nullptr, nullptr, 0, count);
    ClockConfigScratchLease lease{};
    if (!lease) return ESP_ERR_NO_MEM;
    ClockConfigScratch &scratch = lease.scratch;
    size_t copied = 0;
    const esp_err_t result = copy_manager_configs(scratch, copied);
    if (result != ESP_OK) return result;
    if (copied > capacity) return ESP_ERR_INVALID_SIZE;
    for (size_t index = 0; index < copied; ++index) {
        auto &view = views[index];
        view = ClockDateComponentView{};
        view.config = scratch.configs[index];
        (void)latest_data.copy(index, scratch.revisions[index], view.data, view.meta);
    }
    count = copied;
    return ESP_OK;
}

esp_err_t clock_date_component_export_legacy_configs(ClockDateConfig *configs, size_t capacity,
                                                     size_t &count) {
    count = 0;
    if (!initialized) return ESP_ERR_INVALID_STATE;
    if ((!configs && capacity != 0) || capacity > CLOCK_DATE_MAX_INSTANCES)
        return ESP_ERR_INVALID_ARG;
    bool insufficient_capacity = false;
    bool invalid_store = false;
    settings.read([&](const ClockStoreV1 &store, uint32_t) {
        if (store.count > CLOCK_DATE_MAX_INSTANCES) {
            invalid_store = true;
            return;
        }
        count = store.count;
        if (!configs) return;
        if (store.count > capacity) {
            insufficient_capacity = true;
            return;
        }
        for (size_t index = 0; index < store.count; ++index) {
            ClockDateConfig &config = configs[index];
            config = {};
            std::strncpy(config.id, store.records[index].record.id, sizeof(config.id) - 1);
            config.language = static_cast<ClockDateLanguage>(store.records[index].record.language);
            std::strncpy(config.time_zone, store.records[index].zone, sizeof(config.time_zone) - 1);
        }
    });
    if (invalid_store || insufficient_capacity) {
        if (configs && capacity) std::memset(configs, 0, sizeof(ClockDateConfig) * capacity);
        count = 0;
        return invalid_store ? ESP_ERR_INVALID_STATE : ESP_ERR_INVALID_SIZE;
    }
    return ESP_OK;
}

esp_err_t register_clock_config_endpoint() {
    return wifi_prov_mgr_endpoint_register("clock-config", clock_config_handler, nullptr);
}
