#include "bambu_component.hpp"
#include "bambu_service.hpp"
#include "component_config_manager.hpp"
#include "component_storage.hpp"

#include <cctype>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include "cJSON.h"
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/portmacro.h"
#include "freertos/semphr.h"
#include "wifi_provisioning/manager.h"

namespace {
constexpr char TAG[] = "bambu-config";
#if CONFIG_MSP_ENABLE_FAULT_INJECTION_SELFTEST
constexpr char NVS_KEY[] = "__fi_bambu_v3";
constexpr char OLD_NVS_KEY[] = "__fi_bambu_v2";
constexpr char LEGACY_NVS_KEY[] = "__fi_bambu_v1";
#else
constexpr char NVS_KEY[] = "bambu_v3";
constexpr char OLD_NVS_KEY[] = "bambu_v2";
constexpr char LEGACY_NVS_KEY[] = "bambu_v1";
#endif
constexpr uint32_t STORE_MAGIC = 0x42414D33; // BAM3
constexpr uint8_t STORE_VERSION = 3;
constexpr uint32_t OLD_STORE_MAGIC = 0x42414D32; // BAM2
constexpr uint32_t LEGACY_STORE_MAGIC = 0x42414D31; // BAM1

struct BambuRecord {
    char id[BAMBU_ID_MAX_BYTES + 1];
    char name[BAMBU_NAME_MAX_BYTES + 1];
    char printer_ip[16];
    char access_code[9];
    uint8_t language;
    uint8_t reserved[3];
};
struct BambuStore {
    uint32_t magic;
    uint8_t version;
    uint8_t count;
    uint8_t reserved[2];
    BambuRecord records[BAMBU_MAX_PRINTERS];
};
struct BambuStoreV2 {
    uint32_t magic;
    uint8_t version;
    uint8_t count;
    uint8_t reserved[2];
    BambuRecord records[2];
};
struct LegacyBambuStore {
    uint32_t magic;
    uint8_t version;
    uint8_t configured;
    uint8_t language;
    uint8_t reserved;
    char printer_ip[16];
    char access_code[9];
};
constexpr size_t persisted_store_size(const BambuStore &store) {
    return offsetof(BambuStore, records) + static_cast<size_t>(store.count) * sizeof(BambuRecord);
}
template<class T> struct WipeOnExit {
    T &value;
    ~WipeOnExit() {
        volatile uint8_t *bytes = reinterpret_cast<volatile uint8_t *>(&value);
        for (size_t index = 0; index < sizeof(value); ++index) bytes[index] = 0;
    }
};
static_assert(sizeof(BambuStore) <= 1200, "Bambu multi-printer NVS record must remain bounded");
static_assert(sizeof(BambuStore) == 1008,
              "bambu_v3 persisted store size changed; review schema and resource budget");
static_assert(sizeof(LegacyBambuStore) == 36, "Legacy Bambu NVS record must remain readable");

component::Settings<BambuStore> settings;
component::Settings<BambuStoreV2> old_settings;
component::Settings<LegacyBambuStore> legacy_settings;
component::ReplaceTransaction<BambuRecord, BAMBU_MAX_PRINTERS, BambuStore> transaction;
uint8_t expected_count = 0;
bool initialized = false;
uint32_t *bambu_config_revisions = nullptr;
StaticSemaphore_t bambu_config_scratch_mutex_storage{};
SemaphoreHandle_t bambu_config_scratch_mutex =
    xSemaphoreCreateMutexStatic(&bambu_config_scratch_mutex_storage);

struct BambuRevisionScratchLease {
    bool held = bambu_config_scratch_mutex &&
        xSemaphoreTake(bambu_config_scratch_mutex, portMAX_DELAY) == pdTRUE;
    ~BambuRevisionScratchLease() {
        if (held) {
            if (bambu_config_revisions)
                std::memset(bambu_config_revisions, 0, sizeof(uint32_t) * BAMBU_MAX_PRINTERS);
            xSemaphoreGive(bambu_config_scratch_mutex);
        }
    }
    explicit operator bool() const { return held && bambu_config_revisions; }
};

bool valid_ipv4(const char *text) {
    if (!text || !*text) return false;
    const char *cursor = text;
    for (unsigned octet = 0; octet < 4; ++octet) {
        if (!*cursor) return false;
        unsigned value = 0;
        unsigned digits = 0;
        while (*cursor >= '0' && *cursor <= '9') {
            value = value * 10 + static_cast<unsigned>(*cursor - '0');
            if (++digits > 3 || value > 255) return false;
            ++cursor;
        }
        if (digits == 0) return false;
        if (octet < 3) {
            if (*cursor++ != '.') return false;
        } else if (*cursor != '\0') {
            return false;
        }
    }
    return true;
}

bool valid_access_code(const char *text) {
    if (!text || std::strlen(text) != 8) return false;
    for (size_t i = 0; i < 8; ++i) {
        const unsigned char c = static_cast<unsigned char>(text[i]);
        if (!std::isalnum(c)) return false;
    }
    return true;
}

bool valid_identifier(const char *text) {
    if (!text || !*text || std::strlen(text) > BAMBU_ID_MAX_BYTES) return false;
    for (const unsigned char *p = reinterpret_cast<const unsigned char *>(text); *p; ++p)
        if (!(std::isalnum(*p) || *p == '_' || *p == '-')) return false;
    return true;
}

bool valid_display_name(const char *text) {
    return text && *text && std::strlen(text) <= BAMBU_NAME_MAX_BYTES;
}

esp_err_t persist_store(const BambuStore &next) {
    bool changed = false;
    const esp_err_t result = settings.replace_bounded(
        next, persisted_store_size(next), changed, false, [](const BambuStore &, uint32_t) {});
    if (result == ESP_OK && changed) bambu_service_notify_config_changed();
    return result;
}

esp_err_t validate_store(const BambuStore &value) {
    if (value.magic != STORE_MAGIC || value.version != STORE_VERSION || value.count > BAMBU_MAX_PRINTERS)
        return ESP_ERR_INVALID_STATE;
    for (size_t i = 0; i < value.count; ++i) {
        const auto &record = value.records[i];
        if (!valid_identifier(record.id) || !valid_display_name(record.name) ||
            !valid_ipv4(record.printer_ip) || !valid_access_code(record.access_code) || record.language > 1)
            return ESP_ERR_INVALID_STATE;
        for (size_t j = 0; j < i; ++j)
            if (std::strcmp(record.id, value.records[j].id) == 0 ||
                std::strcmp(record.printer_ip, value.records[j].printer_ip) == 0) return ESP_ERR_INVALID_STATE;
    }
    return ESP_OK;
}

esp_err_t validate_persisted_store(const BambuStore &value, size_t stored_size) {
    const esp_err_t valid = validate_store(value);
    if (valid != ESP_OK) return valid;
    if (stored_size != sizeof(BambuStore) && stored_size != persisted_store_size(value))
        return ESP_ERR_INVALID_SIZE;
    return ESP_OK;
}

esp_err_t validate_store_v2(const BambuStoreV2 &value) {
    if (value.magic != OLD_STORE_MAGIC || value.version != 2 || value.count > 2)
        return ESP_ERR_INVALID_STATE;
    for (size_t i = 0; i < value.count; ++i) {
        const auto &record = value.records[i];
        if (!valid_identifier(record.id) || !valid_display_name(record.name) ||
            !valid_ipv4(record.printer_ip) || !valid_access_code(record.access_code) || record.language > 1)
            return ESP_ERR_INVALID_STATE;
        for (size_t j = 0; j < i; ++j)
            if (std::strcmp(record.id, value.records[j].id) == 0 ||
                std::strcmp(record.printer_ip, value.records[j].printer_ip) == 0) return ESP_ERR_INVALID_STATE;
    }
    return ESP_OK;
}

esp_err_t validate_legacy(const LegacyBambuStore &value) {
    if (value.magic != LEGACY_STORE_MAGIC || value.version != 1 || value.configured > 1 || value.language > 1 ||
        !std::memchr(value.printer_ip, '\0', sizeof(value.printer_ip)) ||
        !std::memchr(value.access_code, '\0', sizeof(value.access_code))) return ESP_ERR_INVALID_STATE;
    if (value.configured && (!valid_ipv4(value.printer_ip) || !valid_access_code(value.access_code)))
        return ESP_ERR_INVALID_STATE;
    return ESP_OK;
}

esp_err_t apply_records(BambuRecord *records, size_t count, BambuStore &next) {
    if (count > BAMBU_MAX_PRINTERS) return ESP_ERR_NO_MEM;
    std::memset(&next, 0, sizeof(next));
    next.magic = STORE_MAGIC;
    next.version = STORE_VERSION;
    next.count = static_cast<uint8_t>(count);
    if (count) std::memcpy(next.records, records, count * sizeof(BambuRecord));
    esp_err_t result = ESP_ERR_INVALID_ARG;
    if (validate_store(next) == ESP_OK) {
        bool changed = false;
        result = component::active_workset_replace(component::ActiveKind::Bambu, count,
            [&]() { return settings.replace_bounded(
                next, persisted_store_size(next), changed, false, [](const BambuStore &, uint32_t) {}); });
        if (result == ESP_OK && changed) bambu_service_notify_config_changed();
    }
    std::memset(&next, 0, sizeof(next));
    return result;
}

bool parse_record(const cJSON *item, BambuRecord &record) {
    const cJSON *id = cJSON_GetObjectItemCaseSensitive(item, "id");
    const cJSON *name = cJSON_GetObjectItemCaseSensitive(item, "name");
    const cJSON *ip = cJSON_GetObjectItemCaseSensitive(item, "printerIp");
    const cJSON *code = cJSON_GetObjectItemCaseSensitive(item, "accessCode");
    const cJSON *language = cJSON_GetObjectItemCaseSensitive(item, "language");
    if (!cJSON_IsObject(item) || !cJSON_IsString(id) || !id->valuestring ||
        !cJSON_IsString(name) || !name->valuestring || !cJSON_IsString(ip) || !ip->valuestring ||
        !cJSON_IsString(code) || !code->valuestring || !cJSON_IsString(language) || !language->valuestring ||
        !valid_identifier(id->valuestring) || !valid_display_name(name->valuestring) ||
        !valid_ipv4(ip->valuestring) || !valid_access_code(code->valuestring) ||
        (std::strcmp(language->valuestring, "zh") != 0 && std::strcmp(language->valuestring, "en") != 0)) return false;
    std::strncpy(record.id, id->valuestring, sizeof(record.id) - 1);
    std::strncpy(record.name, name->valuestring, sizeof(record.name) - 1);
    std::strncpy(record.printer_ip, ip->valuestring, sizeof(record.printer_ip) - 1);
    std::strncpy(record.access_code, code->valuestring, sizeof(record.access_code) - 1);
    record.language = std::strcmp(language->valuestring, "en") == 0 ? 1 : 0;
    return true;
}

esp_err_t bambu_config_handler(uint32_t, const uint8_t *input, ssize_t input_len,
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
    esp_err_t result = ESP_ERR_INVALID_ARG;
    const char *operation = cJSON_IsString(op) && op->valuestring ? op->valuestring : "";
    if (std::strcmp(operation, "replace-begin") == 0) {
        const cJSON *count = cJSON_GetObjectItemCaseSensitive(request, "count");
        if (cJSON_IsNumber(count) && count->valuedouble >= 0 && count->valuedouble <= BAMBU_MAX_PRINTERS &&
            count->valuedouble == static_cast<double>(static_cast<size_t>(count->valuedouble))) {
            result = transaction.begin();
            if (result == ESP_OK) expected_count = static_cast<uint8_t>(count->valuedouble);
        }
    } else if (std::strcmp(operation, "replace-put") == 0) {
        BambuRecord record{};
        if (parse_record(request, record))
            result = transaction.put(record, [](const BambuRecord &value) { return value.id; });
        std::memset(&record, 0, sizeof(record));
    } else if (std::strcmp(operation, "replace-commit") == 0) {
        if (transaction.size() != expected_count) {
            result = ESP_ERR_INVALID_ARG;
            transaction.abort();
        } else {
            result = transaction.commit(apply_records);
        }
        expected_count = 0;
    } else if (std::strcmp(operation, "replace-abort") == 0) {
        transaction.abort();
        expected_count = 0;
        result = ESP_OK;
    } else if (std::strcmp(operation, "replace") == 0) {
        const cJSON *printers = cJSON_GetObjectItemCaseSensitive(request, "printers");
        if (cJSON_IsArray(printers) && cJSON_GetArraySize(printers) <= static_cast<int>(BAMBU_MAX_PRINTERS)) {
            result = transaction.begin();
            for (const cJSON *item = printers->child; result == ESP_OK && item; item = item->next) {
                const cJSON *id = cJSON_GetObjectItemCaseSensitive(item, "id");
                const cJSON *name = cJSON_GetObjectItemCaseSensitive(item, "name");
                const cJSON *ip = cJSON_GetObjectItemCaseSensitive(item, "printerIp");
                const cJSON *code = cJSON_GetObjectItemCaseSensitive(item, "accessCode");
                const cJSON *language = cJSON_GetObjectItemCaseSensitive(item, "language");
                BambuRecord record{};
                if (!cJSON_IsObject(item) || !cJSON_IsString(id) || !id->valuestring ||
                    !cJSON_IsString(name) || !name->valuestring || !cJSON_IsString(ip) || !ip->valuestring ||
                    !cJSON_IsString(code) || !code->valuestring || !cJSON_IsString(language) || !language->valuestring ||
                    !valid_identifier(id->valuestring) || !valid_display_name(name->valuestring) ||
                    !valid_ipv4(ip->valuestring) || !valid_access_code(code->valuestring) ||
                    (std::strcmp(language->valuestring, "zh") != 0 && std::strcmp(language->valuestring, "en") != 0)) {
                    result = ESP_ERR_INVALID_ARG;
                    break;
                }
                std::strncpy(record.id, id->valuestring, sizeof(record.id) - 1);
                std::strncpy(record.name, name->valuestring, sizeof(record.name) - 1);
                std::strncpy(record.printer_ip, ip->valuestring, sizeof(record.printer_ip) - 1);
                std::strncpy(record.access_code, code->valuestring, sizeof(record.access_code) - 1);
                record.language = std::strcmp(language->valuestring, "en") == 0 ? 1 : 0;
                result = transaction.put(record, [](const BambuRecord &value) { return value.id; });
                std::memset(&record, 0, sizeof(record));
            }
            if (result == ESP_OK) result = transaction.commit(apply_records);
            else transaction.abort();
        }
    }
    cJSON_Delete(request);
    const char *error = result == ESP_OK ? nullptr : result == ESP_ERR_INVALID_SIZE ? "active-limit" :
        result == ESP_ERR_NO_MEM ? "capacity" : result == ESP_ERR_INVALID_ARG ? "invalid-config" : "storage";
    cJSON *response = cJSON_CreateObject();
    if (!response) return ESP_ERR_NO_MEM;
    bool ok = cJSON_AddBoolToObject(response, "ok", result == ESP_OK) != nullptr;
    if (ok && error) ok = cJSON_AddStringToObject(response, "error", error) != nullptr;
    char *json = ok ? cJSON_PrintUnformatted(response) : nullptr;
    cJSON_Delete(response);
    if (!json) return ESP_ERR_NO_MEM;
    *output = reinterpret_cast<uint8_t *>(json);
    *output_len = static_cast<ssize_t>(std::strlen(json));
    ESP_LOGI(TAG, "Bambu config %s", error ? "rejected" : "saved");
    return ESP_OK;
}
} // namespace

esp_err_t bambu_component_init() {
    if (initialized) return ESP_ERR_INVALID_STATE;
    if (!bambu_config_revisions) bambu_config_revisions = static_cast<uint32_t *>(heap_caps_calloc(
        BAMBU_MAX_PRINTERS, sizeof(uint32_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (!bambu_config_revisions || !bambu_config_scratch_mutex) return ESP_ERR_NO_MEM;
    BambuStore loaded{};
    WipeOnExit<BambuStore> loaded_wiper{loaded};
    esp_err_t result = settings.load_bounded(NVS_KEY, offsetof(BambuStore, records), validate_persisted_store);
    if (result != ESP_OK) return result;
    settings.read([&](const BambuStore &value, uint32_t) { loaded = value; });
    BambuStoreV2 old_store{};
    WipeOnExit<BambuStoreV2> old_store_wiper{old_store};
    result = old_settings.load(OLD_NVS_KEY, validate_store_v2);
    if (result != ESP_OK) return result;
    old_settings.read([&](const BambuStoreV2 &value, uint32_t) { old_store = value; });
    if (loaded.count == 0 && old_store.count > 0) {
        std::memcpy(loaded.records, old_store.records, old_store.count * sizeof(BambuRecord));
        loaded.count = old_store.count;
        loaded.magic = STORE_MAGIC;
        loaded.version = STORE_VERSION;
        result = persist_store(loaded);
        if (result != ESP_OK) {
            std::memset(&old_store, 0, sizeof(old_store));
            return result;
        }
        ESP_LOGI(TAG, "Migrated %u printer configurations from BAM2 to BAM3 store",
                 static_cast<unsigned>(loaded.count));
    }
    if (old_store.count > 0) {
        BambuStoreV2 retired{};
        retired.magic = OLD_STORE_MAGIC;
        retired.version = 2;
        bool changed = false;
        result = old_settings.replace(retired, changed);
        std::memset(&retired, 0, sizeof(retired));
        if (result != ESP_OK) {
            std::memset(&old_store, 0, sizeof(old_store));
            return result;
        }
    }
    LegacyBambuStore legacy{};
    WipeOnExit<LegacyBambuStore> legacy_wiper{legacy};
    result = legacy_settings.load(LEGACY_NVS_KEY, validate_legacy);
    if (result != ESP_OK) return result;
    legacy_settings.read([&](const LegacyBambuStore &value, uint32_t) { legacy = value; });
    if (loaded.count == 0 && legacy.configured) {
        BambuRecord &record = loaded.records[0];
        std::strcpy(record.id, "legacy-printer");
        std::strcpy(record.name, "Bambu Printer");
        std::strncpy(record.printer_ip, legacy.printer_ip, sizeof(record.printer_ip) - 1);
        std::strncpy(record.access_code, legacy.access_code, sizeof(record.access_code) - 1);
        record.language = legacy.language;
        loaded.count = 1;
        loaded.magic = STORE_MAGIC;
        loaded.version = STORE_VERSION;
        result = persist_store(loaded);
        if (result != ESP_OK) {
            std::memset(&legacy, 0, sizeof(legacy));
            return result;
        }
        ESP_LOGI(TAG, "Migrated legacy single-printer configuration to multi-printer store");
    }
    if (legacy.configured) {
        LegacyBambuStore cleared{};
        bool changed = false;
        result = legacy_settings.replace(cleared, changed, true);
        std::memset(&cleared, 0, sizeof(cleared));
        if (result != ESP_OK) {
            std::memset(&legacy, 0, sizeof(legacy));
            return result;
        }
    }
    result = component::active_workset_register(component::ActiveKind::Bambu, loaded.count);
    if (result != ESP_OK) return result;
    initialized = true;
    ESP_LOGI(TAG, "Bambu LAN configs loaded: %u/%u", static_cast<unsigned>(loaded.count),
             static_cast<unsigned>(BAMBU_MAX_PRINTERS));
    std::memset(&legacy, 0, sizeof(legacy));
    std::memset(&old_store, 0, sizeof(old_store));
    return ESP_OK;
}

esp_err_t bambu_component_copy_configs(BambuPrinterConfig *configs, size_t capacity, size_t &count) {
    if (!initialized) return ESP_ERR_INVALID_STATE;
    if ((!configs && capacity != 0) || capacity > BAMBU_MAX_PRINTERS) return ESP_ERR_INVALID_ARG;
    count = 0;
    if (!configs) return component_config::copy_bambu_configs(nullptr, nullptr, 0, count);
    if (capacity) std::memset(configs, 0, sizeof(BambuPrinterConfig) * capacity);
    if (capacity == 0) return component_config::copy_bambu_configs(nullptr, nullptr, 0, count);
    BambuRevisionScratchLease lease{};
    if (!lease) return ESP_ERR_NO_MEM;
    const esp_err_t result = component_config::copy_bambu_configs(
        configs, bambu_config_revisions, capacity, count);
    if (result != ESP_OK) {
        if (capacity) std::memset(configs, 0, sizeof(BambuPrinterConfig) * capacity);
        count = 0;
    }
    return result;
}

esp_err_t bambu_component_export_legacy_configs(BambuPrinterConfig *configs, size_t capacity,
                                                size_t &count) {
    if (!initialized) return ESP_ERR_INVALID_STATE;
    if ((!configs && capacity != 0) || capacity > BAMBU_MAX_PRINTERS) return ESP_ERR_INVALID_ARG;
    count = 0;
    if (configs && capacity) std::memset(configs, 0, sizeof(BambuPrinterConfig) * capacity);
    bool insufficient_capacity = false;
    settings.read([&](const BambuStore &value, uint32_t) {
        count = value.count;
        if (!configs) return;
        if (value.count > capacity) {
            insufficient_capacity = true;
            return;
        }
        for (size_t i = 0; i < count; ++i) {
            std::strncpy(configs[i].id, value.records[i].id, sizeof(configs[i].id) - 1);
            std::strncpy(configs[i].name, value.records[i].name, sizeof(configs[i].name) - 1);
            std::strncpy(configs[i].printer_ip, value.records[i].printer_ip, sizeof(configs[i].printer_ip) - 1);
            std::strncpy(configs[i].access_code, value.records[i].access_code, sizeof(configs[i].access_code) - 1);
            configs[i].language = value.records[i].language;
        }
    });
    if (insufficient_capacity) {
        count = 0;
        if (configs && capacity) std::memset(configs, 0, sizeof(BambuPrinterConfig) * capacity);
        return ESP_ERR_INVALID_SIZE;
    }
    return ESP_OK;
}

#if CONFIG_MSP_ENABLE_FAULT_INJECTION_SELFTEST
namespace {
void reset_migration_test_settings() {
    initialized = false;
    settings.fault_test_reset();
    old_settings.fault_test_reset();
    legacy_settings.fault_test_reset();
}

esp_err_t clear_migration_test_keys() {
    esp_err_t result = component::settings_write_blob(NVS_KEY, nullptr, sizeof(BambuStore));
    if (result == ESP_OK) result = component::settings_write_blob(OLD_NVS_KEY, nullptr, sizeof(BambuStoreV2));
    if (result == ESP_OK) result = component::settings_write_blob(LEGACY_NVS_KEY, nullptr, sizeof(LegacyBambuStore));
    return result;
}

struct MigrationTestCleanup {
    ~MigrationTestCleanup() {
        (void)clear_migration_test_keys();
        reset_migration_test_settings();
    }
};

void fill_migration_test_record(BambuRecord &record, const char *id, const char *name,
                                const char *ip, const char *access_code, uint8_t language) {
    std::strncpy(record.id, id, sizeof(record.id) - 1);
    std::strncpy(record.name, name, sizeof(record.name) - 1);
    std::strncpy(record.printer_ip, ip, sizeof(record.printer_ip) - 1);
    std::strncpy(record.access_code, access_code, sizeof(record.access_code) - 1);
    record.language = language;
}

esp_err_t run_migration_fixture(bool use_legacy) {
    reset_migration_test_settings();
    MigrationTestCleanup cleanup;
    esp_err_t result = clear_migration_test_keys();
    if (result != ESP_OK) return result;

    if (use_legacy) {
        LegacyBambuStore fixture{};
        fixture.magic = LEGACY_STORE_MAGIC;
        fixture.version = 1;
        fixture.configured = 1;
        fixture.language = 1;
        std::strcpy(fixture.printer_ip, "192.0.2.22");
        std::strcpy(fixture.access_code, "ZYX98765");
        result = component::settings_write_blob(LEGACY_NVS_KEY, &fixture, sizeof(fixture));
    } else {
        BambuStoreV2 fixture{};
        fixture.magic = OLD_STORE_MAGIC;
        fixture.version = 2;
        fixture.count = 1;
        fill_migration_test_record(fixture.records[0], "fixture-v2", "Migration Fixture",
                                   "192.0.2.21", "ABC12345", 1);
        result = component::settings_write_blob(OLD_NVS_KEY, &fixture, sizeof(fixture));
        std::memset(&fixture, 0, sizeof(fixture));
    }
    if (result != ESP_OK) return result;

    result = bambu_component_init();
    if (result != ESP_OK) return result;

    BambuPrinterConfig configs[BAMBU_MAX_PRINTERS]{};
    size_t count = 0;
    result = bambu_component_export_legacy_configs(configs, BAMBU_MAX_PRINTERS, count);
    if (result != ESP_OK || count != 1) return result == ESP_OK ? ESP_ERR_INVALID_STATE : result;

    bool config_matches = false;
    if (use_legacy) {
        config_matches = std::strcmp(configs[0].id, "legacy-printer") == 0 &&
            std::strcmp(configs[0].name, "Bambu Printer") == 0 &&
            std::strcmp(configs[0].printer_ip, "192.0.2.22") == 0 &&
            std::strcmp(configs[0].access_code, "ZYX98765") == 0 && configs[0].language == 1;
    } else {
        config_matches = std::strcmp(configs[0].id, "fixture-v2") == 0 &&
            std::strcmp(configs[0].name, "Migration Fixture") == 0 &&
            std::strcmp(configs[0].printer_ip, "192.0.2.21") == 0 &&
            std::strcmp(configs[0].access_code, "ABC12345") == 0 && configs[0].language == 1;
    }
    std::memset(configs, 0, sizeof(configs));

    BambuStore saved{};
    bool found = false;
    result = component::settings_read_blob(NVS_KEY, &saved, sizeof(saved), found);
    const bool current_store_ok = result == ESP_OK && found && validate_store(saved) == ESP_OK && saved.count == 1;
    std::memset(&saved, 0, sizeof(saved));
    if (!config_matches || !current_store_ok) return ESP_ERR_INVALID_STATE;

    if (use_legacy) {
        LegacyBambuStore migrated{};
        found = false;
        result = component::settings_read_blob(LEGACY_NVS_KEY, &migrated, sizeof(migrated), found);
        const bool old_key_removed = result == ESP_OK && !found;
        std::memset(&migrated, 0, sizeof(migrated));
        return old_key_removed ? ESP_OK : ESP_ERR_INVALID_STATE;
    }

    BambuStoreV2 retired{};
    found = false;
    result = component::settings_read_blob(OLD_NVS_KEY, &retired, sizeof(retired), found);
    const bool old_store_retired = result == ESP_OK && found && validate_store_v2(retired) == ESP_OK && retired.count == 0;
    std::memset(&retired, 0, sizeof(retired));
    return old_store_retired ? ESP_OK : ESP_ERR_INVALID_STATE;
}
} // namespace

esp_err_t bambu_component_fault_test_bam2_migration() { return run_migration_fixture(false); }
esp_err_t bambu_component_fault_test_legacy_migration() { return run_migration_fixture(true); }
#endif

esp_err_t register_bambu_config_endpoint() {
    return wifi_prov_mgr_endpoint_register("bambu-config", bambu_config_handler, nullptr);
}
