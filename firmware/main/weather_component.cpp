#include "weather_component.hpp"
#include "bounded_text.hpp"
#include "component_config_manager.hpp"

#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstring>

#include "cJSON.h"
#include "component_runtime.hpp"
#include "component_storage.hpp"
#include "weather_component_policy.hpp"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/portmacro.h"
#include "freertos/semphr.h"
#include "network_scheduler.hpp"
#include "qweather_service.hpp"
#include "wifi_provisioning/manager.h"

namespace {
constexpr char TAG[] = "weather-component";
constexpr char NVS_KEY[] = "weather_v1";
constexpr uint32_t STORE_MAGIC = 0x57454131;  // WEA1
constexpr uint8_t STORE_VERSION = 1;
constexpr int64_t WEATHER_REFRESH_INTERVAL_US = 2LL * 60LL * 60LL * 1000000LL;
constexpr int64_t WEATHER_FAILURE_RETRY_BACKOFF_US[] = {
    5LL * 60LL * 1000000LL,
    15LL * 60LL * 1000000LL,
    30LL * 60LL * 1000000LL,
    60LL * 60LL * 1000000LL,
};
constexpr size_t WEATHER_FAILURE_RETRY_BACKOFF_COUNT =
    sizeof(WEATHER_FAILURE_RETRY_BACKOFF_US) / sizeof(WEATHER_FAILURE_RETRY_BACKOFF_US[0]);
constexpr uint32_t WEATHER_QUEUE_RETRY_MS = 1000;

struct WeatherStore {
    uint32_t magic;
    uint8_t version;
    uint8_t count;
    uint16_t reserved;
    WeatherConfig configs[WEATHER_MAX_INSTANCES];
};
constexpr size_t persisted_store_size(const WeatherStore &store) {
    return offsetof(WeatherStore, configs) + static_cast<size_t>(store.count) * sizeof(WeatherConfig);
}

static_assert(sizeof(WeatherStore) == 2888, "Preserve weather_v1 NVS layout");
static_assert(sizeof(WeatherConfig) == 160, "Temperature unit must use existing config padding");
component::Settings<WeatherStore> settings;
component::ReplaceTransaction<WeatherConfig, WEATHER_MAX_INSTANCES, WeatherStore> transaction;
component::DataBuffer<WeatherData, WEATHER_MAX_INSTANCES> latest_data;
bool initialized = false;
bool manager_reconciled = false;
portMUX_TYPE weather_mux = portMUX_INITIALIZER_UNLOCKED;

struct RuntimeSlot {
    uint32_t revision = 0;
    uint32_t job_id = 0;
    int8_t config_index = -1;
    int64_t next_due_us = 0;
    bool configured = false;
    bool pending = false;
    bool in_flight = false;
    uint8_t failure_count = 0;
};
static_assert(sizeof(RuntimeSlot) <= 32, "Weather retry metadata must fit the existing runtime slot budget");

RuntimeSlot runtime_slots[WEATHER_MAX_INSTANCES]{};
uint64_t runtime_instance_keys[WEATHER_MAX_INSTANCES]{};
uint32_t next_weather_job_id = 1;
bool same_runtime_config(const WeatherConfig &left, const WeatherConfig &right);
uint32_t weather_runtime_job(void *, uint32_t events);

struct WeatherConfigScratch {
    WeatherConfig *configs = nullptr;
    uint32_t *revisions = nullptr;
    StaticSemaphore_t mutex_storage{};
    SemaphoreHandle_t mutex = xSemaphoreCreateMutexStatic(&mutex_storage);
    bool init() const { return mutex != nullptr; }
    bool ensure() {
        if (!configs) configs = static_cast<WeatherConfig *>(heap_caps_calloc(
            WEATHER_MAX_INSTANCES, sizeof(WeatherConfig), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
        if (!revisions) revisions = static_cast<uint32_t *>(heap_caps_calloc(
            WEATHER_MAX_INSTANCES, sizeof(uint32_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
        if (ready()) return true;
        if (configs) { std::memset(configs, 0, sizeof(WeatherConfig) * WEATHER_MAX_INSTANCES); heap_caps_free(configs); configs = nullptr; }
        if (revisions) { std::memset(revisions, 0, sizeof(uint32_t) * WEATHER_MAX_INSTANCES); heap_caps_free(revisions); revisions = nullptr; }
        return false;
    }
    bool ready() const { return configs && revisions; }
    bool lock(TickType_t timeout = portMAX_DELAY) { return mutex && xSemaphoreTake(mutex, timeout) == pdTRUE; }
    void unlock() { if (mutex) xSemaphoreGive(mutex); }
};
WeatherConfigScratch weather_config_scratch{};
struct WeatherConfigScratchLease {
    WeatherConfigScratch &scratch = weather_config_scratch;
    bool held = scratch.lock();
    ~WeatherConfigScratchLease() { if (held) scratch.unlock(); }
    explicit operator bool() const { return held; }
};

esp_err_t copy_manager_configs(WeatherConfigScratch &scratch, size_t &count) {
    esp_err_t result = ESP_OK;
    count = 0;
    if (!scratch.ready()) {
        result = component_config::copy_weather_configs(nullptr, nullptr, 0, count);
        if (result != ESP_OK || count == 0) return result;
        if (count > WEATHER_MAX_INSTANCES) return ESP_ERR_INVALID_SIZE;
        if (!scratch.ensure()) return ESP_ERR_NO_MEM;
    }
    result = component_config::copy_weather_configs(scratch.configs, scratch.revisions,
        WEATHER_MAX_INSTANCES, count);
    if (result == ESP_OK && count == 0) {
        std::memset(scratch.configs, 0, sizeof(WeatherConfig) * WEATHER_MAX_INSTANCES);
        std::memset(scratch.revisions, 0, sizeof(uint32_t) * WEATHER_MAX_INSTANCES);
    }
    return result;
}

uint64_t weather_instance_key(const char *id) {
    if (!id || !*id) return 0;
    uint64_t hash = UINT64_C(14695981039346656037);
    for (const unsigned char *cursor = reinterpret_cast<const unsigned char *>(id); *cursor; ++cursor) {
        hash ^= *cursor;
        hash *= UINT64_C(1099511628211);
    }
    return hash ? hash : 1;
}

struct WeatherReconcileActions {
    uint32_t cancel_job_ids[WEATHER_MAX_INSTANCES]{};
    size_t cancel_count = 0;
};

uint32_t allocate_weather_job_id_locked() {
    for (size_t attempt = 0; attempt <= WEATHER_MAX_INSTANCES; ++attempt) {
        const uint32_t candidate = next_weather_job_id++;
        if (next_weather_job_id == 0) next_weather_job_id = 1;
        if (candidate == 0) continue;
        bool already_in_flight = false;
        for (const auto &slot : runtime_slots) {
            if (slot.in_flight && slot.job_id == candidate) {
                already_in_flight = true;
                break;
            }
        }
        if (!already_in_flight) return candidate;
    }
    return 0;
}

bool valid_id(const char *id) {
    if (!id) return false;
    const size_t length = std::strlen(id);
    if (length == 0 || length > WEATHER_ID_MAX_BYTES) return false;
    for (size_t i = 0; i < length; ++i) {
        const char ch = id[i];
        if (!((ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') ||
              (ch >= '0' && ch <= '9') || ch == '_' || ch == '-')) return false;
    }
    return true;
}

bool valid_city(const char *city) {
    if (!city) return false;
    const size_t length = std::strlen(city);
    if (length == 0 || length > WEATHER_CITY_MAX_BYTES) return false;
    for (const unsigned char *p = reinterpret_cast<const unsigned char *>(city); *p; ++p) {
        if (*p < 0x20 || *p == 0x7f) return false;
    }
    return true;
}

esp_err_t validate_config(const WeatherConfig &config) {
    if (!std::memchr(config.id, '\0', sizeof(config.id)) ||
        !std::memchr(config.city, '\0', sizeof(config.city))) return ESP_ERR_INVALID_ARG;
    if (!valid_id(config.id) || !valid_city(config.city)) return ESP_ERR_INVALID_ARG;
    if (config.latitude_e7 < -900000000 || config.latitude_e7 > 900000000 ||
        config.longitude_e7 < -1800000000 || config.longitude_e7 > 1800000000) return ESP_ERR_INVALID_ARG;
    if (static_cast<uint8_t>(config.coordinate_system) > static_cast<uint8_t>(WeatherCoordinateSystem::Gcj02) ||
        static_cast<uint8_t>(config.language) > static_cast<uint8_t>(WeatherLanguage::English) ||
        static_cast<uint8_t>(config.temperature_unit) > static_cast<uint8_t>(WeatherTemperatureUnit::Fahrenheit)) return ESP_ERR_INVALID_ARG;
    return ESP_OK;
}

bool same_runtime_config(const WeatherConfig &left, const WeatherConfig &right) {
    return std::strcmp(left.id, right.id) == 0 &&
        std::strcmp(left.city, right.city) == 0 &&
        left.latitude_e7 == right.latitude_e7 && left.longitude_e7 == right.longitude_e7 &&
        left.coordinate_system == right.coordinate_system && left.language == right.language;
}

void sort_configs(WeatherConfig *values,size_t count){
    for(size_t i=1;i<count;++i){
        const WeatherConfig value=values[i];
        size_t position=i;
        while(position>0&&std::strcmp(values[position-1].id,value.id)>0){
            values[position]=values[position-1];
            --position;
        }
        values[position]=value;
    }
}

void apply_published_config(uint32_t configured_mask, uint32_t changed_mask,
                            uint32_t refresh_mask,
                            const int8_t config_index_by_slot[WEATHER_MAX_INSTANCES],
                            WeatherReconcileActions &actions) {
    const int64_t now = esp_timer_get_time();
    uint32_t reset_revisions[WEATHER_MAX_INSTANCES]{};
    portENTER_CRITICAL(&weather_mux);
    for (size_t index = 0; index < WEATHER_MAX_INSTANCES; ++index) {
        auto &slot = runtime_slots[index];
        slot.config_index = config_index_by_slot[index];
        if ((changed_mask & (1U << index)) == 0) continue;
        if (slot.in_flight && slot.job_id && actions.cancel_count < WEATHER_MAX_INSTANCES) {
            actions.cancel_job_ids[actions.cancel_count] = slot.job_id;
            ++actions.cancel_count;
        }
        slot.configured = (configured_mask & (1U << index)) != 0;
        slot.revision = component::next_revision(slot.revision);
        slot.failure_count = 0;
        slot.pending = slot.configured && (refresh_mask & (1U << index)) != 0;
        slot.next_due_us = !slot.configured ? 0 : slot.pending ? now : now + WEATHER_REFRESH_INTERVAL_US;
        reset_revisions[index] = slot.revision;
    }
    portEXIT_CRITICAL(&weather_mux);
    for (size_t index = 0; index < WEATHER_MAX_INSTANCES; ++index)
        if (reset_revisions[index]) latest_data.reset(index, reset_revisions[index]);
}

void cancel_reconciled_jobs(const WeatherReconcileActions &actions) {
    for (size_t index = 0; index < actions.cancel_count; ++index) {
        // The scheduler completion hook owns in-flight cleanup for both queued
        // cancellation and jobs that are already executing.
        (void)network::cancel(network::JobKind::QWeatherWeatherRefresh,
                              actions.cancel_job_ids[index]);
    }
}

void reconcile_manager_configs(const WeatherConfig *configs, const uint32_t *config_revisions,
                               size_t count, WeatherReconcileActions &actions) {
    uint64_t keys[WEATHER_MAX_INSTANCES]{};
    int8_t config_index_by_slot[WEATHER_MAX_INSTANCES];
    bool slot_reserved[WEATHER_MAX_INSTANCES]{};
    uint32_t changed_mask = 0;
    uint32_t configured_mask = 0;
    uint32_t refresh_mask = 0;
    for (size_t i = 0; i < WEATHER_MAX_INSTANCES; ++i) {
        config_index_by_slot[i] = -1;
    }
    for (size_t i = 0; i < count; ++i) keys[i] = weather_instance_key(configs[i].id);

    portENTER_CRITICAL(&weather_mux);
    for (size_t config_index = 0; config_index < count; ++config_index) {
        int8_t slot_index = -1;
        for (size_t slot = 0; slot < WEATHER_MAX_INSTANCES; ++slot) {
            if (!slot_reserved[slot] && runtime_slots[slot].configured &&
                runtime_instance_keys[slot] == keys[config_index]) {
                slot_index = static_cast<int8_t>(slot);
                break;
            }
        }
        if (slot_index < 0) {
            for (size_t slot = 0; slot < WEATHER_MAX_INSTANCES; ++slot) {
                if (!slot_reserved[slot]) {
                    slot_index = static_cast<int8_t>(slot);
                    break;
                }
            }
        }
        if (slot_index < 0) continue;
        const size_t slot = static_cast<size_t>(slot_index);
        slot_reserved[slot] = true;
        config_index_by_slot[slot] = static_cast<int8_t>(config_index);
        configured_mask |= 1U << slot;
        const bool unchanged = runtime_slots[slot].configured &&
            runtime_instance_keys[slot] == keys[config_index] &&
            runtime_slots[slot].revision == config_revisions[config_index];
        if (!unchanged) {
            changed_mask |= 1U << slot;
            refresh_mask |= 1U << slot;
        }
    }
    for (size_t slot = 0; slot < WEATHER_MAX_INSTANCES; ++slot) {
        if (runtime_slots[slot].configured && !slot_reserved[slot]) changed_mask |= 1U << slot;
    }
    const int64_t now = esp_timer_get_time();
    uint32_t reset_revisions[WEATHER_MAX_INSTANCES]{};
    for (size_t slot = 0; slot < WEATHER_MAX_INSTANCES; ++slot) {
        auto &runtime = runtime_slots[slot];
        const int8_t config_index = config_index_by_slot[slot];
        runtime.config_index = config_index;
        if ((changed_mask & (1U << slot)) == 0) continue;
        if (runtime.in_flight && runtime.job_id && actions.cancel_count < WEATHER_MAX_INSTANCES)
            actions.cancel_job_ids[actions.cancel_count++] = runtime.job_id;
        runtime.configured = config_index >= 0;
        runtime.revision = runtime.configured
            ? config_revisions[static_cast<size_t>(config_index)]
            : component::next_revision(runtime.revision);
        runtime.failure_count = 0;
        runtime.pending = runtime.configured && (refresh_mask & (1U << slot)) != 0;
        runtime.next_due_us = !runtime.configured ? 0 : runtime.pending ? now : now + WEATHER_REFRESH_INTERVAL_US;
        runtime.job_id = 0;
        runtime.in_flight = false;
        runtime_instance_keys[slot] = runtime.configured ? keys[static_cast<size_t>(config_index)] : 0;
        reset_revisions[slot] = runtime.revision;
    }
    portEXIT_CRITICAL(&weather_mux);
    for (size_t slot = 0; slot < WEATHER_MAX_INSTANCES; ++slot)
        if (reset_revisions[slot]) latest_data.reset(slot, reset_revisions[slot]);
}

esp_err_t apply_configs(WeatherConfig *candidate, size_t count, WeatherStore &store) {
    if (count > WEATHER_MAX_INSTANCES) return ESP_ERR_NO_MEM;
    std::memset(&store, 0, sizeof(store));
    store.magic = STORE_MAGIC;
    store.version = STORE_VERSION;
    store.count = static_cast<uint8_t>(count);
    if (count) std::memcpy(store.configs, candidate, sizeof(WeatherConfig) * count);
    sort_configs(store.configs,count);

    const char *previous_ids[WEATHER_MAX_INSTANCES]{};
    const char *next_ids[WEATHER_MAX_INSTANCES]{};
    int8_t old_slot_by_config[WEATHER_MAX_INSTANCES];
    for (size_t index = 0; index < WEATHER_MAX_INSTANCES; ++index) {
        old_slot_by_config[index] = -1;
    }
    weather_component::policy::StableSlotPlan<WEATHER_MAX_INSTANCES> slot_plan{};
    uint32_t configured_mask = 0;
    uint32_t changed_mask = 0;
    uint32_t refresh_mask = 0;
    bool plan_valid = true;
    settings.read([&](const WeatherStore &previous, uint32_t) {
        for (size_t index = 0; index < previous.count; ++index)
            previous_ids[index] = previous.configs[index].id;
        for (size_t index = 0; index < store.count; ++index)
            next_ids[index] = store.configs[index].id;
        portENTER_CRITICAL(&weather_mux);
        for (size_t slot_index = 0; slot_index < WEATHER_MAX_INSTANCES; ++slot_index) {
            const auto &slot = runtime_slots[slot_index];
            if (slot.configured && slot.config_index >= 0 &&
                static_cast<size_t>(slot.config_index) < previous.count)
                old_slot_by_config[static_cast<size_t>(slot.config_index)] = static_cast<int8_t>(slot_index);
        }
        portEXIT_CRITICAL(&weather_mux);

        slot_plan = weather_component::policy::plan_stable_slots(
            previous_ids, old_slot_by_config, previous.count, next_ids, store.count);
        if (!slot_plan.valid) {
            plan_valid = false;
            return;
        }
        configured_mask = slot_plan.configured_mask;
        for (size_t slot_index = 0; slot_index < WEATHER_MAX_INSTANCES; ++slot_index) {
            const int8_t next_index = slot_plan.config_index_by_slot[slot_index];
            if (next_index < 0) continue;
            const int8_t previous_index = slot_plan.previous_index_by_slot[slot_index];
            if (previous_index < 0 || !same_runtime_config(
                    previous.configs[static_cast<size_t>(previous_index)],
                    store.configs[static_cast<size_t>(next_index)])) {
                changed_mask |= 1U << slot_index;
                refresh_mask |= 1U << slot_index;
            }
        }

        for (size_t previous_index = 0; previous_index < previous.count; ++previous_index) {
            const int8_t slot_index = old_slot_by_config[previous_index];
            if (slot_index >= 0 &&
                slot_plan.config_index_by_slot[static_cast<size_t>(slot_index)] < 0)
                changed_mask |= 1U << slot_index;
        }
    });
    if (!plan_valid) return ESP_ERR_INVALID_STATE;

    WeatherReconcileActions actions{};
    bool changed = false;
    const esp_err_t result = component::active_workset_replace(
        component::ActiveKind::Weather, count, [&]() {
            return settings.replace_bounded(store, persisted_store_size(store), changed, false,
                [&](const WeatherStore &, uint32_t) {
                    apply_published_config(configured_mask, changed_mask, refresh_mask,
                                                   slot_plan.config_index_by_slot, actions);
                });
        });
    if (result != ESP_OK) return result;
    cancel_reconciled_jobs(actions);
    component_runtime_notify(changed ? COMPONENT_EVENT_CONFIG_CHANGED : COMPONENT_EVENT_WEATHER_REFRESH_REQUESTED);
    uint8_t refresh_count = changed ? 0 : static_cast<uint8_t>(count);
    if (changed) {
        for (size_t index = 0; index < WEATHER_MAX_INSTANCES; ++index)
            if (refresh_mask & (1U << index)) ++refresh_count;
    }
    ESP_LOGI(TAG, "Weather settings %s: instances=%u refresh_queued=%u",
             changed ? "saved" : "unchanged", static_cast<unsigned>(count),
             static_cast<unsigned>(refresh_count));
    return ESP_OK;
}

esp_err_t validate_store(const WeatherStore &store) {
    if (store.magic != STORE_MAGIC || store.version != STORE_VERSION ||
        store.count > WEATHER_MAX_INSTANCES) return ESP_ERR_INVALID_STATE;
    for (size_t i = 0; i < store.count; ++i) {
        if (validate_config(store.configs[i]) != ESP_OK) return ESP_ERR_INVALID_STATE;
        for (size_t j = 0; j < i; ++j)
            if (std::strcmp(store.configs[i].id, store.configs[j].id) == 0) return ESP_ERR_INVALID_STATE;
    }
    return ESP_OK;
}

esp_err_t validate_persisted_store(const WeatherStore &store, size_t stored_size) {
    const esp_err_t valid = validate_store(store);
    if (valid != ESP_OK) return valid;
    if (stored_size != sizeof(WeatherStore) && stored_size != persisted_store_size(store))
        return ESP_ERR_INVALID_SIZE;
    return ESP_OK;
}

esp_err_t decode_config(const cJSON *json, WeatherConfig &config) {
    const cJSON *id = cJSON_GetObjectItemCaseSensitive(json, "id");
    const cJSON *city = cJSON_GetObjectItemCaseSensitive(json, "city");
    const cJSON *latitude = cJSON_GetObjectItemCaseSensitive(json, "latitude");
    const cJSON *longitude = cJSON_GetObjectItemCaseSensitive(json, "longitude");
    const cJSON *system = cJSON_GetObjectItemCaseSensitive(json, "coordinateSystem");
    const cJSON *language = cJSON_GetObjectItemCaseSensitive(json, "language");
    const cJSON *temperature_unit = cJSON_GetObjectItemCaseSensitive(json, "temperatureUnit");
    if (!cJSON_IsString(id) || !cJSON_IsString(city) || !cJSON_IsNumber(latitude) ||
        !cJSON_IsNumber(longitude) || !cJSON_IsString(system) || !cJSON_IsString(language) ||
        !id->valuestring || !city->valuestring || !system->valuestring || !language->valuestring ||
        std::strlen(id->valuestring) > WEATHER_ID_MAX_BYTES ||
        std::strlen(city->valuestring) > WEATHER_CITY_MAX_BYTES ||
        !std::isfinite(latitude->valuedouble) || !std::isfinite(longitude->valuedouble)) return ESP_ERR_INVALID_ARG;
    if (latitude->valuedouble < -90 || latitude->valuedouble > 90 ||
        longitude->valuedouble < -180 || longitude->valuedouble > 180) return ESP_ERR_INVALID_ARG;

    config = WeatherConfig{};
    std::strncpy(config.id, id->valuestring, sizeof(config.id) - 1);
    std::strncpy(config.city, city->valuestring, sizeof(config.city) - 1);
    config.latitude_e7 = static_cast<int32_t>(std::llround(latitude->valuedouble * 10000000.0));
    config.longitude_e7 = static_cast<int32_t>(std::llround(longitude->valuedouble * 10000000.0));
    if (std::strcmp(system->valuestring, "WGS84") == 0) config.coordinate_system = WeatherCoordinateSystem::Wgs84;
    else if (std::strcmp(system->valuestring, "GCJ02") == 0) config.coordinate_system = WeatherCoordinateSystem::Gcj02;
    else return ESP_ERR_INVALID_ARG;
    if (std::strcmp(language->valuestring, "default") == 0) config.language = WeatherLanguage::Default;
    else if (std::strcmp(language->valuestring, "zh") == 0) config.language = WeatherLanguage::Chinese;
    else if (std::strcmp(language->valuestring, "en") == 0) config.language = WeatherLanguage::English;
    else return ESP_ERR_INVALID_ARG;
    if (!temperature_unit) config.temperature_unit = WeatherTemperatureUnit::Celsius;
    else if (cJSON_IsString(temperature_unit) && temperature_unit->valuestring &&
             std::strcmp(temperature_unit->valuestring, "c") == 0)
        config.temperature_unit = WeatherTemperatureUnit::Celsius;
    else if (cJSON_IsString(temperature_unit) && temperature_unit->valuestring &&
             std::strcmp(temperature_unit->valuestring, "f") == 0)
        config.temperature_unit = WeatherTemperatureUnit::Fahrenheit;
    else return ESP_ERR_INVALID_ARG;
    return validate_config(config);
}

esp_err_t weather_config_handler(uint32_t, const uint8_t *input, ssize_t input_len,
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
    if (!component::copy_bounded_text(op->valuestring, operation)) {
        cJSON_Delete(request);
        return ESP_ERR_INVALID_ARG;
    }
    esp_err_t result = ESP_OK;
    if (std::strcmp(operation, "replace-begin") == 0) result = weather_component_replace_begin();
    else if (std::strcmp(operation, "replace-put") == 0) {
        WeatherConfig config{};
        result = decode_config(request, config);
        if (result == ESP_OK) result = weather_component_replace_put(config);
    } else if (std::strcmp(operation, "replace-commit") == 0) result = weather_component_replace_commit();
    else if (std::strcmp(operation, "replace-abort") == 0) weather_component_replace_abort();
    else result = ESP_ERR_INVALID_ARG;
    cJSON_Delete(request);

    const char *error = result == ESP_ERR_INVALID_SIZE ? "active-limit" :
        result == ESP_ERR_NO_MEM ? "capacity" :
        result == ESP_ERR_INVALID_ARG ? "invalid-config" :
        result == ESP_ERR_INVALID_STATE ? "transaction-state" :
        result == ESP_OK ? nullptr : "storage";
    cJSON *response = cJSON_CreateObject();
    if (!response) return ESP_ERR_NO_MEM;
    bool ok = cJSON_AddBoolToObject(response, "ok", result == ESP_OK) != nullptr;
    if (ok && error) ok = cJSON_AddStringToObject(response, "error", error) != nullptr;
    if (ok) ok = cJSON_AddStringToObject(response, "op", operation) != nullptr;
    char *serialized = ok ? cJSON_PrintUnformatted(response) : nullptr;
    cJSON_Delete(response);
    if (!serialized) return ESP_ERR_NO_MEM;
    *output = reinterpret_cast<uint8_t *>(serialized);
    *output_len = static_cast<ssize_t>(std::strlen(serialized));
    return ESP_OK;
}

uint32_t weather_runtime_job(void *, uint32_t events) {
    if (!initialized) return 0;
    if (!manager_reconciled || (events & COMPONENT_EVENT_CONFIG_CHANGED)) {
        WeatherReconcileActions actions{};
        {
            WeatherConfigScratchLease lease{};
            if (!lease) return WEATHER_QUEUE_RETRY_MS;
            WeatherConfigScratch &scratch = lease.scratch;
            size_t count = 0;
            const esp_err_t copied = copy_manager_configs(scratch, count);
            if (copied != ESP_OK || count > WEATHER_MAX_INSTANCES) return WEATHER_QUEUE_RETRY_MS;
            reconcile_manager_configs(scratch.configs, scratch.revisions, count, actions);
        }
        cancel_reconciled_jobs(actions);
        manager_reconciled = true;
    }
    const int64_t now = esp_timer_get_time();
    portENTER_CRITICAL(&weather_mux);
    for (size_t index = 0; index < WEATHER_MAX_INSTANCES; ++index) {
        auto &slot = runtime_slots[index];
        if (slot.configured && !slot.in_flight && slot.next_due_us > 0 && slot.next_due_us <= now) {
            slot.pending = true;
        }
        if ((events & COMPONENT_EVENT_WEATHER_REFRESH_REQUESTED) && slot.configured && !slot.in_flight) {
            slot.pending = true;
            slot.next_due_us = now;
            slot.failure_count = 0;
        }
    }
    portEXIT_CRITICAL(&weather_mux);

    for (size_t index = 0; index < WEATHER_MAX_INSTANCES; ++index) {
        uint32_t revision = 0;
        uint32_t job_id = 0;
        bool submit = false;
        const int64_t submit_now = esp_timer_get_time();
        portENTER_CRITICAL(&weather_mux);
        auto &slot = runtime_slots[index];
        if (slot.configured && slot.pending && !slot.in_flight && slot.next_due_us <= submit_now) {
            job_id = allocate_weather_job_id_locked();
            if (job_id != 0) {
                revision = slot.revision;
                slot.in_flight = true;
                slot.job_id = job_id;
                slot.pending = false;
                submit = true;
            }
        }
        portEXIT_CRITICAL(&weather_mux);
        if (!submit) continue;

        const esp_err_t result = qweather_service_submit_weather_refresh(
            static_cast<uint8_t>(index), revision, job_id);
        if (result == ESP_OK) continue;

        char enqueue_error[40]{};
        std::snprintf(enqueue_error, sizeof(enqueue_error), "enqueue-%s", esp_err_to_name(result));
        bool record_failure = false;
        portENTER_CRITICAL(&weather_mux);
        auto &failed_slot = runtime_slots[index];
        if (failed_slot.in_flight && failed_slot.job_id == job_id && failed_slot.revision == revision) {
            failed_slot.in_flight = false;
            failed_slot.job_id = 0;
            if (result == ESP_ERR_NO_MEM || result == ESP_ERR_TIMEOUT || result == ESP_ERR_INVALID_STATE) {
                failed_slot.pending = true;
                failed_slot.next_due_us = esp_timer_get_time() + static_cast<int64_t>(WEATHER_QUEUE_RETRY_MS) * 1000;
            } else {
                failed_slot.pending = false;
                failed_slot.next_due_us = esp_timer_get_time() + WEATHER_REFRESH_INTERVAL_US;
                record_failure = true;
            }
        }
        portEXIT_CRITICAL(&weather_mux);
        if (record_failure) latest_data.fail(index, revision, enqueue_error);
        ESP_LOGW(TAG, "Weather refresh enqueue failed: slot=%u error=%s",
                 static_cast<unsigned>(index), esp_err_to_name(result));
    }

    int64_t nearest_due = 0;
    const int64_t finish_now = esp_timer_get_time();
    portENTER_CRITICAL(&weather_mux);
    for (const auto &slot : runtime_slots) {
        if (!slot.configured || slot.in_flight) continue;
        if (nearest_due == 0 || slot.next_due_us < nearest_due) nearest_due = slot.next_due_us;
    }
    portEXIT_CRITICAL(&weather_mux);
    if (nearest_due == 0) return 0;
    if (nearest_due <= finish_now) return 20;
    const uint64_t delay_ms = static_cast<uint64_t>((nearest_due - finish_now + 999) / 1000);
    return static_cast<uint32_t>(delay_ms > UINT32_MAX ? UINT32_MAX : delay_ms);
}
}  // namespace

esp_err_t weather_component_init() {
    if (initialized) return ESP_OK;
    if (!weather_config_scratch.init()) return ESP_ERR_NO_MEM;
    esp_err_t result = settings.load_bounded(NVS_KEY, offsetof(WeatherStore, configs), validate_persisted_store);
    if (result != ESP_OK) return result;
    result = latest_data.init();
    if (result != ESP_OK) return result;
    uint8_t configured_count = 0;
    settings.read([&](const WeatherStore &store, uint32_t) { configured_count = store.count; });
    const int64_t now = esp_timer_get_time();
    manager_reconciled = false;
    portENTER_CRITICAL(&weather_mux);
    for (size_t index = 0; index < WEATHER_MAX_INSTANCES; ++index) {
        auto &slot = runtime_slots[index];
        slot.configured = false;
        slot.config_index = -1;
        slot.pending = false;
        slot.in_flight = false;
        slot.job_id = 0;
        slot.next_due_us = 0;
        runtime_instance_keys[index] = 0;
    }
    portEXIT_CRITICAL(&weather_mux);
    initialized = true;
    result = component_runtime_register(weather_runtime_job, nullptr, 0,
        COMPONENT_EVENT_CONFIG_CHANGED | COMPONENT_EVENT_WEATHER_REFRESH_REQUESTED |
        COMPONENT_EVENT_WEATHER_RESULT | COMPONENT_EVENT_NETWORK_READY);
    if (result != ESP_OK) {
        initialized = false;
        return result;
    }
    result = component::active_workset_register(component::ActiveKind::Weather, configured_count);
    if (result != ESP_OK) {
        initialized = false;
        return result;
    }
    ESP_LOGI(TAG, "Loaded bounded weather location state: instances=%u capacity=%u; immediate refresh scheduled",
             static_cast<unsigned>(configured_count), static_cast<unsigned>(WEATHER_MAX_INSTANCES));
    return ESP_OK;
}

esp_err_t weather_component_replace_begin() { return transaction.begin(); }

esp_err_t weather_component_replace_put(const WeatherConfig &config) {
    const esp_err_t result = validate_config(config);
    if (result != ESP_OK) return result;
    WeatherConfig normalized{};
    std::memset(&normalized, 0, sizeof(normalized));
    std::strncpy(normalized.id, config.id, sizeof(normalized.id) - 1);
    std::strncpy(normalized.city, config.city, sizeof(normalized.city) - 1);
    normalized.latitude_e7 = config.latitude_e7;
    normalized.longitude_e7 = config.longitude_e7;
    normalized.coordinate_system = config.coordinate_system;
    normalized.language = config.language;
    normalized.temperature_unit = config.temperature_unit;
    return transaction.put(normalized, [](const WeatherConfig &value) { return value.id; });
}

esp_err_t weather_component_replace_commit() {
    return transaction.commit([](WeatherConfig *values, size_t count, WeatherStore &store) {
        return apply_configs(values, count, store);
    });
}

void weather_component_replace_abort() { transaction.abort(); }

bool weather_component_get_refresh_config(uint8_t slot_index, uint32_t revision,
                                          WeatherConfig &config) {
    if (slot_index >= WEATHER_MAX_INSTANCES || revision == 0) return false;
    int8_t config_index = -1;
    portENTER_CRITICAL(&weather_mux);
    const auto &runtime = runtime_slots[slot_index];
    if (runtime.configured && runtime.revision == revision) config_index = runtime.config_index;
    portEXIT_CRITICAL(&weather_mux);
    if (config_index < 0) return false;
    WeatherConfigScratchLease lease{};
    if (!lease) return false;
    WeatherConfigScratch &scratch = lease.scratch;
    size_t count = 0;
    if (copy_manager_configs(scratch, count) != ESP_OK || count > WEATHER_MAX_INSTANCES ||
        static_cast<size_t>(config_index) >= count || scratch.revisions[config_index] != revision)
        return false;
    config = scratch.configs[config_index];
    return valid_id(config.id);
}

namespace {
bool weather_slot_has_current_config(uint8_t slot_index) {
    if (slot_index >= WEATHER_MAX_INSTANCES) return false;
    int8_t config_index = -1;
    uint64_t expected_key = 0;
    uint32_t expected_revision = 0;
    portENTER_CRITICAL(&weather_mux);
    config_index = runtime_slots[slot_index].config_index;
    expected_key = runtime_instance_keys[slot_index];
    expected_revision = runtime_slots[slot_index].revision;
    portEXIT_CRITICAL(&weather_mux);
    if (config_index < 0 || !expected_key || !expected_revision) return false;
    WeatherConfigScratchLease lease{};
    if (!lease) return false;
    WeatherConfigScratch &scratch = lease.scratch;
    size_t count = 0;
    if (copy_manager_configs(scratch, count) != ESP_OK || count > WEATHER_MAX_INSTANCES ||
        static_cast<size_t>(config_index) >= count) return false;
    return scratch.revisions[config_index] == expected_revision &&
        weather_instance_key(scratch.configs[config_index].id) == expected_key;
}
}

void weather_component_publish_refresh_data(uint8_t slot_index, uint32_t revision,
                                            uint32_t job_id, const WeatherData &data) {
    if (slot_index >= WEATHER_MAX_INSTANCES || revision == 0 || job_id == 0) return;
    if (!weather_slot_has_current_config(slot_index)) return;
    bool current_config = false;
    portENTER_CRITICAL(&weather_mux);
    const auto &slot = runtime_slots[slot_index];
    current_config = slot.in_flight && slot.job_id == job_id &&
                     slot.configured && slot.revision == revision;
    portEXIT_CRITICAL(&weather_mux);
    if (!current_config) return;
    latest_data.publish(slot_index, revision, data, component::Source::Http,
                        esp_timer_get_time(), WEATHER_REFRESH_INTERVAL_US);
}

void weather_component_refresh_finished(uint8_t slot_index, uint32_t revision,
                                        uint32_t job_id, const char *error) {
    if (slot_index >= WEATHER_MAX_INSTANCES || job_id == 0) return;
    const int64_t now = esp_timer_get_time();
    char error_copy[40]{};
    if (error) std::snprintf(error_copy, sizeof(error_copy), "%s", error);
    const bool have_current = weather_slot_has_current_config(slot_index);
    bool fail_snapshot = false;
    uint32_t retry_delay_seconds = 0;
    portENTER_CRITICAL(&weather_mux);
    auto &slot = runtime_slots[slot_index];
    if (!slot.in_flight || slot.job_id != job_id) {
        portEXIT_CRITICAL(&weather_mux);
        return;
    }
    slot.in_flight = false;
    slot.job_id = 0;
    const bool current_config = slot.configured && slot.revision == revision && have_current;
    if (current_config) {
        fail_snapshot = error_copy[0] && std::strcmp(error_copy, "superseded") != 0;
        slot.pending = false;
        if (std::strcmp(error_copy, "https-failed") == 0 || std::strcmp(error_copy, "http-retry") == 0) {
            const size_t retry_index = slot.failure_count < WEATHER_FAILURE_RETRY_BACKOFF_COUNT
                ? slot.failure_count : WEATHER_FAILURE_RETRY_BACKOFF_COUNT - 1;
            if (slot.failure_count < WEATHER_FAILURE_RETRY_BACKOFF_COUNT) ++slot.failure_count;
            const int64_t delay_us = WEATHER_FAILURE_RETRY_BACKOFF_US[retry_index];
            slot.next_due_us = now + delay_us;
            retry_delay_seconds = static_cast<uint32_t>(delay_us / 1000000LL);
        } else {
            slot.failure_count = 0;
            slot.next_due_us = now + WEATHER_REFRESH_INTERVAL_US;
        }
    } else if (slot.configured) {
        slot.pending = true;
        slot.next_due_us = now;
    } else {
        slot.pending = false;
        slot.next_due_us = 0;
    }
    portEXIT_CRITICAL(&weather_mux);
    if (fail_snapshot) latest_data.fail(slot_index, revision, error_copy);
    if (retry_delay_seconds)
        ESP_LOGW(TAG, "Weather transient failure; slot=%u error=%s retry_in_s=%lu",
                 static_cast<unsigned>(slot_index), error_copy,
                 static_cast<unsigned long>(retry_delay_seconds));
    component_runtime_notify(COMPONENT_EVENT_WEATHER_RESULT);
}

namespace {
void copy_view(size_t slot_index, const WeatherConfig &config, const RuntimeSlot &runtime,
               WeatherComponentView &view) {
    view = WeatherComponentView{};
    view.config = config;
    if (runtime.configured) {
        latest_data.copy(slot_index, runtime.revision, view.data, view.meta);
        view.hasData = view.meta.valid;
        view.refreshing = runtime.in_flight || runtime.pending;
        std::memcpy(view.lastError, view.meta.error, sizeof(view.lastError));
    } else view.refreshing = true;
}
}

esp_err_t weather_component_get_view(const char *id, WeatherComponentView &view, bool &found) {
    if (!valid_id(id)) return ESP_ERR_INVALID_ARG;
    found = false;
    view = WeatherComponentView{};
    WeatherConfigScratchLease lease{};
    if (!lease) return ESP_ERR_NO_MEM;
    WeatherConfigScratch &scratch = lease.scratch;
    size_t count = 0;
    const esp_err_t copied = copy_manager_configs(scratch, count);
    if (copied != ESP_OK) return copied;
    if (count > WEATHER_MAX_INSTANCES) return ESP_ERR_INVALID_SIZE;
    for (size_t i = 0; i < count; ++i) {
        if (std::strcmp(scratch.configs[i].id, id) != 0) continue;
        portENTER_CRITICAL(&weather_mux);
        size_t slot_index = WEATHER_MAX_INSTANCES;
        RuntimeSlot runtime{};
        for (size_t slot = 0; slot < WEATHER_MAX_INSTANCES; ++slot) {
            if (runtime_slots[slot].configured && runtime_slots[slot].config_index == static_cast<int8_t>(i) &&
                runtime_slots[slot].revision == scratch.revisions[i] &&
                runtime_instance_keys[slot] == weather_instance_key(scratch.configs[i].id)) {
                slot_index = slot;
                runtime = runtime_slots[slot];
                break;
            }
        }
        portEXIT_CRITICAL(&weather_mux);
        copy_view(slot_index < WEATHER_MAX_INSTANCES ? slot_index : i,
                  scratch.configs[i], runtime, view);
        if (slot_index == WEATHER_MAX_INSTANCES) {
            view.meta = {};
            view.data = {};
        }
        found = true;
        return ESP_OK;
    }
    return ESP_OK;
}

esp_err_t weather_component_copy_views(WeatherComponentView *views, size_t capacity, size_t &count) {
    count = 0;
    if (!views && capacity != 0) return ESP_ERR_INVALID_ARG;
    if (!views) return component_config::copy_weather_configs(nullptr, nullptr, 0, count);
    WeatherConfigScratchLease lease{};
    if (!lease) return ESP_ERR_NO_MEM;
    WeatherConfigScratch &scratch = lease.scratch;
    size_t copied = 0;
    const esp_err_t result = copy_manager_configs(scratch, copied);
    if (result != ESP_OK) return result;
    if (copied > WEATHER_MAX_INSTANCES || copied > capacity) return ESP_ERR_INVALID_SIZE;
    for (size_t i = 0; i < copied; ++i) {
        size_t slot_index = WEATHER_MAX_INSTANCES;
        RuntimeSlot runtime{};
        portENTER_CRITICAL(&weather_mux);
        for (size_t slot = 0; slot < WEATHER_MAX_INSTANCES; ++slot) {
            if (runtime_slots[slot].configured && runtime_slots[slot].config_index == static_cast<int8_t>(i) &&
                runtime_slots[slot].revision == scratch.revisions[i] &&
                runtime_instance_keys[slot] == weather_instance_key(scratch.configs[i].id)) {
                slot_index = slot;
                runtime = runtime_slots[slot];
                break;
            }
        }
        portEXIT_CRITICAL(&weather_mux);
        copy_view(slot_index < WEATHER_MAX_INSTANCES ? slot_index : i,
                  scratch.configs[i], runtime, views[i]);
        if (slot_index == WEATHER_MAX_INSTANCES) {
            views[i].meta = {};
            views[i].data = {};
        }
    }
    count = copied;
    return ESP_OK;
}

esp_err_t weather_component_export_legacy_configs(WeatherConfig *configs, size_t capacity,
                                                   size_t &count) {
    count = 0;
    if (!initialized) return ESP_ERR_INVALID_STATE;
    if ((!configs && capacity != 0) || capacity > WEATHER_MAX_INSTANCES)
        return ESP_ERR_INVALID_ARG;
    bool insufficient_capacity = false;
    bool invalid_store = false;
    settings.read([&](const WeatherStore &store, uint32_t) {
        if (store.count > WEATHER_MAX_INSTANCES) {
            invalid_store = true;
            return;
        }
        count = store.count;
        if (!configs) return;
        if (store.count > capacity) {
            insufficient_capacity = true;
            return;
        }
        if (store.count) std::memcpy(configs, store.configs, sizeof(WeatherConfig) * store.count);
    });
    if (invalid_store || insufficient_capacity) {
        if (configs && capacity) std::memset(configs, 0, sizeof(WeatherConfig) * capacity);
        count = 0;
        return invalid_store ? ESP_ERR_INVALID_STATE : ESP_ERR_INVALID_SIZE;
    }
    return ESP_OK;
}

esp_err_t register_weather_config_endpoint() {
    return wifi_prov_mgr_endpoint_register("weather-config", weather_config_handler, nullptr);
}
