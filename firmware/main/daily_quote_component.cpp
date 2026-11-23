#include "daily_quote_component.hpp"

#include "bounded_text.hpp"
#include "daily_quote_catalog.hpp"
#include "component_config_manager.hpp"
#include "component_runtime.hpp"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/semphr.h"
#include "time_service.hpp"
#include "wifi_provisioning/manager.h"
#include "cJSON.h"

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <type_traits>

namespace {
constexpr char TAG[] = "daily-quote";
constexpr char NVS_KEY[] = "daily_quote_v1";
constexpr uint32_t STORE_MAGIC = 0x44514F31; // DQO1
constexpr uint8_t STORE_VERSION = 1;
constexpr size_t DAILY_QUOTE_STORAGE_RECORDS = 6; // v1 on-flash capacity; retained for backward reads
constexpr uint32_t UNSYNCED_RETRY_MS = 60000;
constexpr int64_t DAY_US = 86400LL * 1000000LL;

struct StoredDailyQuote {
    DailyQuoteConfig config{};
    uint8_t used = 0;
    uint8_t reserved[3]{};
};
struct DailyQuoteStore {
    uint32_t magic = STORE_MAGIC;
    uint8_t version = STORE_VERSION;
    uint8_t count = 0;
    uint16_t reserved = 0;
    StoredDailyQuote records[DAILY_QUOTE_STORAGE_RECORDS]{};
};
static_assert(std::is_trivially_copyable_v<DailyQuoteStore>);
static_assert(sizeof(DailyQuoteStore) < 4096, "Daily quote configuration blob exceeded its resource card");
static_assert(sizeof(DailyQuoteStore) == 2876,
              "daily_quote_v1 persisted store size changed; review schema and resource budget");
static_assert(sizeof(DailyQuoteConfig) <= 480, "Daily quote configuration record exceeded its resource card");

component::Settings<DailyQuoteStore> settings;
component::ReplaceTransaction<StoredDailyQuote, DAILY_QUOTE_MAX_INSTANCES, DailyQuoteStore> transaction;
component::DataBuffer<DailyQuoteSnapshot, DAILY_QUOTE_MAX_INSTANCES> latest_data;
StaticSemaphore_t lifecycle_mutex_storage{};
SemaphoreHandle_t lifecycle_mutex = xSemaphoreCreateMutexStatic(&lifecycle_mutex_storage);
bool initialized = false;
bool settings_loaded = false;
bool latest_data_ready = false;
uint32_t latest_data_config_revisions[DAILY_QUOTE_MAX_INSTANCES]{};
uint16_t *automatic_order = nullptr;
int automatic_order_year = 0;

struct DailyQuoteConfigScratch {
    DailyQuoteConfig *configs = nullptr;
    uint32_t *revisions = nullptr;
    StaticSemaphore_t mutex_storage{};
    SemaphoreHandle_t mutex = xSemaphoreCreateMutexStatic(&mutex_storage);
    bool init() const { return mutex != nullptr; }
    bool ensure() {
        if (!configs) configs = static_cast<DailyQuoteConfig *>(heap_caps_calloc(
            DAILY_QUOTE_MAX_INSTANCES, sizeof(DailyQuoteConfig), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
        if (!revisions) revisions = static_cast<uint32_t *>(heap_caps_calloc(
            DAILY_QUOTE_MAX_INSTANCES, sizeof(uint32_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
        if (ready()) return true;
        release();
        return false;
    }
    bool ready() const { return configs && revisions; }
    void release() {
        if (configs) { std::memset(configs, 0, sizeof(DailyQuoteConfig) * DAILY_QUOTE_MAX_INSTANCES); heap_caps_free(configs); configs = nullptr; }
        if (revisions) { std::memset(revisions, 0, sizeof(uint32_t) * DAILY_QUOTE_MAX_INSTANCES); heap_caps_free(revisions); revisions = nullptr; }
    }
    bool lock(TickType_t timeout = portMAX_DELAY) { return mutex && xSemaphoreTake(mutex, timeout) == pdTRUE; }
    void unlock() { if (mutex) xSemaphoreGive(mutex); }
};
DailyQuoteConfigScratch daily_quote_config_scratch{};
struct DailyQuoteConfigScratchLease {
    DailyQuoteConfigScratch &scratch = daily_quote_config_scratch;
    bool held = scratch.lock();
    ~DailyQuoteConfigScratchLease() { if (held) scratch.unlock(); }
    explicit operator bool() const { return held; }
};

esp_err_t copy_manager_configs(DailyQuoteConfigScratch &scratch, size_t &count) {
    esp_err_t result = ESP_OK;
    count = 0;
    if (!scratch.ready()) {
        result = component_config::copy_daily_quote_configs(nullptr, nullptr, 0, count);
        if (result != ESP_OK || count == 0) return result;
        if (count > DAILY_QUOTE_MAX_INSTANCES) return ESP_ERR_INVALID_SIZE;
        if (!scratch.ensure()) return ESP_ERR_NO_MEM;
    }
    result = component_config::copy_daily_quote_configs(scratch.configs, scratch.revisions,
        DAILY_QUOTE_MAX_INSTANCES, count);
    if (result == ESP_OK && count == 0) scratch.release();
    return result;
}

bool valid_id(const char *value) {
    if (!value || !*value || std::strlen(value) > DAILY_QUOTE_ID_MAX_BYTES) return false;
    for (const unsigned char *p = reinterpret_cast<const unsigned char *>(value); *p; ++p)
        if (!(std::isalnum(*p) || *p == '_' || *p == '-')) return false;
    return true;
}

bool valid_quote_text(const char *value) {
    if (!value) return false;
    const size_t length = std::strlen(value);
    if (length == 0 || length > DAILY_QUOTE_CUSTOM_TEXT_MAX_BYTES) return false;
    for (size_t index = 0; index < length; ++index) {
        const unsigned char byte = static_cast<unsigned char>(value[index]);
        if (byte < 0x20 || byte == 0x7f) return false;
    }
    return true;
}

bool valid_config(const DailyQuoteConfig &config) {
    if (!std::memchr(config.id, '\0', sizeof(config.id)) || !valid_id(config.id) ||
        config.mode > DailyQuoteMode::Custom || config.language > DailyQuoteLanguage::English ||
        config.custom_count > DAILY_QUOTE_CUSTOM_MAX || config.reserved != 0 ||
        (config.mode == DailyQuoteMode::Custom && config.custom_count == 0)) return false;
    for (size_t index = 0; index < DAILY_QUOTE_CUSTOM_MAX; ++index) {
        if (!std::memchr(config.custom[index], '\0', sizeof(config.custom[index]))) return false;
        if (index < config.custom_count) {
            if (!valid_quote_text(config.custom[index])) return false;
        } else if (config.custom[index][0] != '\0') return false;
    }
    return true;
}

esp_err_t validate_store_records(const DailyQuoteStore &store, size_t maximum_count) {
    if (store.magic != STORE_MAGIC || store.version != STORE_VERSION ||
        store.count > maximum_count || store.reserved != 0) return ESP_ERR_INVALID_STATE;
    for (size_t index = 0; index < store.count; ++index) {
        const auto &record = store.records[index];
        if (record.used != 1 || record.reserved[0] || record.reserved[1] || record.reserved[2] ||
            !valid_config(record.config)) return ESP_ERR_INVALID_STATE;
        for (size_t prior = 0; prior < index; ++prior)
            if (std::strcmp(record.config.id, store.records[prior].config.id) == 0)
                return ESP_ERR_INVALID_STATE;
    }
    return ESP_OK;
}

esp_err_t validate_store(const DailyQuoteStore &store) {
    return validate_store_records(store, DAILY_QUOTE_MAX_INSTANCES);
}

constexpr size_t persisted_store_size(const DailyQuoteStore &store) {
    return offsetof(DailyQuoteStore, records) + static_cast<size_t>(store.count) * sizeof(StoredDailyQuote);
}

esp_err_t migrate_persisted_store(DailyQuoteStore &store, size_t stored_size) {
    const uint8_t original_count = store.count;
    const esp_err_t valid = validate_store_records(store, DAILY_QUOTE_STORAGE_RECORDS);
    if (valid != ESP_OK) return valid;
    // Read old six-instance v1 records without erasing them. Keep the first
    // stable record active; the next explicit save writes the one-instance
    // compact form through the normal storage transaction.
    const size_t original_size = offsetof(DailyQuoteStore, records) +
        static_cast<size_t>(original_count) * sizeof(StoredDailyQuote);
    if (stored_size != sizeof(DailyQuoteStore) && stored_size != original_size)
        return ESP_ERR_INVALID_SIZE;
    if (original_count > DAILY_QUOTE_MAX_INSTANCES) {
        for (size_t index = DAILY_QUOTE_MAX_INSTANCES; index < DAILY_QUOTE_STORAGE_RECORDS; ++index)
            std::memset(&store.records[index], 0, sizeof(store.records[index]));
        store.count = DAILY_QUOTE_MAX_INSTANCES;
        ESP_LOGW(TAG, "Legacy quote store had %u instances; keeping the first and limiting device to %u",
                 static_cast<unsigned>(original_count), static_cast<unsigned>(DAILY_QUOTE_MAX_INSTANCES));
    }
    return ESP_OK;
}

esp_err_t load_settings() {
    return settings.load_bounded_migrating(
        NVS_KEY, offsetof(DailyQuoteStore, records), migrate_persisted_store);
}

void sort_records(StoredDailyQuote *records, size_t count) {
    for (size_t index = 1; index < count; ++index) {
        const StoredDailyQuote current = records[index];
        size_t position = index;
        while (position > 0 && std::strcmp(records[position - 1].config.id, current.config.id) > 0) {
            records[position] = records[position - 1];
            --position;
        }
        records[position] = current;
    }
}

esp_err_t load_settings_for_write() {
    if (settings_loaded) return ESP_OK;
    esp_err_t result = load_settings();
    if (result != ESP_OK) return result;
    settings_loaded = true;
    result = latest_data.init();
    if (result != ESP_OK) {
        (void)settings.unload();
        settings_loaded = false;
    } else latest_data_ready = true;
    return result;
}

const char *record_id(const StoredDailyQuote &record) { return record.config.id; }

esp_err_t persist_records(StoredDailyQuote *records, size_t count, DailyQuoteStore &store) {
    if (count > DAILY_QUOTE_MAX_INSTANCES) return ESP_ERR_NO_MEM;
    sort_records(records, count);
    std::memset(&store, 0, sizeof(store));
    store.magic = STORE_MAGIC;
    store.version = STORE_VERSION;
    store.count = static_cast<uint8_t>(count);
    for (size_t index = 0; index < count; ++index) {
        if (!valid_config(records[index].config)) {
            std::memset(&store, 0, sizeof(store));
            return ESP_ERR_INVALID_ARG;
        }
        records[index].used = 1;
        store.records[index] = records[index];
    }

    if (count == 0 && !settings_loaded) {
        std::memset(&store, 0, sizeof(store));
        return ESP_OK;
    }

    const bool loaded_here = !settings_loaded;
    esp_err_t result = load_settings_for_write();
    if (result != ESP_OK) {
        ESP_LOGE(TAG, "Config commit failed before replace: instances=%u error=%s",
                 static_cast<unsigned>(count), esp_err_to_name(result));
        std::memset(&store, 0, sizeof(store));
        return result;
    }

    bool changed = false;
    result = settings.replace_bounded(store, count ? persisted_store_size(store) : 0, changed, count == 0,
        [&](const DailyQuoteStore &, uint32_t revision) {
        for (size_t index = 0; index < DAILY_QUOTE_MAX_INSTANCES; ++index) {
            latest_data.reset(index, revision);
            latest_data_config_revisions[index] = revision;
        }
    });
    if (result != ESP_OK)
        ESP_LOGE(TAG, "Config replace failed: instances=%u error=%s",
                 static_cast<unsigned>(count), esp_err_to_name(result));
    else {
        ESP_LOGI(TAG, "Config replace completed: instances=%u changed=%d erase=%d",
                 static_cast<unsigned>(count), changed, count == 0);
        size_t stored_bytes = 0;
        bool found = false;
        const esp_err_t verify = component::settings_blob_size(NVS_KEY, stored_bytes, found);
        ESP_LOGI(TAG, "Config persistence readback: found=%d size=%u result=%s",
                 found, static_cast<unsigned>(stored_bytes), esp_err_to_name(verify));
    }
    std::memset(&store, 0, sizeof(store));
    if (result != ESP_OK && loaded_here) {
        latest_data.release();
        latest_data_ready = false;
        std::memset(latest_data_config_revisions, 0, sizeof(latest_data_config_revisions));
        (void)settings.unload();
        settings_loaded = false;
    }
    if (result == ESP_OK && changed) {
        component_runtime_notify(COMPONENT_EVENT_CONFIG_CHANGED);
        ESP_LOGI(TAG, "Settings saved: instances=%u capacity=%u",
                 static_cast<unsigned>(count), static_cast<unsigned>(DAILY_QUOTE_MAX_INSTANCES));
    }
    return result;
}

esp_err_t apply_records(StoredDailyQuote *records, size_t count, DailyQuoteStore &store) {
    if (xSemaphoreTake(lifecycle_mutex, pdMS_TO_TICKS(1000)) != pdTRUE) {
        ESP_LOGE(TAG, "Config lifecycle lock timed out: instances=%u", static_cast<unsigned>(count));
        return ESP_ERR_TIMEOUT;
    }
    const esp_err_t result = component::active_workset_replace(
        component::ActiveKind::DailyQuote, count, [&]() { return persist_records(records, count, store); });
    xSemaphoreGive(lifecycle_mutex);
    return result;
}

uint32_t hash_bytes(uint32_t seed, const char *text) {
    uint32_t hash = seed;
    for (const unsigned char *p = reinterpret_cast<const unsigned char *>(text); p && *p; ++p) {
        hash ^= *p;
        hash *= 16777619U;
    }
    return hash;
}

uint32_t next_random(uint32_t &state) {
    state ^= state << 13;
    state ^= state >> 17;
    state ^= state << 5;
    return state;
}

void rebuild_automatic_order(int year) {
    if (automatic_order_year == year && automatic_order) return;
    if (!automatic_order) {
        automatic_order = static_cast<uint16_t *>(heap_caps_malloc(
            DAILY_QUOTE_CATALOG_COUNT * sizeof(uint16_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
        if (!automatic_order) return;
    }
    for (size_t index = 0; index < DAILY_QUOTE_CATALOG_COUNT; ++index)
        automatic_order[index] = static_cast<uint16_t>(index);
    uint32_t state = static_cast<uint32_t>(year) ^ 0x9E3779B9U;
    if (state == 0) state = 1;
    for (size_t index = DAILY_QUOTE_CATALOG_COUNT - 1; index > 0; --index) {
        const size_t target = next_random(state) % (index + 1);
        std::swap(automatic_order[index], automatic_order[target]);
    }
    automatic_order_year = year;
}

unsigned common_day_ordinal(const tm &local, int year) {
    unsigned ordinal = static_cast<unsigned>(local.tm_yday);
    if (local.tm_mon == 1 && local.tm_mday == 29) return UINT32_MAX;
    const bool leap = year % 4 == 0 && (year % 100 != 0 || year % 400 == 0);
    if (leap && local.tm_mon > 1) --ordinal;
    return ordinal;
}

size_t custom_quote_index(const DailyQuoteConfig &config, int year, unsigned ordinal, bool leap_day) {
    uint8_t order[DAILY_QUOTE_CUSTOM_MAX]{};
    for (size_t index = 0; index < config.custom_count; ++index) order[index] = static_cast<uint8_t>(index);
    uint32_t seed = hash_bytes(static_cast<uint32_t>(year) ^ 0x85EBCA6BU, config.id);
    if (seed == 0) seed = 1;
    for (size_t index = config.custom_count; index > 1; --index) {
        const size_t target = next_random(seed) % index;
        std::swap(order[index - 1], order[target]);
    }
    if (leap_day) return order[next_random(seed) % config.custom_count];
    return order[ordinal % config.custom_count];
}

void fail_active_quotes(const uint32_t *revisions, size_t count, const char *error) {
    if (!revisions || count > DAILY_QUOTE_MAX_INSTANCES) return;
    for (size_t index = 0; index < count; ++index)
        latest_data.fail(index, revisions[index], error);
}

uint32_t daily_quote_runtime_job(void *, uint32_t) {
    if (!initialized) return 0;
    DailyQuoteConfigScratchLease lease{};
    if (!lease) return UNSYNCED_RETRY_MS;
    DailyQuoteConfigScratch &scratch = lease.scratch;
    size_t count = 0;
    const esp_err_t copied = copy_manager_configs(scratch, count);
    if (copied != ESP_OK || count > DAILY_QUOTE_MAX_INSTANCES) return UNSYNCED_RETRY_MS;
    const bool any_configured = count != 0;
    bool automatic_configured = false;
    for (size_t index = 0; index < count; ++index)
        automatic_configured = automatic_configured ||
            scratch.configs[index].mode == DailyQuoteMode::Automatic;
    if (!any_configured) {
        if (xSemaphoreTake(lifecycle_mutex, 0) != pdTRUE) return 100;
        latest_data.release();
        latest_data_ready = false;
        std::memset(latest_data_config_revisions, 0, sizeof(latest_data_config_revisions));
        if (automatic_order) {
            std::memset(automatic_order, 0, DAILY_QUOTE_CATALOG_COUNT * sizeof(uint16_t));
            heap_caps_free(automatic_order);
            automatic_order = nullptr;
            automatic_order_year = 0;
        }
        if (settings_loaded) {
            (void)settings.unload();
            settings_loaded = false;
        }
        xSemaphoreGive(lifecycle_mutex);
        return 0;
    }
    if (!latest_data_ready) {
        if (xSemaphoreTake(lifecycle_mutex, 0) != pdTRUE) return 100;
        if (!latest_data_ready) {
            const esp_err_t init_result = latest_data.init();
            if (init_result != ESP_OK) {
                xSemaphoreGive(lifecycle_mutex);
                return UNSYNCED_RETRY_MS;
            }
            latest_data_ready = true;
            for (size_t index = 0; index < count; ++index) {
                latest_data.reset(index, scratch.revisions[index]);
                latest_data_config_revisions[index] = scratch.revisions[index];
            }
        }
        xSemaphoreGive(lifecycle_mutex);
    }

    // The shared config manager advances this revision when quote settings,
    // including language, change. Reset the cache to that revision before the
    // new quote is published, or DataBuffer rejects it as an obsolete result.
    for (size_t index = 0; index < count; ++index) {
        if (latest_data_config_revisions[index] == scratch.revisions[index]) continue;
        latest_data.reset(index, scratch.revisions[index]);
        latest_data_config_revisions[index] = scratch.revisions[index];
    }

    time_t utc{};
    int32_t microseconds = 0;
    if (!time_service_get_utc(utc, microseconds)) {
        fail_active_quotes(scratch.revisions, count, "time-not-synced");
        return UNSYNCED_RETRY_MS;
    }
    tm local{};
    const esp_err_t conversion = time_service_to_local(utc, "Asia/Shanghai", local);
    if (conversion != ESP_OK) return conversion == ESP_ERR_TIMEOUT ? 1000 : UNSYNCED_RETRY_MS;
    const int year = local.tm_year + 1900;
    const bool leap_day = local.tm_mon == 1 && local.tm_mday == 29;
    const unsigned ordinal = common_day_ordinal(local, year);
    if (automatic_configured) {
        rebuild_automatic_order(year);
        if (!automatic_order) {
            fail_active_quotes(scratch.revisions, count, "quote-order-memory");
            return UNSYNCED_RETRY_MS;
        }
    }

    bool any = false;
    for (size_t index = 0; index < count; ++index) {
        any = true;
        const DailyQuoteConfig &config = scratch.configs[index];
        const uint32_t revision = scratch.revisions[index];
        DailyQuoteSnapshot snapshot{};
        snapshot.valid = true;
        snapshot.synchronized = time_service_is_synchronized();
        if (std::strftime(snapshot.date, sizeof(snapshot.date), "%Y-%m-%d", &local) == 0) {
            latest_data.fail(index, revision, "date-format");
            continue;
        }
        if (config.mode == DailyQuoteMode::Custom) {
            const size_t selected = custom_quote_index(config, year, ordinal, leap_day);
            (void)component::copy_bounded_text(config.custom[selected], snapshot.text);
            (void)component::copy_bounded_text(
                config.language == DailyQuoteLanguage::English ? "Custom" : "自定义", snapshot.author);
            snapshot.catalog_index = UINT16_MAX;
        } else {
            if (!automatic_order) {
                latest_data.fail(index, revision, "quote-order-memory");
                continue;
            }
            size_t selected = 0;
            if (leap_day) {
                uint32_t seed = static_cast<uint32_t>(year) ^ 0xC2B2AE35U;
                if (seed == 0) seed = 1;
                selected = next_random(seed) % DAILY_QUOTE_CATALOG_COUNT;
            } else {
                selected = automatic_order[ordinal % DAILY_QUOTE_CATALOG_COUNT];
            }
            const DailyQuoteCatalogEntry *entry = daily_quote_catalog_at(selected);
            if (!entry) {
                latest_data.fail(index, revision, "quote-catalog-invalid");
                continue;
            }
            const char *text = config.language == DailyQuoteLanguage::English ? entry->en : entry->zh;
            const char *author = config.language == DailyQuoteLanguage::English ? entry->author_en : entry->author_zh;
            if (!component::copy_bounded_text(text, snapshot.text) ||
                !component::copy_bounded_text(author, snapshot.author)) {
                latest_data.fail(index, revision, "quote-text-too-long");
                continue;
            }
            snapshot.catalog_index = static_cast<uint16_t>(selected);
        }
        latest_data.publish(index, revision, snapshot, component::Source::SystemTime,
                            esp_timer_get_time(), 26LL * DAY_US);
    }
    if (!any) return 0;
    const int64_t until_midnight_us = static_cast<int64_t>(24 - local.tm_hour) * 3600LL * 1000000LL -
        static_cast<int64_t>(local.tm_min) * 60LL * 1000000LL -
        static_cast<int64_t>(local.tm_sec) * 1000000LL - microseconds;
    return static_cast<uint32_t>(std::clamp<int64_t>((until_midnight_us + 999) / 1000, 1000, 86400000));
}

bool decode_base_config(const cJSON *json, DailyQuoteConfig &config) {
    const cJSON *id = cJSON_GetObjectItemCaseSensitive(json, "id");
    const cJSON *mode = cJSON_GetObjectItemCaseSensitive(json, "mode");
    const cJSON *language = cJSON_GetObjectItemCaseSensitive(json, "language");
    if (!cJSON_IsString(id) || !cJSON_IsString(mode) || !cJSON_IsString(language) ||
        !id->valuestring || !mode->valuestring || !language->valuestring ||
        std::strlen(id->valuestring) > DAILY_QUOTE_ID_MAX_BYTES) return false;
    std::memset(&config, 0, sizeof(config));
    std::strncpy(config.id, id->valuestring, sizeof(config.id) - 1);
    if (!valid_id(config.id)) return false;
    if (std::strcmp(mode->valuestring, "auto") == 0) config.mode = DailyQuoteMode::Automatic;
    else if (std::strcmp(mode->valuestring, "custom") == 0) config.mode = DailyQuoteMode::Custom;
    else return false;
    if (std::strcmp(language->valuestring, "zh") == 0) config.language = DailyQuoteLanguage::Chinese;
    else if (std::strcmp(language->valuestring, "en") == 0) config.language = DailyQuoteLanguage::English;
    else return false;
    return true;
}

esp_err_t daily_quote_config_handler(uint32_t, const uint8_t *input, ssize_t input_len,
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
    char operation[24]{};
    if (cJSON_IsString(op) && op->valuestring)
        std::strncpy(operation, op->valuestring, sizeof(operation) - 1);
    esp_err_t result = ESP_ERR_INVALID_ARG;
    if (std::strcmp(operation, "replace-begin") == 0) {
        result = daily_quote_component_replace_begin();
    } else if (std::strcmp(operation, "replace-put") == 0) {
        DailyQuoteConfig config{};
        result = decode_base_config(request, config) ? daily_quote_component_replace_put(config) : ESP_ERR_INVALID_ARG;
        std::memset(&config, 0, sizeof(config));
    } else if (std::strcmp(operation, "replace-custom") == 0) {
        const cJSON *id = cJSON_GetObjectItemCaseSensitive(request, "id");
        const cJSON *index = cJSON_GetObjectItemCaseSensitive(request, "index");
        const cJSON *text = cJSON_GetObjectItemCaseSensitive(request, "text");
        if (cJSON_IsString(id) && id->valuestring && cJSON_IsNumber(index) &&
            cJSON_IsString(text) && text->valuestring && index->valuedouble >= 0 &&
            index->valuedouble < DAILY_QUOTE_CUSTOM_MAX &&
            static_cast<double>(static_cast<size_t>(index->valuedouble)) == index->valuedouble) {
            result = daily_quote_component_replace_custom(
                id->valuestring, static_cast<size_t>(index->valuedouble), text->valuestring);
        }
    } else if (std::strcmp(operation, "replace-commit") == 0) {
        result = daily_quote_component_replace_commit();
    } else if (std::strcmp(operation, "replace-abort") == 0) {
        daily_quote_component_replace_abort();
        result = ESP_OK;
    }
    cJSON_Delete(request);

    const char *error = result == ESP_OK ? nullptr :
        result == ESP_ERR_INVALID_SIZE ? "active-limit" :
        result == ESP_ERR_NO_MEM ? "capacity" :
        result == ESP_ERR_TIMEOUT ? "busy" :
        result == ESP_ERR_INVALID_STATE ? "transaction-state" :
        result == ESP_ERR_NOT_FOUND ? "config-missing" :
        result == ESP_ERR_INVALID_ARG ? "invalid-config" : "storage";
    cJSON *response = cJSON_CreateObject();
    if (!response) {
        ESP_LOGE(TAG, "Config response allocation failed: op=%s result=%s",
                 operation, esp_err_to_name(result));
        return ESP_ERR_NO_MEM;
    }
    bool ok = cJSON_AddBoolToObject(response, "ok", result == ESP_OK) != nullptr;
    if (ok && error) ok = cJSON_AddStringToObject(response, "error", error) != nullptr;
    if (ok) ok = cJSON_AddStringToObject(response, "op", operation) != nullptr;
    char *json = ok ? cJSON_PrintUnformatted(response) : nullptr;
    cJSON_Delete(response);
    if (!json) {
        ESP_LOGE(TAG, "Config response serialization failed: op=%s result=%s",
                 operation, esp_err_to_name(result));
        return ESP_ERR_NO_MEM;
    }
    if (result != ESP_OK)
        ESP_LOGW(TAG, "Config operation failed: op=%s result=%s", operation, esp_err_to_name(result));
    *output = reinterpret_cast<uint8_t *>(json);
    *output_len = static_cast<ssize_t>(std::strlen(json));
    return ESP_OK;
}
} // namespace

esp_err_t daily_quote_component_init() {
    if (initialized) return ESP_ERR_INVALID_STATE;
    if (!daily_quote_config_scratch.init()) return ESP_ERR_NO_MEM;
    size_t stored_bytes = 0;
    bool found = false;
    esp_err_t result = component::settings_blob_size(NVS_KEY, stored_bytes, found);
    if (result != ESP_OK) return result;
    size_t active_count = 0;
    if (found && stored_bytes >= offsetof(DailyQuoteStore, records) &&
        stored_bytes <= sizeof(DailyQuoteStore)) {
        result = load_settings();
        if (result != ESP_OK) return result;
        settings_loaded = true;
        settings.read([&](const DailyQuoteStore &store, uint32_t) { active_count = store.count; });
        if (active_count == 0) {
            (void)settings.unload();
            settings_loaded = false;
        } else {
            result = latest_data.init();
            if (result == ESP_OK) {
                latest_data_ready = true;
                settings.read([&](const DailyQuoteStore &store, uint32_t revision) {
                    for (size_t index = 0; index < store.count; ++index) {
                        if (store.records[index].used) {
                            latest_data.reset(index, revision);
                            latest_data_config_revisions[index] = revision;
                        }
                    }
                    ESP_LOGI(TAG, "Initialized quote snapshot revisions: instances=%u revision=%u",
                             static_cast<unsigned>(store.count), static_cast<unsigned>(revision));
                });
            }
            if (result != ESP_OK) {
                (void)settings.unload();
                settings_loaded = false;
                return result;
            }
        }
    } else if (found) {
        component::settings_report_invalid(NVS_KEY, ESP_ERR_INVALID_SIZE);
        ESP_LOGW(TAG, "Stored schema size is invalid; preserving it for recovery");
    }

    result = component_runtime_register(daily_quote_runtime_job, nullptr, 0,
        COMPONENT_EVENT_CONFIG_CHANGED | COMPONENT_EVENT_TIME_SYNCED);
    if (result != ESP_OK) {
        latest_data.release();
        latest_data_ready = false;
        std::memset(latest_data_config_revisions, 0, sizeof(latest_data_config_revisions));
        if (settings_loaded) (void)settings.unload();
        settings_loaded = false;
        return result;
    }
    result = component::active_workset_register(component::ActiveKind::DailyQuote, active_count);
    if (result != ESP_OK) {
        (void)component_runtime_unregister(daily_quote_runtime_job, nullptr);
        latest_data.release();
        latest_data_ready = false;
        std::memset(latest_data_config_revisions, 0, sizeof(latest_data_config_revisions));
        if (settings_loaded) (void)settings.unload();
        settings_loaded = false;
        return result;
    }
    initialized = true;
    if (active_count) component_runtime_notify(COMPONENT_EVENT_CONFIG_CHANGED);
    ESP_LOGI(TAG, "Loaded quote configuration metadata: instances=%u capacity=%u; catalog=%u Flash entries",
             static_cast<unsigned>(active_count), static_cast<unsigned>(DAILY_QUOTE_MAX_INSTANCES),
             static_cast<unsigned>(DAILY_QUOTE_CATALOG_COUNT));
    return ESP_OK;
}

bool daily_quote_component_ready() { return initialized; }

esp_err_t daily_quote_component_replace_begin() { return initialized ? transaction.begin() : ESP_ERR_INVALID_STATE; }

esp_err_t daily_quote_component_replace_put(const DailyQuoteConfig &config) {
    if (!initialized || !valid_id(config.id) || config.mode > DailyQuoteMode::Custom ||
        config.language > DailyQuoteLanguage::English || config.custom_count != 0) return ESP_ERR_INVALID_ARG;
    StoredDailyQuote record{};
    record.config = config;
    record.used = 1;
    return transaction.put(record, record_id);
}

esp_err_t daily_quote_component_replace_custom(const char *id, size_t index, const char *text) {
    if (!initialized || !valid_id(id) || index >= DAILY_QUOTE_CUSTOM_MAX || !valid_quote_text(text))
        return ESP_ERR_INVALID_ARG;
    return transaction.update(id, record_id, [&](StoredDailyQuote &record) {
        if (record.config.custom_count != index || index >= DAILY_QUOTE_CUSTOM_MAX) return false;
        if (!component::copy_bounded_text(text, record.config.custom[index])) return false;
        ++record.config.custom_count;
        return true;
    });
}

esp_err_t daily_quote_component_replace_commit() {
    if (!initialized) return ESP_ERR_INVALID_STATE;
    return transaction.commit([](StoredDailyQuote *records, size_t count, DailyQuoteStore &store) {
        return apply_records(records, count, store);
    });
}

void daily_quote_component_replace_abort() { transaction.abort(); }

esp_err_t daily_quote_component_copy_views(DailyQuoteComponentView *views, size_t capacity, size_t &count) {
    if (!initialized) return ESP_ERR_INVALID_STATE;
    count = 0;
    if (!views && capacity != 0) return ESP_ERR_INVALID_ARG;
    if (!views) return component_config::copy_daily_quote_configs(nullptr, nullptr, 0, count);
    DailyQuoteConfigScratchLease lease{};
    if (!lease) return ESP_ERR_NO_MEM;
    DailyQuoteConfigScratch &scratch = lease.scratch;
    size_t copied = 0;
    const esp_err_t result = copy_manager_configs(scratch, copied);
    if (result != ESP_OK) return result;
    if (copied > capacity) return ESP_ERR_INVALID_SIZE;
    if (capacity) std::memset(views, 0, sizeof(DailyQuoteComponentView) * capacity);
    for (size_t index = 0; index < copied; ++index) {
        auto &view = views[index];
        (void)component::copy_bounded_text(scratch.configs[index].id, view.id);
        view.mode = scratch.configs[index].mode;
        view.language = scratch.configs[index].language;
        (void)latest_data.copy(index, scratch.revisions[index], view.data, view.meta);
    }
    count = copied;
    return ESP_OK;
}

esp_err_t daily_quote_component_export_legacy_configs(DailyQuoteConfig *configs, size_t capacity,
                                                      size_t &count) {
    count = 0;
    if (!initialized) return ESP_ERR_INVALID_STATE;
    if ((!configs && capacity != 0) || capacity > DAILY_QUOTE_MAX_INSTANCES)
        return ESP_ERR_INVALID_ARG;
    bool insufficient_capacity = false;
    bool invalid_store = false;
    settings.read([&](const DailyQuoteStore &store, uint32_t) {
        if (store.count > DAILY_QUOTE_STORAGE_RECORDS || store.count > DAILY_QUOTE_MAX_INSTANCES) {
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
            if (!store.records[index].used) {
                invalid_store = true;
                break;
            }
            configs[index] = store.records[index].config;
        }
    });
    if (invalid_store || insufficient_capacity) {
        if (configs && capacity) std::memset(configs, 0, sizeof(DailyQuoteConfig) * capacity);
        count = 0;
        return invalid_store ? ESP_ERR_INVALID_STATE : ESP_ERR_INVALID_SIZE;
    }
    return ESP_OK;
}

esp_err_t register_daily_quote_config_endpoint() {
    return wifi_prov_mgr_endpoint_register("daily-quote-config", daily_quote_config_handler, nullptr);
}
