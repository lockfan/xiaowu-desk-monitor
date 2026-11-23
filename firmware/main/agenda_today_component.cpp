#include "agenda_today_component.hpp"
#include "agenda_json_stream.hpp"
#include "agenda_dida_stream.hpp"
#include "agenda_provider_history.hpp"

#include "bounded_text.hpp"
#include "component_config_manager.hpp"
#include "component_runtime.hpp"
#include "cJSON.h"
#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_memory_utils.h"
#include "esp_timer.h"
#include "network_buffer.hpp"
#include "network_scheduler.hpp"
#include "mbedtls/platform_util.h"
#include "mbedtls/sha256.h"
#include "time_service.hpp"
#include "wifi_provisioning/manager.h"

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <inttypes.h>
#include <iterator>
#include <type_traits>

namespace {
constexpr char TAG[] = "agenda-today";
constexpr char NVS_KEY[] = "agenda_v1";
constexpr char CONFIG_NVS_KEY[] = "agenda_cfg";
constexpr uint32_t STORE_MAGIC = 0x41474431; // AGD1
constexpr uint8_t STORE_VERSION = 1;
constexpr uint32_t CONFIG_MAGIC = 0x41474331; // AGC1
constexpr uint8_t CONFIG_VERSION = 2;
constexpr uint8_t CONFIG_V1_VERSION = 1;
constexpr char AGENDA_TIME_ZONE[] = "Asia/Shanghai";
constexpr uint32_t UNSYNCED_RETRY_MS = 60000;
constexpr uint32_t PROVIDER_POLL_INTERVAL_MS = 300000;
constexpr uint32_t STORAGE_QUEUE_RETRY_MS = 60000;
constexpr uint32_t STORAGE_RETRY_MS[] = {300000, 900000, 3600000};
constexpr int64_t DAY_US = 24LL * 60 * 60 * 1000000;
constexpr size_t REQUEST_MAX_BYTES = 512;
constexpr size_t RESPONSE_MAX_BYTES = 1024;
constexpr size_t PROVIDER_RESPONSE_BYTES = 32768;
constexpr size_t DIDA_TOOLS_RESPONSE_BYTES = 262144;
constexpr size_t DIDA_TOOL_SCHEMA_TOTAL_BYTES_MAX = 24576;
constexpr int64_t PROVIDER_JOB_TIMEOUT_US = 60000000LL;
constexpr size_t PROVIDER_TASKS_MAX = 2000;
constexpr size_t PROVIDER_MAX_PAGES = 10;
constexpr size_t DIDA_PROJECTS_MAX = 128;
constexpr size_t DIDA_PROJECT_BATCH_SIZE = 8;
constexpr size_t DIDA_PROJECT_ID_MAX_BYTES = 96;
constexpr size_t DIDA_PROVIDER_TOOLS_MAX = 200;
constexpr size_t DIDA_TOOLS_MAX = 16;
constexpr size_t DIDA_RELEVANT_TOOLS_MAX = 16;
constexpr size_t DIDA_TOOL_NAME_MAX_BYTES = 64;
constexpr size_t PROVIDER_ID_BYTES = 12;

struct StoredAgendaItem {
    AgendaManualItem item{};
    uint8_t used = 0;
    uint8_t reserved[7]{};
};

struct AgendaConfigStore {
    uint32_t magic = CONFIG_MAGIC;
    uint16_t version = CONFIG_VERSION;
    uint8_t configured = 0;
    uint8_t source = static_cast<uint8_t>(AgendaSourceMode::ManualHttp);
    uint8_t privacy = 0;
    uint8_t language = static_cast<uint8_t>(AgendaLanguage::Default);
    uint8_t reserved[2]{};
    char gateway_base_url[97]{}; // Retained in-place for v2 NVS compatibility; provider polling no longer uses it.
    char todoist_client_id[97]{};
    union {
        char todoist_refresh_token[257]{};
        char dida_api_token[257];
    };
};

struct AgendaConfigStoreV1 {
    uint32_t magic = CONFIG_MAGIC;
    uint16_t version = CONFIG_V1_VERSION;
    uint8_t configured = 0;
    uint8_t source = static_cast<uint8_t>(AgendaSourceMode::ManualHttp);
    uint8_t privacy = 0;
    uint8_t language = static_cast<uint8_t>(AgendaLanguage::Default);
    uint8_t reserved[2]{};
};

struct AgendaPollPayload {
    uint32_t config_revision = 0;
    char date[11]{};
};

struct AgendaStore {
    uint32_t magic = STORE_MAGIC;
    uint16_t version = STORE_VERSION;
    uint8_t configured = 0;
    uint8_t source = static_cast<uint8_t>(AgendaSourceMode::ManualHttp);
    uint8_t privacy = 0;
    uint8_t language = static_cast<uint8_t>(AgendaLanguage::Default);
    uint8_t count = 0;
    uint8_t reserved = 0;
    StoredAgendaItem records[AGENDA_TODAY_MAX_ITEMS]{};
};

static_assert(std::is_trivially_copyable_v<AgendaStore>);
static_assert(std::is_trivially_copyable_v<AgendaConfigStore>);
static_assert(std::is_trivially_copyable_v<AgendaConfigStoreV1>);
static_assert(sizeof(AgendaConfigStore) <= 480, "Agenda provider credentials exceeded their bounded store budget");
static_assert(sizeof(StoredAgendaItem) <= 160, "Agenda item exceeded its resource card");
static_assert(sizeof(AgendaStore) <= 3072, "Agenda store exceeded its resource card");
static_assert(sizeof(AgendaConfigStore) == 464,
              "agenda_cfg persisted store size changed; review schema and resource budget");
static_assert(sizeof(StoredAgendaItem) == 144,
              "agenda_v1 item size changed; review schema and resource budget");
static_assert(sizeof(AgendaStore) == 2896,
              "agenda_v1 persisted store size changed; review schema and resource budget");
static_assert(offsetof(AgendaStore, records) + AGENDA_TODAY_MAX_ITEMS * sizeof(StoredAgendaItem) <= sizeof(AgendaStore));
static_assert(AGENDA_TODAY_MAX_ITEMS * sizeof(StoredAgendaItem) + sizeof(AgendaStore) <=
              component::SETTINGS_WORKSPACE_CAPACITY,
              "Agenda staging exceeded the shared PSRAM workspace");
static_assert(sizeof(AgendaTodaySnapshot) + 2048 <= 8192,
              "Agenda snapshot exceeded the component JSON item budget");
static_assert(sizeof(AgendaPollPayload) <= network::JOB_PAYLOAD_BYTES);

component::Settings<AgendaStore> settings;
component::Settings<AgendaConfigStore> config_settings;
component::DataBuffer<AgendaTodaySnapshot, 1> latest_data;
AgendaTodayLegacyExport *manager_agenda_scratch = nullptr; // Reusable PSRAM snapshot, serialized by lifecycle_mutex.
StaticSemaphore_t lifecycle_mutex_storage{};
SemaphoreHandle_t lifecycle_mutex = xSemaphoreCreateMutexStatic(&lifecycle_mutex_storage);
bool initialized = false;
bool config_loaded = false;
bool settings_loaded = false;
bool latest_data_ready = false;
bool runtime_registered = false;
bool manager_provider_active = false;
uint32_t manager_provider_revision = 0;
AgendaSourceMode manager_provider_source = AgendaSourceMode::ManualHttp;
bool cleanup_pending = false;
uint8_t cleanup_failures = 0;
int64_t cleanup_retry_at_us = 0;
bool provider_poll_pending = false;
uint32_t provider_poll_pending_job_id = 0;
uint32_t provider_poll_pending_revision = 0;
int64_t provider_next_poll_at_us = 0;
uint32_t provider_next_job_id = 1;
char provider_last_poll_date[11]{};
agenda::provider_history::HistoryEntry *provider_daily_history = nullptr;
size_t provider_daily_history_count = 0;
char provider_daily_history_date[11]{};
AgendaSourceMode provider_daily_history_source = AgendaSourceMode::ManualHttp;
struct TodoistAccessCache {
    char token[257]{};
    int64_t expires_at_utc = 0;
    uint32_t config_revision = 0;
};
TodoistAccessCache todoist_access_cache{};

void reset_provider_daily_history_locked(bool release) {
    if (provider_daily_history) {
        if (release) {
            mbedtls_platform_zeroize(provider_daily_history,
                sizeof(agenda::provider_history::HistoryEntry) * PROVIDER_TASKS_MAX);
            heap_caps_free(provider_daily_history);
            provider_daily_history = nullptr;
        } else {
            std::memset(provider_daily_history, 0,
                sizeof(agenda::provider_history::HistoryEntry) * PROVIDER_TASKS_MAX);
        }
    }
    provider_daily_history_count = 0;
    provider_daily_history_date[0] = '\0';
    provider_daily_history_source = AgendaSourceMode::ManualHttp;
}

void clear_todoist_access_cache_locked() {
    mbedtls_platform_zeroize(&todoist_access_cache, sizeof(todoist_access_cache));
}

struct TodoistCredentialScratch {
    char client_id[97]{};
    char provider_token[257]{};
    char access_token[257]{};
    ~TodoistCredentialScratch() { mbedtls_platform_zeroize(this, sizeof(*this)); }
};
struct AuthorizationScratch {
    char value[264]{};
    ~AuthorizationScratch() { mbedtls_platform_zeroize(value, sizeof(value)); }
};

struct AgendaSnapshotScratch {
    network::Buffer<AgendaTodaySnapshot> storage;
    ~AgendaSnapshotScratch() {
        if (storage) mbedtls_platform_zeroize(storage.get(), sizeof(AgendaTodaySnapshot));
    }
    explicit operator bool() const { return static_cast<bool>(storage); }
    AgendaTodaySnapshot &operator*() const { return *storage; }
    AgendaTodaySnapshot *operator->() const { return storage.get(); }
    AgendaTodaySnapshot *get() const { return storage.get(); }
};

using ProviderIndexEntry = agenda::provider_history::HistoryEntry;
static_assert(sizeof(ProviderIndexEntry) * PROVIDER_TASKS_MAX <= 32 * 1024,
              "Agenda provider dedupe index exceeded its PSRAM resource card");

AgendaComponentSettings settings_from_store(const AgendaConfigStore &store);
esp_err_t ensure_config_loaded_locked();

bool valid_id(const char *value) {
    if (!value || !*value || std::strlen(value) > AGENDA_TODAY_ID_MAX_BYTES) return false;
    for (const unsigned char *p = reinterpret_cast<const unsigned char *>(value); *p; ++p)
        if (!(std::isalnum(*p) || *p == '_' || *p == '-')) return false;
    return true;
}

bool valid_date(const char *value) {
    if (!value || std::strlen(value) != 10 || value[4] != '-' || value[7] != '-') return false;
    for (size_t i = 0; i < 10; ++i) if (i != 4 && i != 7 && !std::isdigit(static_cast<unsigned char>(value[i]))) return false;
    const int year = (value[0] - '0') * 1000 + (value[1] - '0') * 100 + (value[2] - '0') * 10 + value[3] - '0';
    const unsigned month = static_cast<unsigned>((value[5] - '0') * 10 + value[6] - '0');
    const unsigned day = static_cast<unsigned>((value[8] - '0') * 10 + value[9] - '0');
    static constexpr unsigned days[] = {31,28,31,30,31,30,31,31,30,31,30,31};
    if (year < 2024 || year > 2099 || month < 1 || month > 12) return false;
    const bool leap = year % 4 == 0 && (year % 100 != 0 || year % 400 == 0);
    const unsigned month_days = days[month - 1] + (month == 2 && leap ? 1U : 0U);
    return day >= 1 && day <= month_days;
}

bool current_local_date(char date[11]) {
    if (!date || !time_service_is_synchronized()) return false;
    time_t utc{};
    int32_t microseconds = 0;
    tm local{};
    return time_service_get_utc(utc, microseconds) &&
        time_service_to_local(utc, AGENDA_TIME_ZONE, local) == ESP_OK &&
        std::strftime(date, 11, "%Y-%m-%d", &local) != 0;
}

bool valid_time(const char *value) {
    if (!value || !*value) return true;
    const size_t length = std::strlen(value);
    if (length != 5 && length != 8) return false;
    if (value[2] != ':' || (length == 8 && value[5] != ':')) return false;
    for (size_t i = 0; i < length; ++i)
        if (i != 2 && (length == 5 || i != 5) && !std::isdigit(static_cast<unsigned char>(value[i]))) return false;
    const unsigned hour = static_cast<unsigned>((value[0] - '0') * 10 + value[1] - '0');
    const unsigned minute = static_cast<unsigned>((value[3] - '0') * 10 + value[4] - '0');
    const unsigned second = length == 8 ? static_cast<unsigned>((value[6] - '0') * 10 + value[7] - '0') : 0;
    return hour < 24 && minute < 60 && second < 60;
}

bool valid_text(const char *value, size_t maximum) {
    if (!value) return false;
    const size_t length = std::strlen(value);
    if (length == 0 || length > maximum) return false;
    for (size_t i = 0; i < length; ++i) {
        const unsigned char c = static_cast<unsigned char>(value[i]);
        if (c < 0x20 || c == 0x7f) return false;
    }
    return true;
}

bool copy_text_bounded(const char *source, char *destination, size_t capacity) {
    if (!source || !destination || capacity < 2) return false;
    const size_t length = strnlen(source, capacity);
    if (length == 0 || length >= capacity) return false;
    std::memcpy(destination, source, length + 1);
    return true;
}

bool valid_gateway_base_url(const char *value) {
    if (!value) return false;
    const size_t length = std::strlen(value);
    if (length < 10 || length >= 97) return false;
    const char *host = nullptr;
    if (std::strncmp(value, "http://", 7) == 0) host = value + 7;
    else if (std::strncmp(value, "https://", 8) == 0) host = value + 8;
    else return false;
    if (!*host || std::strchr(host, '/') || std::strchr(host, '?') || std::strchr(host, '#') || std::strchr(host, '@')) return false;
    for (const unsigned char *p = reinterpret_cast<const unsigned char *>(host); *p; ++p)
        if (!(std::isalnum(*p) || *p == '.' || *p == '-' || *p == ':' || *p == '[' || *p == ']')) return false;
    return true;
}

bool valid_todoist_client_id(const char *value) {
    if (!value || !*value || std::strlen(value) >= 97) return false;
    for (const unsigned char *p = reinterpret_cast<const unsigned char *>(value); *p; ++p)
        if (!(std::isalnum(*p) || *p == '_' || *p == '-')) return false;
    return true;
}

bool valid_todoist_refresh_token(const char *value) {
    if (!value || !*value || std::strlen(value) >= 257) return false;
    for (const unsigned char *p = reinterpret_cast<const unsigned char *>(value); *p; ++p)
        if (*p < 0x21 || *p > 0x7e) return false;
    return true;
}

bool valid_dida_api_token(const char *value) {
    return valid_todoist_refresh_token(value);
}

int64_t day_ordinal(const char *date) {
    if (!valid_date(date)) return INT64_MIN;
    int year = (date[0] - '0') * 1000 + (date[1] - '0') * 100 + (date[2] - '0') * 10 + date[3] - '0';
    const unsigned month = static_cast<unsigned>((date[5] - '0') * 10 + date[6] - '0');
    const unsigned day = static_cast<unsigned>((date[8] - '0') * 10 + date[9] - '0');
    year -= month <= 2;
    const int era = (year >= 0 ? year : year - 399) / 400;
    const unsigned yoe = static_cast<unsigned>(year - era * 400);
    const unsigned adjusted_month = month > 2 ? month - 3 : month + 9;
    const unsigned doy = (153 * adjusted_month + 2) / 5 + day - 1;
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    // Day ordinals are Unix-relative because callers convert them to time_t seconds.
    return static_cast<int64_t>(era) * 146097 + static_cast<int64_t>(doe) - 719468;
}

const char *source_name(AgendaSourceMode source) {
    switch (source) {
        case AgendaSourceMode::Todoist: return "todoist";
        case AgendaSourceMode::Dida365: return "dida365";
        default: return "manual_http";
    }
}

bool decode_source(const char *value, AgendaSourceMode &source) {
    if (!value) return false;
    if (std::strcmp(value, "manual_http") == 0) source = AgendaSourceMode::ManualHttp;
    else if (std::strcmp(value, "todoist") == 0) source = AgendaSourceMode::Todoist;
    else if (std::strcmp(value, "dida365") == 0) source = AgendaSourceMode::Dida365;
    else return false;
    return true;
}

const char *language_name(AgendaLanguage language) {
    return language == AgendaLanguage::English ? "en" : language == AgendaLanguage::Chinese ? "zh" : "default";
}

bool decode_language(const char *value, AgendaLanguage &language) {
    if (!value) return false;
    if (std::strcmp(value, "default") == 0) language = AgendaLanguage::Default;
    else if (std::strcmp(value, "zh") == 0) language = AgendaLanguage::Chinese;
    else if (std::strcmp(value, "en") == 0) language = AgendaLanguage::English;
    else return false;
    return true;
}

bool valid_store(const AgendaStore &store, size_t stored_size) {
    const size_t minimum = offsetof(AgendaStore, records);
    const size_t actual = minimum + static_cast<size_t>(store.count) * sizeof(StoredAgendaItem);
    if (store.magic != STORE_MAGIC || store.version != STORE_VERSION || store.configured > 1 ||
        store.source > static_cast<uint8_t>(AgendaSourceMode::Dida365) || store.privacy > 1 ||
        store.language > static_cast<uint8_t>(AgendaLanguage::English) || store.count > AGENDA_TODAY_MAX_ITEMS ||
        store.reserved != 0 || stored_size != actual) return false;
    for (size_t i = 0; i < store.count; ++i) {
        const auto &record = store.records[i];
        const auto &item = record.item;
        if (record.used != 1 ||
            !std::memchr(item.id, '\0', sizeof(item.id)) || !valid_id(item.id) ||
            !std::memchr(item.title, '\0', sizeof(item.title)) || !valid_text(item.title, AGENDA_TODAY_TITLE_MAX_BYTES) ||
            !std::memchr(item.due_date, '\0', sizeof(item.due_date)) || !valid_date(item.due_date) ||
            !std::memchr(item.due_time, '\0', sizeof(item.due_time)) || !valid_time(item.due_time) ||
            !std::memchr(item.completed_date, '\0', sizeof(item.completed_date)) || item.completed > 1 ||
            item.highest_priority > 1 || (item.completed && (!valid_date(item.completed_date) || item.completed_at_utc <= 0)) ||
            item.completed_at_utc > 4102444800LL ||
            (!item.completed && (item.completed_date[0] || item.completed_at_utc != 0))) return false;
        for (uint8_t value : record.reserved) if (value != 0) return false;
        for (uint8_t value : item.reserved) if (value != 0) return false;
        for (size_t prior = 0; prior < i; ++prior)
            if (std::strcmp(item.id, store.records[prior].item.id) == 0) return false;
    }
    for (size_t i = store.count; i < AGENDA_TODAY_MAX_ITEMS; ++i) {
        const auto &record = store.records[i];
        if (record.used != 0) return false;
        for (uint8_t value : record.reserved) if (value != 0) return false;
    }
    return true;
}

esp_err_t migrate_config_store(AgendaConfigStore &store, size_t stored_size) {
    if (stored_size == sizeof(AgendaConfigStore)) {
        if (store.magic != CONFIG_MAGIC || store.version != CONFIG_VERSION || store.configured > 1 ||
            store.source > static_cast<uint8_t>(AgendaSourceMode::Dida365) || store.privacy > 1 ||
            store.language > static_cast<uint8_t>(AgendaLanguage::English) ||
            !std::memchr(store.gateway_base_url, '\0', sizeof(store.gateway_base_url)) ||
            !std::memchr(store.todoist_client_id, '\0', sizeof(store.todoist_client_id)) ||
            !std::memchr(store.todoist_refresh_token, '\0', sizeof(store.todoist_refresh_token))) return ESP_ERR_INVALID_STATE;
        for (uint8_t value : store.reserved) if (value != 0) return ESP_ERR_INVALID_STATE;
        const bool has_client = store.todoist_client_id[0] != '\0';
        const bool has_token = store.todoist_refresh_token[0] != '\0';
        if (store.gateway_base_url[0] && !valid_gateway_base_url(store.gateway_base_url)) return ESP_ERR_INVALID_STATE;
        if (has_client && !valid_todoist_client_id(store.todoist_client_id)) return ESP_ERR_INVALID_STATE;
        if (has_token && !valid_todoist_refresh_token(store.todoist_refresh_token)) return ESP_ERR_INVALID_STATE;
        if (has_client && !has_token) return ESP_ERR_INVALID_STATE;
        return ESP_OK;
    }
    if (stored_size != sizeof(AgendaConfigStoreV1)) return ESP_ERR_INVALID_STATE;
    const auto *legacy = reinterpret_cast<const AgendaConfigStoreV1 *>(&store);
    if (legacy->magic != CONFIG_MAGIC || legacy->version != CONFIG_V1_VERSION || legacy->configured > 1 ||
        legacy->source > static_cast<uint8_t>(AgendaSourceMode::Dida365) || legacy->privacy > 1 ||
        legacy->language > static_cast<uint8_t>(AgendaLanguage::English)) return ESP_ERR_INVALID_STATE;
    for (uint8_t value : legacy->reserved) if (value != 0) return ESP_ERR_INVALID_STATE;
    AgendaConfigStore migrated{};
    migrated.configured = legacy->configured;
    migrated.source = legacy->source;
    migrated.privacy = legacy->privacy;
    migrated.language = legacy->language;
    store = migrated;
    return ESP_OK;
}

AgendaTodayLegacyExport *manager_agenda_export_locked();
void clear_manager_agenda_export(AgendaTodayLegacyExport *out);

esp_err_t copy_provider_config(uint32_t expected_revision, AgendaSourceMode &source,
                               char (&client_id)[97], char (&provider_token)[257]) {
    source = AgendaSourceMode::ManualHttp;
    client_id[0] = '\0';
    provider_token[0] = '\0';
    if (!lifecycle_mutex || xSemaphoreTake(lifecycle_mutex, pdMS_TO_TICKS(250)) != pdTRUE) return ESP_ERR_TIMEOUT;
    auto *snapshot = manager_agenda_export_locked();
    uint32_t revision = 0;
    esp_err_t result = snapshot ? component_config::copy_agenda(*snapshot, revision) : ESP_ERR_NO_MEM;
    if (result == ESP_OK) {
        const AgendaComponentSettings &config = snapshot->settings;
        source = config.source;
        if (snapshot->credential_kind == AgendaLegacyCredentialKind::Todoist)
            (void)component::copy_bounded_text(snapshot->todoist_client_id, client_id);
        if (snapshot->credential_kind == AgendaLegacyCredentialKind::Todoist ||
            snapshot->credential_kind == AgendaLegacyCredentialKind::Dida365)
            (void)component::copy_bounded_text(snapshot->provider_token, provider_token);
        if (revision != expected_revision || !config.configured ||
            (config.source != AgendaSourceMode::Todoist && config.source != AgendaSourceMode::Dida365))
            result = ESP_ERR_INVALID_STATE;
        else if (!valid_todoist_refresh_token(provider_token) ||
                 (config.source == AgendaSourceMode::Todoist && !valid_todoist_client_id(client_id)) ||
                 (config.source == AgendaSourceMode::Dida365 && client_id[0])) result = ESP_ERR_NOT_FOUND;
    }
    if (snapshot) clear_manager_agenda_export(snapshot);
    xSemaphoreGive(lifecycle_mutex);
    return result;
}

esp_err_t validate_bounded_store(const AgendaStore &store, size_t size) {
    return valid_store(store, size) ? ESP_OK : ESP_ERR_INVALID_STATE;
}

size_t persisted_size(const AgendaStore &store) {
    return offsetof(AgendaStore, records) + static_cast<size_t>(store.count) * sizeof(StoredAgendaItem);
}

bool current_local_time(time_t &utc, tm &local, char date[11], char *time = nullptr) {
    int32_t microseconds = 0;
    if (!time_service_is_synchronized() || !time_service_get_utc(utc, microseconds) ||
        time_service_to_local(utc, AGENDA_TIME_ZONE, local) != ESP_OK ||
        std::strftime(date, 11, "%Y-%m-%d", &local) == 0 ||
        (time && std::strftime(time, 9, "%H:%M:%S", &local) == 0)) return false;
    return true;
}

bool item_expired(const AgendaManualItem &item, const char *today) {
    if (item.completed) return std::strcmp(item.completed_date, today) < 0;
    const int64_t due_day = day_ordinal(item.due_date);
    const int64_t current_day = day_ordinal(today);
    return due_day != INT64_MIN && current_day != INT64_MIN && current_day - due_day >= 8;
}

bool prune_store(AgendaStore &store, const char *today) {
    size_t write = 0;
    bool changed = false;
    for (size_t read = 0; read < store.count; ++read) {
        auto &record = store.records[read];
        if (item_expired(record.item, today)) {
            changed = true;
            continue;
        }
        if (write != read) store.records[write] = record;
        ++write;
    }
    if (changed) {
        for (size_t index = write; index < AGENDA_TODAY_MAX_ITEMS; ++index)
            std::memset(&store.records[index], 0, sizeof(store.records[index]));
        store.count = static_cast<uint8_t>(write);
    }
    return changed;
}

AgendaComponentSettings settings_from_store(const AgendaConfigStore &store) {
    return {store.configured != 0, static_cast<AgendaSourceMode>(store.source), store.privacy != 0,
            static_cast<AgendaLanguage>(store.language)};
}

AgendaTodayLegacyExport *manager_agenda_export_locked() {
    if (!manager_agenda_scratch) manager_agenda_scratch = static_cast<AgendaTodayLegacyExport *>(
        heap_caps_malloc(sizeof(AgendaTodayLegacyExport), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (manager_agenda_scratch) std::memset(manager_agenda_scratch, 0, sizeof(*manager_agenda_scratch));
    return manager_agenda_scratch;
}

void clear_manager_agenda_export(AgendaTodayLegacyExport *out) {
    if (!out) return;
    mbedtls_platform_zeroize(out, sizeof(*out));
}

esp_err_t ensure_config_loaded_locked() {
    if (config_loaded) return ESP_OK;
    const esp_err_t result = config_settings.load_bounded_migrating(CONFIG_NVS_KEY,
        sizeof(AgendaConfigStoreV1), migrate_config_store);
    if (result == ESP_OK) config_loaded = true;
    return result;
}

esp_err_t ensure_loaded_locked() {
    if (settings_loaded) return ESP_OK;
    const esp_err_t result = settings.load_bounded(NVS_KEY, offsetof(AgendaStore, records), validate_bounded_store);
    if (result == ESP_OK) settings_loaded = true;
    return result;
}

void notify_runtime() {
    if (runtime_registered) component_runtime_notify(COMPONENT_EVENT_CONFIG_CHANGED);
}

uint32_t agenda_runtime_job(void *, uint32_t);
esp_err_t cleanup_expired_items(void *);

uint32_t delay_to_midnight(const tm &local, int32_t microseconds) {
    const int64_t elapsed = static_cast<int64_t>(local.tm_hour) * 3600LL * 1000000LL +
        static_cast<int64_t>(local.tm_min) * 60LL * 1000000LL +
        static_cast<int64_t>(local.tm_sec) * 1000000LL + microseconds;
    const int64_t remaining = DAY_US - elapsed;
    return static_cast<uint32_t>(std::clamp<int64_t>((remaining + 999) / 1000, 1000, 86400000));
}

void sort_snapshot(AgendaTodaySnapshot &snapshot) {
    auto before = [](const AgendaSnapshotItem &left, const AgendaSnapshotItem &right) {
        if (left.completed != right.completed) return left.completed < right.completed;
        if (left.overdue != right.overdue) return left.overdue > right.overdue;
        const bool left_timed = left.due_time[0] != '\0';
        const bool right_timed = right.due_time[0] != '\0';
        if (left_timed != right_timed) return left_timed;
        if (left_timed) return std::strcmp(left.due_time, right.due_time) < 0;
        return false;
    };
    for (size_t index = 1; index < snapshot.item_count; ++index) {
        const AgendaSnapshotItem value = snapshot.items[index];
        size_t target = index;
        while (target && before(value, snapshot.items[target - 1])) {
            snapshot.items[target] = snapshot.items[target - 1];
            --target;
        }
        snapshot.items[target] = value;
    }
}

esp_err_t settings_after_change(AgendaStore &next) {
    bool changed = false;
    const bool erase = next.count == 0;
    const size_t size = erase ? 0 : persisted_size(next);
    return settings.replace_bounded(next, size, changed, erase,
        [](const AgendaStore &, uint32_t revision) {
            if (latest_data_ready) latest_data.reset(0, revision);
            notify_runtime();
        });
}

esp_err_t prepare_manual_runtime_locked() {
    if (!latest_data_ready) {
        const esp_err_t result = latest_data.init();
        if (result != ESP_OK) return result;
        latest_data_ready = true;
    }
    if (!runtime_registered) {
        const esp_err_t result = component_runtime_register(agenda_runtime_job, nullptr, 0,
            COMPONENT_EVENT_CONFIG_CHANGED | COMPONENT_EVENT_TIME_SYNCED);
        if (result != ESP_OK) {
            latest_data.release();
            latest_data_ready = false;
            return result;
        }
        runtime_registered = true;
    }
    return ESP_OK;
}

esp_err_t copy_candidate_locked(AgendaStore *&candidate) {
    candidate = nullptr;
    const esp_err_t loaded = ensure_loaded_locked();
    if (loaded != ESP_OK) return loaded;
    candidate = static_cast<AgendaStore *>(component::settings_blob_allocate(sizeof(AgendaStore)));
    if (!candidate) return ESP_ERR_NO_MEM;
    *candidate = AgendaStore{};
    settings.read([&](const AgendaStore &store, uint32_t) { std::memcpy(candidate, &store, sizeof(store)); });
    return ESP_OK;
}

void release_candidate(AgendaStore *candidate) {
    if (!candidate) return;
    std::memset(candidate, 0, sizeof(*candidate));
    component::settings_blob_free(candidate);
}

bool parse_due_time_seconds(const char *value, int &seconds) {
    if (!value || !*value) return false;
    const unsigned hour = static_cast<unsigned>((value[0] - '0') * 10 + value[1] - '0');
    const unsigned minute = static_cast<unsigned>((value[3] - '0') * 10 + value[4] - '0');
    const unsigned second = value[5] == ':' ? static_cast<unsigned>((value[6] - '0') * 10 + value[7] - '0') : 0;
    seconds = static_cast<int>(hour * 3600 + minute * 60 + second);
    return true;
}

void fill_snapshot_item(const AgendaManualItem &source, AgendaSnapshotItem &target, bool overdue) {
    std::memset(&target, 0, sizeof(target));
    (void)component::copy_bounded_text(source.id, target.id);
    (void)component::copy_bounded_text(source.title, target.title);
    (void)component::copy_bounded_text(source.due_date, target.due_date);
    (void)component::copy_bounded_text(source.due_time, target.due_time);
    target.completed = source.completed;
    target.highest_priority = source.highest_priority;
    target.overdue = overdue ? 1 : 0;
    target.completed_at_utc = source.completed_at_utc;
}

template<size_t Capacity> struct TodoistSensitiveBuffer {
    network::Buffer<char, Capacity> storage;
    ~TodoistSensitiveBuffer() {
        if (storage) mbedtls_platform_zeroize(storage.get(), Capacity);
    }
    char *get() const { return storage.get(); }
    explicit operator bool() const { return static_cast<bool>(storage); }
};

bool json_uint(const cJSON *object, const char *key, uint32_t maximum, uint32_t &value) {
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(object, key);
    if (!cJSON_IsNumber(item) || item->valuedouble < 0 || item->valuedouble > maximum ||
        static_cast<double>(static_cast<uint32_t>(item->valuedouble)) != item->valuedouble) return false;
    value = static_cast<uint32_t>(item->valuedouble);
    return true;
}

bool append_form_encoded(const char *value, char *output, size_t capacity, size_t &used) {
    static constexpr char HEX[] = "0123456789ABCDEF";
    if (!value || !output || used >= capacity) return false;
    for (const unsigned char *p = reinterpret_cast<const unsigned char *>(value); *p; ++p) {
        const bool plain = (*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') ||
            (*p >= '0' && *p <= '9') || *p == '-' || *p == '_' || *p == '.' || *p == '*';
        const size_t required = plain ? 1 : *p == ' ' ? 1 : 3;
        if (used + required >= capacity) return false;
        if (plain) output[used++] = static_cast<char>(*p);
        else if (*p == ' ') output[used++] = '+';
        else { output[used++] = '%'; output[used++] = HEX[*p >> 4]; output[used++] = HEX[*p & 0xf]; }
    }
    output[used] = '\0';
    return true;
}

esp_err_t perform_agenda_http(const char *url, esp_http_client_method_t method,
                              const char *header_name, const char *header_value,
                              const char *content_type, const char *body, int64_t deadline_us,
                              char *response, size_t response_capacity, size_t &response_length,
                              int &status, const char *accept = "application/json",
                              const char *header2_name = nullptr, const char *header2_value = nullptr,
                              const char *header3_name = nullptr, const char *header3_value = nullptr,
                              const char *capture_header = nullptr, char *captured_value = nullptr,
                              size_t captured_capacity = 0, int64_t *declared_response_length = nullptr) {
    response_length = 0;
    status = 0;
    if (!url || !response || response_capacity < 2 || deadline_us <= esp_timer_get_time()) return ESP_ERR_INVALID_ARG;
    response[0] = '\0';
    esp_http_client_config_t config{};
    config.url = url;
    config.method = method;
    config.timeout_ms = static_cast<int>(std::min<int64_t>(15000,
        std::max<int64_t>(1, (deadline_us - esp_timer_get_time()) / 1000)));
    config.buffer_size = 1024;
    config.buffer_size_tx = 1024;
    config.keep_alive_enable = false;
    config.disable_auto_redirect = true;
    config.crt_bundle_attach = esp_crt_bundle_attach;
    esp_http_client_handle_t client = esp_http_client_init(&config);
    if (!client) return ESP_ERR_NO_MEM;
    const auto update_timeout_from_deadline = [&]() -> esp_err_t {
        const int64_t remaining_us = deadline_us - esp_timer_get_time();
        if (remaining_us <= 0) return ESP_ERR_TIMEOUT;
        const int64_t remaining_ms = (remaining_us + 999) / 1000;
        return esp_http_client_set_timeout_ms(client,
            static_cast<int>(std::min<int64_t>(15000, std::max<int64_t>(1, remaining_ms))));
    };
    esp_err_t result = ESP_OK;
    if (header_name && header_value) result = esp_http_client_set_header(client, header_name, header_value);
    if (result == ESP_OK && content_type) result = esp_http_client_set_header(client, "Content-Type", content_type);
    if (result == ESP_OK && header2_name && header2_value)
        result = esp_http_client_set_header(client, header2_name, header2_value);
    if (result == ESP_OK && header3_name && header3_value)
        result = esp_http_client_set_header(client, header3_name, header3_value);
    if (result == ESP_OK) result = esp_http_client_set_header(client, "Accept", accept ? accept : "application/json");
    if (result == ESP_OK) result = esp_http_client_set_header(client, "Accept-Encoding", "identity");
    const int body_length = body ? static_cast<int>(std::strlen(body)) : 0;
    network::ScopedTlsSessionLease tls;
    if (result == ESP_OK && std::strncmp(url, "https://", 8) == 0) {
        const int64_t remaining_us = deadline_us - esp_timer_get_time();
        if (remaining_us <= 0) result = ESP_ERR_TIMEOUT;
        else result = tls.acquire(static_cast<uint32_t>(
            std::min<int64_t>(12000, std::max<int64_t>(1, (remaining_us + 999) / 1000))));
    }
    bool opened = false;
    if (result == ESP_OK) result = update_timeout_from_deadline();
    if (result == ESP_OK) {
        result = esp_http_client_open(client, body_length);
        opened = result == ESP_OK;
    }
    if (result == ESP_OK && body_length > 0) {
        result = update_timeout_from_deadline();
        if (result == ESP_OK) {
            const int written = esp_http_client_write(client, body, body_length);
            if (written != body_length) result = ESP_FAIL;
        }
    }
    int64_t content_length = -1;
    if (result == ESP_OK) {
        result = update_timeout_from_deadline();
        if (result == ESP_OK) {
            content_length = esp_http_client_fetch_headers(client);
            status = esp_http_client_get_status_code(client);
            if (declared_response_length) *declared_response_length = content_length;
            if (content_length > static_cast<int64_t>(response_capacity - 1)) result = ESP_ERR_INVALID_SIZE;
            if (result == ESP_OK && capture_header && captured_value && captured_capacity > 0) {
                captured_value[0] = '\0';
                char *header_value_out = nullptr;
                if (esp_http_client_get_header(client, capture_header, &header_value_out) == ESP_OK && header_value_out) {
                    const size_t header_length = strnlen(header_value_out, captured_capacity);
                    if (header_length >= captured_capacity) result = ESP_ERR_INVALID_SIZE;
                    else std::memcpy(captured_value, header_value_out, header_length + 1);
                }
            }
        }
    }
    while (result == ESP_OK) {
        result = update_timeout_from_deadline();
        if (result != ESP_OK) break;
        const size_t remaining = response_capacity - 1 - response_length;
        if (!remaining) { result = ESP_ERR_INVALID_SIZE; break; }
        const int read = esp_http_client_read(client, response + response_length,
            static_cast<int>(std::min<size_t>(remaining, 512)));
        if (read < 0) { result = ESP_FAIL; break; }
        if (read == 0) break;
        response_length += static_cast<size_t>(read);
        response[response_length] = '\0';
    }
    if (result == ESP_OK && !esp_http_client_is_complete_data_received(client))
        result = ESP_ERR_INVALID_RESPONSE;
    if (opened) esp_http_client_close(client);
    esp_http_client_cleanup(client);
    tls.release();
    // ESP-IDF returns 0 from fetch_headers for chunked responses; the chunk
    // completion API above validates those. Compare lengths only when a
    // positive Content-Length was actually supplied.
    if (result == ESP_OK && content_length > 0 && response_length != static_cast<size_t>(content_length))
        result = ESP_ERR_INVALID_RESPONSE;
    return result;
}

const cJSON *object_member(const cJSON *object, const char *first, const char *second = nullptr,
                           const char *third = nullptr) {
    const cJSON *value = first ? cJSON_GetObjectItemCaseSensitive(object, first) : nullptr;
    if (!value && second) value = cJSON_GetObjectItemCaseSensitive(object, second);
    if (!value && third) value = cJSON_GetObjectItemCaseSensitive(object, third);
    return value;
}

bool copy_json_identifier(const cJSON *value, char *target, size_t capacity) {
    if (!value || !target || capacity < 2) return false;
    if (cJSON_IsString(value) && value->valuestring)
        return copy_text_bounded(value->valuestring, target, capacity);
    if (cJSON_IsNumber(value) && value->valuedouble >= 0 && value->valuedouble <= 9007199254740991.0 &&
        static_cast<double>(static_cast<uint64_t>(value->valuedouble)) == value->valuedouble) {
        const int count = std::snprintf(target, capacity, "%llu",
            static_cast<unsigned long long>(static_cast<uint64_t>(value->valuedouble)));
        return count > 0 && static_cast<size_t>(count) < capacity;
    }
    return false;
}

bool copy_json_string(const cJSON *object, const char *a, const char *b, const char *c,
                      char *target, size_t capacity) {
    const cJSON *value = object_member(object, a, b, c);
    if (!cJSON_IsString(value) || !value->valuestring) return false;
    return copy_text_bounded(value->valuestring, target, capacity);
}

bool parse_iso_timestamp(const char *text, bool floating_is_local, int64_t &utc_seconds,
                         char date[11] = nullptr, char time[9] = nullptr) {
    if (!text) return false;
    const size_t length = std::strlen(text);
    if (length < 10) return false;
    char raw_date[11]{};
    std::memcpy(raw_date, text, 10);
    if (!valid_date(raw_date)) return false;
    int hour = 0, minute = 0, second = 0;
    bool timed = false;
    size_t suffix = 10;
    if (text[10] == 'T' || text[10] == ' ') {
        timed = true;
        size_t position = 11;
        if (length < position + 5 || text[position + 2] != ':' ||
            !std::isdigit(static_cast<unsigned char>(text[position])) ||
            !std::isdigit(static_cast<unsigned char>(text[position + 1])) ||
            !std::isdigit(static_cast<unsigned char>(text[position + 3])) ||
            !std::isdigit(static_cast<unsigned char>(text[position + 4]))) return false;
        hour = (text[position] - '0') * 10 + text[position + 1] - '0';
        minute = (text[position + 3] - '0') * 10 + text[position + 4] - '0';
        position += 5;
        if (position < length && text[position] == ':') {
            if (length < position + 3 ||
                !std::isdigit(static_cast<unsigned char>(text[position + 1])) ||
                !std::isdigit(static_cast<unsigned char>(text[position + 2]))) return false;
            second = (text[position + 1] - '0') * 10 + text[position + 2] - '0';
            position += 3;
        }
        if (hour >= 24 || minute >= 60 || second >= 60) return false;
        if (position < length && text[position] == '.') {
            ++position;
            const size_t fraction_start = position;
            while (position < length && std::isdigit(static_cast<unsigned char>(text[position]))) ++position;
            if (position == fraction_start) return false;
        }
        suffix = position;
    }
    int offset_seconds = floating_is_local ? 8 * 3600 : 0;
    if (suffix < length && timed && (text[suffix] == '+' || text[suffix] == '-')) {
        const int sign = text[suffix] == '+' ? 1 : -1;
        const size_t zone_length = length - suffix - 1;
        const char *zone = text + suffix + 1;
        int offset_hour = 0;
        int offset_minute = 0;
        if (zone_length == 4 && std::isdigit(static_cast<unsigned char>(zone[0])) &&
            std::isdigit(static_cast<unsigned char>(zone[1])) &&
            std::isdigit(static_cast<unsigned char>(zone[2])) &&
            std::isdigit(static_cast<unsigned char>(zone[3]))) {
            offset_hour = (zone[0] - '0') * 10 + zone[1] - '0';
            offset_minute = (zone[2] - '0') * 10 + zone[3] - '0';
        } else if (zone_length == 5 && std::isdigit(static_cast<unsigned char>(zone[0])) &&
            std::isdigit(static_cast<unsigned char>(zone[1])) && zone[2] == ':' &&
            std::isdigit(static_cast<unsigned char>(zone[3])) &&
            std::isdigit(static_cast<unsigned char>(zone[4]))) {
            offset_hour = (zone[0] - '0') * 10 + zone[1] - '0';
            offset_minute = (zone[3] - '0') * 10 + zone[4] - '0';
        } else return false;
        if (offset_hour > 14 || offset_minute > 59 || (offset_hour == 14 && offset_minute != 0)) return false;
        offset_seconds = sign * (offset_hour * 3600 + offset_minute * 60);
    } else if (suffix + 1 == length && timed && text[suffix] == 'Z') {
        offset_seconds = 0;
    } else if (suffix != length) return false;
    const int64_t local_like = day_ordinal(raw_date) * 86400LL + hour * 3600LL + minute * 60LL + second;
    utc_seconds = local_like - offset_seconds;
    if (date || time) {
        const int64_t local_seconds = utc_seconds + 8 * 3600LL;
        const int64_t local_day = local_seconds >= 0 ? local_seconds / 86400LL : (local_seconds - 86399) / 86400LL;
        const int64_t in_day = local_seconds - local_day * 86400LL;
        if (date) {
            // The ordinal is Unix based; gmtime_r provides a bounded calendar conversion.
            const time_t stamp = static_cast<time_t>(local_day * 86400LL);
            tm parts{};
            if (!gmtime_r(&stamp, &parts) || std::strftime(date, 11, "%Y-%m-%d", &parts) == 0) return false;
        }
        if (time) {
            const int count = std::snprintf(time, 9, "%02lld:%02lld:%02lld",
                static_cast<long long>(in_day / 3600), static_cast<long long>((in_day / 60) % 60),
                static_cast<long long>(in_day % 60));
            if (count != 8) return false;
        }
    }
    return true;
}

bool json_all_day_flag(const cJSON *object) {
    for (const char *key : {"isAllDay", "is_all_day", "allDay", "all_day"}) {
        const cJSON *value = cJSON_GetObjectItemCaseSensitive(object, key);
        if (cJSON_IsTrue(value) || (cJSON_IsNumber(value) && value->valuedouble == 1)) return true;
    }
    return false;
}

bool task_is_all_day(const cJSON *task, const cJSON *outer) {
    const cJSON *task_due = cJSON_GetObjectItemCaseSensitive(task, "due");
    const cJSON *outer_due = cJSON_GetObjectItemCaseSensitive(outer, "due");
    return json_all_day_flag(task) || json_all_day_flag(task_due) ||
        json_all_day_flag(outer) || json_all_day_flag(outer_due);
}

bool parse_due_value(const cJSON *task, const cJSON *outer, const char *today,
                     char due_date[11], char due_time[9]) {
    due_date[0] = due_time[0] = '\0';
    const cJSON *due = cJSON_GetObjectItemCaseSensitive(task, "due");
    const bool all_day = task_is_all_day(task, outer);
    char raw[80]{};
    const cJSON *value = object_member(task, "dueDate", "due_date");
    if (!cJSON_IsString(value) || !value->valuestring) value = object_member(due, "datetime", "date");
    if (cJSON_IsString(value) && value->valuestring && component::copy_bounded_text(value->valuestring, raw)) {
        if (std::strlen(raw) > 10) {
            int64_t ignored = 0;
            if (!parse_iso_timestamp(raw, true, ignored, due_date, due_time)) return false;
        } else {
            std::memcpy(due_date, raw, 11);
            if (!valid_date(due_date)) return false;
            char separate_time[16]{};
            if (!all_day && (copy_json_string(task, "dueTime", "due_time", nullptr, separate_time, sizeof(separate_time)) ||
                copy_json_string(due, "time", nullptr, nullptr, separate_time, sizeof(separate_time)))) {
                const size_t length = std::strlen(separate_time);
                if (length == 5) { separate_time[5] = ':'; separate_time[6] = '0'; separate_time[7] = '0'; separate_time[8] = '\0'; }
                if (valid_time(separate_time)) (void)copy_text_bounded(separate_time, due_time, 9);
            }
        }
        if (all_day) due_time[0] = '\0';
        return true;
    }
    if (!all_day && copy_json_string(task, "dueTime", "due_time", nullptr, raw, sizeof(raw)) && valid_time(raw)) {
        (void)copy_text_bounded(today, due_date, 11);
        const size_t length = std::strlen(raw);
        if (length == 5) { raw[5] = ':'; raw[6] = '0'; raw[7] = '0'; raw[8] = '\0'; }
        (void)copy_text_bounded(raw, due_time, 9);
        return true;
    }
    return false;
}

bool json_bool_or_completed(const cJSON *task) {
    const cJSON *value = object_member(task, "isCompleted", "is_completed", "completed");
    if (!value) value = cJSON_GetObjectItemCaseSensitive(task, "done");
    if (cJSON_IsTrue(value)) return true;
    const cJSON *status = cJSON_GetObjectItemCaseSensitive(task, "status");
    if (cJSON_IsNumber(status)) return status->valuedouble == 2;
    if (cJSON_IsString(status) && status->valuestring) {
        const char *s = status->valuestring;
        return std::strcmp(s, "completed") == 0 || std::strcmp(s, "complete") == 0 ||
            std::strcmp(s, "done") == 0 || std::strcmp(s, "closed") == 0;
    }
    return false;
}

bool provider_task_digest(const char *provider, const char *external_id, uint8_t digest[PROVIDER_ID_BYTES],
                          char stable_id[33]) {
    if (!provider || !external_id || !*external_id || std::strlen(external_id) > 180) return false;
    const char *prefix = std::strcmp(provider, "todoist") == 0 ? "todoist:" :
        std::strcmp(provider, "dida365") == 0 ? "dida365:" :
        std::strcmp(provider, "manual_http") == 0 ? "manual_http:" : nullptr;
    const char *id_prefix = std::strcmp(provider, "todoist") == 0 ? "td-" :
        std::strcmp(provider, "dida365") == 0 ? "dd-" :
        std::strcmp(provider, "manual_http") == 0 ? "mh-" : nullptr;
    if (!prefix || !id_prefix) return false;
    uint8_t hash[32]{};
    mbedtls_sha256_context context;
    mbedtls_sha256_init(&context);
    bool valid = mbedtls_sha256_starts(&context, 0) == 0 &&
        mbedtls_sha256_update(&context, reinterpret_cast<const unsigned char *>(prefix), std::strlen(prefix)) == 0 &&
        mbedtls_sha256_update(&context, reinterpret_cast<const unsigned char *>(external_id), std::strlen(external_id)) == 0 &&
        mbedtls_sha256_finish(&context, hash) == 0;
    mbedtls_sha256_free(&context);
    if (valid) {
        std::memcpy(digest, hash, PROVIDER_ID_BYTES);
        std::memcpy(stable_id, id_prefix, 3);
        static constexpr char HEX[] = "0123456789abcdef";
        for (size_t i = 0; i < PROVIDER_ID_BYTES; ++i) {
            stable_id[3 + i * 2] = HEX[hash[i] >> 4];
            stable_id[4 + i * 2] = HEX[hash[i] & 0x0f];
        }
        stable_id[27] = '\0';
    }
    mbedtls_platform_zeroize(hash, sizeof(hash));
    return valid;
}

bool task_title(const cJSON *task, char title[AGENDA_TODAY_TITLE_MAX_BYTES + 1]) {
    const cJSON *value = nullptr;
    for (const char *key : {"title", "content", "name", "text"}) {
        const cJSON *candidate = cJSON_GetObjectItemCaseSensitive(task, key);
        if (cJSON_IsString(candidate) && candidate->valuestring && candidate->valuestring[0]) {
            value = candidate;
            break;
        }
    }
    if (!cJSON_IsString(value) || !value->valuestring) return false;
    const unsigned char *input = reinterpret_cast<const unsigned char *>(value->valuestring);
    size_t used = 0;
    bool have_text = false;
    bool pending_space = false;
    while (*input) {
        if (*input < 0x20 || *input == 0x7f || *input == '\r' || *input == '\n' || *input == '\t') {
            pending_space = have_text;
            ++input;
            continue;
        }
        size_t bytes = (*input & 0x80) == 0 ? 1 : (*input & 0xe0) == 0xc0 ? 2 : (*input & 0xf0) == 0xe0 ? 3 : (*input & 0xf8) == 0xf0 ? 4 : 1;
        if (pending_space) {
            if (used >= AGENDA_TODAY_TITLE_MAX_BYTES) break;
            title[used++] = ' ';
            pending_space = false;
        }
        if (used + bytes > AGENDA_TODAY_TITLE_MAX_BYTES) break;
        for (size_t i = 0; i < bytes && input[i]; ++i) title[used++] = static_cast<char>(input[i]);
        input += bytes;
        have_text = true;
    }
    while (used && title[used - 1] == ' ') --used;
    title[used] = '\0';
    return used > 0;
}

struct ProviderAccumulator {
    network::Buffer<ProviderIndexEntry, PROVIDER_TASKS_MAX> index;
    AgendaTodaySnapshot &snapshot;
    size_t count = 0;
    char date[11]{};
    int now_seconds = 0;
    bool valid = false;
    bool ids_only = false;

    ProviderAccumulator(const char *today, AgendaTodaySnapshot &target, bool collect_ids_only = false)
        : snapshot(target), ids_only(collect_ids_only) {
        valid = index && valid_date(today) && component::copy_bounded_text(today, date);
        reset();
    }

    void reset() {
        count = 0;
        now_seconds = 0;
        if (index) std::memset(index.get(), 0, sizeof(ProviderIndexEntry) * PROVIDER_TASKS_MAX);
        std::memset(&snapshot, 0, sizeof(snapshot));
        snapshot.valid = valid;
        snapshot.synchronized = valid;
        if (valid) (void)component::copy_bounded_text(date, snapshot.date);
        time_t utc{}; int32_t micros = 0; tm local{};
        if (time_service_get_utc(utc, micros) && time_service_to_local(utc, AGENDA_TIME_ZONE, local) == ESP_OK)
            now_seconds = local.tm_hour * 3600 + local.tm_min * 60 + local.tm_sec;
    }

    static bool before(const AgendaSnapshotItem &left, const AgendaSnapshotItem &right) {
        if (left.completed != right.completed) return left.completed < right.completed;
        if (left.overdue != right.overdue) return left.overdue > right.overdue;
        const bool left_timed = left.due_time[0] != '\0';
        const bool right_timed = right.due_time[0] != '\0';
        if (left_timed != right_timed) return left_timed;
        if (left_timed) return std::strcmp(left.due_time, right.due_time) < 0;
        return std::strcmp(left.title, right.title) < 0;
    }

    void sort_visible() {
        for (size_t i = 1; i < snapshot.item_count; ++i) {
            const AgendaSnapshotItem value = snapshot.items[i];
            size_t target = i;
            while (target && before(value, snapshot.items[target - 1])) {
                snapshot.items[target] = snapshot.items[target - 1];
                --target;
            }
            snapshot.items[target] = value;
        }
    }

    bool add(const char *provider, const cJSON *raw, bool completed_from_today, bool active_source) {
        if (!valid || !cJSON_IsObject(raw)) return false;
        const cJSON *task = cJSON_GetObjectItemCaseSensitive(raw, "task");
        if (!cJSON_IsObject(task)) task = raw;
        char external_id[181]{};
        if (!copy_json_identifier(object_member(task, "id", "taskId", "task_id"), external_id, sizeof(external_id))) {
            return true; // Provider occasionally includes non-task records in an envelope.
        }
        char stable_id[33]{};
        uint8_t digest[PROVIDER_ID_BYTES]{};
        if (!provider_task_digest(provider, external_id, digest, stable_id)) return false;
        if (ids_only) {
            size_t id_slot = 0;
            while (id_slot < count && std::memcmp(index[id_slot].digest, digest, sizeof(digest)) != 0) ++id_slot;
            if (id_slot == count) {
                if (count >= PROVIDER_TASKS_MAX) return false;
                auto &entry = index[count++];
                std::memcpy(entry.digest, digest, sizeof(digest));
                entry.used = 1;
                entry.reserved = active_source ? 1 : 0;
            } else if (active_source) {
                index[id_slot].reserved = 1;
            }
        }
        AgendaSnapshotItem item{};
        (void)component::copy_bounded_text(stable_id, item.id);
        bool has_due = parse_due_value(task, raw, date, item.due_date, item.due_time);
        if (!has_due) {
            const cJSON *outer_due = cJSON_GetObjectItemCaseSensitive(raw, "dueDate");
            if (task != raw && cJSON_IsString(outer_due) && outer_due->valuestring) {
                int64_t ignored = 0;
                if (parse_iso_timestamp(outer_due->valuestring, true, ignored, item.due_date, item.due_time)) {
                    if (task_is_all_day(task, raw)) item.due_time[0] = '\0';
                    has_due = true;
                }
            }
        }
        const cJSON *completion_value = object_member(raw, "completedAt", "completed_at", "completedTime");
        if (!completion_value) completion_value = object_member(task, "completedAt", "completed_at", "completedTime");
        int64_t completed_utc = 0;
        char completed_local_date[11]{};
        if (cJSON_IsString(completion_value) && completion_value->valuestring) {
            int64_t parsed = 0;
            if (parse_iso_timestamp(completion_value->valuestring, true, parsed, completed_local_date)) completed_utc = parsed;
        } else if (cJSON_IsNumber(completion_value) && completion_value->valuedouble > 0 && completion_value->valuedouble <= 4102444800.0) {
            completed_utc = static_cast<int64_t>(completion_value->valuedouble);
            const time_t local_stamp = static_cast<time_t>(completed_utc + 8 * 3600LL);
            tm local{};
            if (gmtime_r(&local_stamp, &local)) (void)std::strftime(completed_local_date, sizeof(completed_local_date), "%Y-%m-%d", &local);
        }
        bool completed = ids_only ? !active_source : (completed_from_today || json_bool_or_completed(task));
        if (completed && completed_local_date[0] && std::strcmp(completed_local_date, date) != 0) {
            return true;
        }
        if (completed_from_today && !has_due && completed_utc <= 0) {
            return true;
        }
        if (!has_due && completed_from_today) (void)component::copy_bounded_text(date, item.due_date);
        if (!task_title(task, item.title)) return true;
        if (!has_due && !completed_from_today) {
            return true;
        }
        if (!valid_date(item.due_date)) {
            return true;
        }
        if (!completed) {
            if (std::strcmp(item.due_date, date) > 0) return true;
            if (day_ordinal(date) - day_ordinal(item.due_date) > 7) return true;
        }
        item.completed = completed ? 1 : 0;
        item.completed_at_utc = completed_utc;
        const cJSON *priority = cJSON_GetObjectItemCaseSensitive(task, "priority");
        if (!priority) priority = cJSON_GetObjectItemCaseSensitive(task, "importance");
        item.highest_priority = cJSON_IsNumber(priority) && priority->valuedouble >= 4 ? 1 : 0;
        item.overdue = !completed && (std::strcmp(item.due_date, date) < 0);
        if (!completed && std::strcmp(item.due_date, date) == 0 && item.due_time[0]) {
            int due_seconds = 0;
            if (parse_due_time_seconds(item.due_time, due_seconds) && due_seconds < now_seconds) item.overdue = 1;
        }

        size_t slot = 0;
        while (slot < count && std::memcmp(index[slot].digest, digest, sizeof(digest)) != 0) ++slot;
        bool replace = false;
        if (ids_only) {
            if (slot < count && index[slot].reserved && !active_source) return true;
            if (slot < count && active_source && item.overdue && !index[slot].overdue) {
                index[slot].overdue = 1;
                ++snapshot.overdue_count;
            }
            replace = slot < count;
        } else if (slot == count) {
            if (count >= PROVIDER_TASKS_MAX) return false;
            auto &entry = index[count++];
            std::memcpy(entry.digest, digest, sizeof(digest));
            entry.used = 1;
            entry.completed = item.completed;
            entry.overdue = item.overdue;
            entry.reserved = active_source ? 1 : 0;
            ++snapshot.total_count;
            if (item.completed) ++snapshot.completed_count;
            else { ++snapshot.pending_count; if (item.overdue) ++snapshot.overdue_count; }
            replace = true;
        } else {
            auto &entry = index[slot];
            const bool previously_active = entry.reserved != 0;
            if (previously_active && !active_source) return true;
            const bool was_completed = entry.completed != 0;
            const bool was_overdue = entry.overdue != 0;
            if (was_completed != (item.completed != 0)) {
                if (was_completed) { --snapshot.completed_count; ++snapshot.pending_count; }
                else { --snapshot.pending_count; ++snapshot.completed_count; }
            }
            if (!item.completed && was_overdue != (item.overdue != 0)) {
                if (item.overdue) ++snapshot.overdue_count; else --snapshot.overdue_count;
            } else if (was_completed && !item.completed && item.overdue) ++snapshot.overdue_count;
            else if (!was_completed && item.completed && was_overdue) --snapshot.overdue_count;
            entry.completed = item.completed;
            entry.overdue = item.overdue;
            if (active_source) entry.reserved = 1;
            replace = true;
        }
        if (replace) {
            for (size_t i = 0; i < snapshot.item_count; ++i) {
                if (std::strcmp(snapshot.items[i].id, stable_id) == 0) { snapshot.items[i] = item; sort_visible(); return true; }
            }
            if (snapshot.item_count < AGENDA_TODAY_MAX_ITEMS) snapshot.items[snapshot.item_count++] = item;
            else if (before(item, snapshot.items[snapshot.item_count - 1])) snapshot.items[snapshot.item_count - 1] = item;
            sort_visible();
        }
        return true;
    }

    void finish() {
        snapshot.overdue_count = std::min<uint16_t>(snapshot.overdue_count, snapshot.pending_count);
        snapshot.truncated = snapshot.total_count > snapshot.item_count;
        sort_visible();
    }
};

const char *apply_provider_daily_history_locked(AgendaSourceMode source, const char *date,
                                                const ProviderIndexEntry *observed,
                                                size_t observed_count, uint16_t &total_count,
                                                uint16_t &pending_count, uint16_t &completed_count) {
    if (!valid_date(date) || (observed_count && !observed) || observed_count > PROVIDER_TASKS_MAX)
        return "provider-response-invalid";
    if (!provider_daily_history) {
        provider_daily_history = static_cast<ProviderIndexEntry *>(heap_caps_calloc(
            PROVIDER_TASKS_MAX, sizeof(ProviderIndexEntry), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
        if (!provider_daily_history) return "no-memory";
    }
    if (provider_daily_history_date[0] && (provider_daily_history_source != source ||
        std::strcmp(provider_daily_history_date, date) != 0)) {
        reset_provider_daily_history_locked(false);
    }

    size_t latest_active_count = 0;
    if (!agenda::provider_history::apply_observation(provider_daily_history, provider_daily_history_count,
            observed, observed_count, PROVIDER_TASKS_MAX, latest_active_count)) return "provider-limit";
    if (!component::copy_bounded_text(date, provider_daily_history_date) ||
        provider_daily_history_count > UINT16_MAX || latest_active_count > provider_daily_history_count)
        return "provider-response-invalid";

    provider_daily_history_source = source;
    total_count = static_cast<uint16_t>(provider_daily_history_count);
    pending_count = static_cast<uint16_t>(latest_active_count);
    completed_count = static_cast<uint16_t>(provider_daily_history_count - latest_active_count);
    return completed_count <= total_count && pending_count <= total_count &&
        static_cast<uint32_t>(completed_count) + pending_count == total_count
        ? nullptr : "provider-response-invalid";
}

bool make_local_day_range(const char *date, unsigned days_before, char since[32], char until[32]) {
    if (!valid_date(date)) return false;
    const int64_t today = day_ordinal(date);
    const time_t start = static_cast<time_t>((today - static_cast<int64_t>(days_before)) * 86400LL - 8 * 3600LL);
    const time_t end = static_cast<time_t>((today + 1) * 86400LL - 8 * 3600LL - 1);
    tm start_tm{}, end_tm{};
    if (!gmtime_r(&start, &start_tm) || !gmtime_r(&end, &end_tm)) return false;
    return std::strftime(since, 32, "%Y-%m-%dT%H:%M:%SZ", &start_tm) != 0 &&
        std::strftime(until, 32, "%Y-%m-%dT%H:%M:%SZ", &end_tm) != 0;
}

const cJSON *provider_records(const cJSON *root) {
    if (cJSON_IsArray(root)) return root;
    if (!cJSON_IsObject(root)) return nullptr;
    for (const char *key : {"results", "tasks", "items", "data"}) {
        const cJSON *value = cJSON_GetObjectItemCaseSensitive(root, key);
        if (cJSON_IsArray(value)) return value;
        if (cJSON_IsObject(value)) { const cJSON *nested = provider_records(value); if (nested) return nested; }
    }
    return nullptr;
}

bool provider_next_cursor(const cJSON *root, char cursor[512]) {
    cursor[0] = '\0';
    const cJSON *value = object_member(root, "next_cursor", "nextCursor", "cursor");
    if (!cJSON_IsString(value) || !value->valuestring || !*value->valuestring) return true;
    return copy_text_bounded(value->valuestring, cursor, 512);
}

struct TodoistEnvelopeSpans {
    const char *input;
    agenda_json_stream::ValueSpan collections[4]{};
    bool has_collection[4]{};
    bool nested_collection[4]{};
    agenda_json_stream::ValueSpan root_array{};
    bool has_root_array = false;
    agenda_json_stream::ValueSpan cursors[3]{};
    bool has_cursor[3]{};
};

bool todoist_envelope_value(void *context, const agenda_json_stream::ValueSpan &span) {
    auto *capture = static_cast<TodoistEnvelopeSpans *>(context);
    if (span.depth == 0 && span.kind == agenda_json_stream::ValueKind::array) {
        capture->root_array = span;
        capture->has_root_array = true;
    }
    if (span.depth != 1 || !span.key_length) return true;
    const char *key = capture->input + span.key_begin;
    static const char *const collection_keys[] = {"results", "tasks", "items", "data"};
    for (size_t i = 0; i < 4; ++i) {
        if (span.key_length == std::strlen(collection_keys[i]) &&
            std::memcmp(key, collection_keys[i], span.key_length) == 0) {
            if (span.kind == agenda_json_stream::ValueKind::array && !capture->has_collection[i]) {
                capture->collections[i] = span;
                capture->has_collection[i] = true;
            } else if (span.kind == agenda_json_stream::ValueKind::object) {
                capture->nested_collection[i] = true;
            }
        }
    }
    static const char *const cursor_keys[] = {"next_cursor", "nextCursor", "cursor"};
    for (size_t i = 0; i < 3; ++i) {
        if (!capture->has_cursor[i] && span.key_length == std::strlen(cursor_keys[i]) &&
            std::memcmp(key, cursor_keys[i], span.key_length) == 0) {
            capture->cursors[i] = span;
            capture->has_cursor[i] = true;
        }
    }
    return true;
}

bool todoist_cursor_from_span(const char *input, const agenda_json_stream::ValueSpan *span, char cursor[512]) {
    cursor[0] = '\0';
    if (!span) return true;
    // Escaped UTF-8 can expand to six bytes per decoded character. Keep this
    // metadata parse small and bounded independently of task-array size.
    const size_t length = span->end - span->begin;
    if (!length || length > 3074) return false;
    cJSON *value = cJSON_ParseWithLength(input + span->begin, length);
    if (!value) return false;
    bool valid = true;
    if (cJSON_IsString(value) && value->valuestring && *value->valuestring)
        valid = copy_text_bounded(value->valuestring, cursor, 512);
    cJSON_Delete(value);
    return valid;
}

struct TodoistTaskStream {
    const char *input;
    ProviderAccumulator *accumulator;
    bool completed_from_today;
    bool active_source;
    bool invalid_response = false;
    bool over_limit = false;
    size_t task_count = 0;
};

bool todoist_stream_task_value(void *context, const agenda_json_stream::ValueSpan &span) {
    auto *stream = static_cast<TodoistTaskStream *>(context);
    if (span.depth == 1 && !span.key_length && span.kind != agenda_json_stream::ValueKind::object) {
        stream->invalid_response = true;
        return false;
    }
    return true;
}

bool todoist_stream_task_object(void *context, const agenda_json_stream::ObjectSpan &span) {
    auto *stream = static_cast<TodoistTaskStream *>(context);
    if (span.depth != 2) return true;
    cJSON *task = cJSON_ParseWithLength(stream->input + span.begin, span.end - span.begin);
    if (!task) {
        stream->invalid_response = true;
        return false;
    }
    const bool accepted = stream->accumulator->add("todoist", task,
        stream->completed_from_today, stream->active_source);
    cJSON_Delete(task);
    if (!accepted) {
        stream->over_limit = true;
        return false;
    }
    ++stream->task_count;
    return true;
}

network::JobResult append_todoist_pages(const char *path, const char *base_query,
                                        const char *token, bool completed_from_today, bool active_source,
                                        int64_t deadline_us, ProviderAccumulator &accumulator) {
    TodoistSensitiveBuffer<PROVIDER_RESPONSE_BYTES> response;
    network::Buffer<char, 2560> page_scratch;
    if (!response || !page_scratch) return {"no-memory", false};
    char cursor[512]{};
    char *encoded_cursor = page_scratch.get();
    char *url = page_scratch.get() + 1536;
    AuthorizationScratch authorization{};
    const int auth_length = std::snprintf(authorization.value, sizeof(authorization.value), "Bearer %s", token ? token : "");
    if (auth_length <= 7 || static_cast<size_t>(auth_length) >= sizeof(authorization.value))
        return {"provider-credential-invalid", false};
    for (size_t page = 0; page < PROVIDER_MAX_PAGES; ++page) {
        encoded_cursor[0] = '\0';
        size_t encoded_used = 0;
        if (cursor[0] && !append_form_encoded(cursor, encoded_cursor, 1536, encoded_used))
            return {"provider-cursor-invalid", false};
        const int n = std::snprintf(url, 1024, "https://api.todoist.com/api/v1%s?%s%s%s", path,
            base_query, cursor[0] ? "&cursor=" : "", cursor[0] ? encoded_cursor : "");
        if (n <= 0 || n >= 1024) return {"url-too-long", false};
        size_t response_length = 0; int status = 0;
        const esp_err_t http = perform_agenda_http(url, HTTP_METHOD_GET, "Authorization", authorization.value, nullptr, nullptr,
            deadline_us, response.get(), PROVIDER_RESPONSE_BYTES, response_length, status);
        if (http != ESP_OK) {
            ESP_LOGW(TAG, "Todoist request transport failed: endpoint=%s err=%s http_status=%d response_bytes=%u",
                     path, esp_err_to_name(http), status, static_cast<unsigned>(response_length));
            if (http == ESP_ERR_INVALID_SIZE) return {"provider-response-too-large", false};
            return {"provider-network-failed", true};
        }
        if (status == 401 || status == 403) {
            ESP_LOGW(TAG, "Todoist request rejected credentials: endpoint=%s http_status=%d", path, status);
            return {"reauthorize", false};
        }
        if (status == 429) {
            ESP_LOGW(TAG, "Todoist request rate limited: endpoint=%s", path);
            return {"provider-rate-limited", true};
        }
        if (status != 200 || !response_length) {
            ESP_LOGW(TAG, "Todoist request unexpected response: endpoint=%s http_status=%d response_bytes=%u",
                     path, status, static_cast<unsigned>(response_length));
            return {"provider-unavailable", status >= 500};
        }
        TodoistEnvelopeSpans envelope{};
        envelope.input = response.get();
        agenda_json_stream::Scanner envelope_scanner(response.get(), response_length, nullptr, nullptr,
            todoist_envelope_value, &envelope);
        if (!envelope_scanner.scan()) return {"provider-response-invalid", false};

        const agenda_json_stream::ValueSpan *records_span = envelope.has_root_array ? &envelope.root_array : nullptr;
        size_t collection_index = 4;
        if (!records_span) {
            for (size_t i = 0; i < 4; ++i) {
                if (envelope.nested_collection[i] && (collection_index == 4 || i < collection_index))
                    collection_index = i;
                if (envelope.has_collection[i] && collection_index == 4) {
                    records_span = &envelope.collections[i];
                    collection_index = i;
                    break;
                }
            }
            if (collection_index < 4 && envelope.nested_collection[collection_index]) records_span = nullptr;
        }
        if (!records_span) {
            // Preserve the older nested-envelope compatibility path. The normal
            // Todoist REST shape is streamed one record at a time above.
            ESP_LOGW(TAG, "Todoist response uses nested compatibility parser: endpoint=%s bytes=%u",
                path, static_cast<unsigned>(response_length));
            cJSON *root = cJSON_ParseWithLength(response.get(), response_length);
            if (!root) return {"provider-response-invalid", false};
            const cJSON *records = provider_records(root);
            if (!records) { cJSON_Delete(root); return {"provider-response-invalid", false}; }
            for (const cJSON *task = records->child; task; task = task->next) {
                if (!accumulator.add("todoist", task, completed_from_today, active_source)) {
                    cJSON_Delete(root); return {"provider-limit", false};
                }
            }
            char next[512]{};
            const bool cursor_valid = provider_next_cursor(root, next);
            cJSON_Delete(root);
            if (!cursor_valid) return {"provider-cursor-invalid", false};
            if (!next[0]) return {};
            std::memcpy(cursor, next, sizeof(cursor));
            continue;
        }

        const agenda_json_stream::ValueSpan *cursor_span = nullptr;
        for (size_t i = 0; i < 3; ++i) {
            if (envelope.has_cursor[i]) { cursor_span = &envelope.cursors[i]; break; }
        }
        char next[512]{};
        if (!todoist_cursor_from_span(response.get(), cursor_span, next)) return {"provider-cursor-invalid", false};
        const char *records_json = response.get() + records_span->begin;
        TodoistTaskStream task_stream{records_json, &accumulator, completed_from_today, active_source};
        agenda_json_stream::Result parse_result{};
        agenda_json_stream::Scanner records_scanner(records_json, records_span->end - records_span->begin,
            todoist_stream_task_object, &task_stream, todoist_stream_task_value, &task_stream);
        if (!records_scanner.scan(&parse_result)) {
            if (task_stream.over_limit) return {"provider-limit", false};
            if (task_stream.invalid_response) return {"provider-response-invalid", false};
            return {"provider-response-invalid", false};
        }
        ESP_LOGI(TAG, "Todoist page parsed: endpoint=%s bytes=%u tasks=%u parser=stream depth=%u",
            path, static_cast<unsigned>(response_length), static_cast<unsigned>(task_stream.task_count),
            static_cast<unsigned>(parse_result.maximum_depth));
        if (!next[0]) return {};
        std::memcpy(cursor, next, sizeof(cursor));
    }
    return {"provider-page-limit", false};
}

network::JobResult fetch_todoist_direct(const char *token, const char *date, int64_t deadline_us,
                                        ProviderAccumulator &accumulator) {
    AgendaTodaySnapshot &snapshot = accumulator.snapshot;
    if (!accumulator.valid) return {"no-memory", false};
    char since[32]{}, until[32]{};
    if (!make_local_day_range(date, 0, since, until)) return {"invalid-date", false};
    char encoded_since[96]{}, encoded_until[96]{};
    size_t since_used = 0, until_used = 0;
    if (!append_form_encoded(since, encoded_since, sizeof(encoded_since), since_used) ||
        !append_form_encoded(until, encoded_until, sizeof(encoded_until), until_used)) return {"provider-query-invalid", false};
    char completed_query[256]{};
    std::snprintf(completed_query, sizeof(completed_query), "since=%s&until=%s&limit=100", encoded_since, encoded_until);
    network::JobResult result = append_todoist_pages("/tasks/completed/by_due_date", completed_query,
        token, true, false, deadline_us, accumulator);
    if (result.error[0]) return result;
    result = append_todoist_pages("/tasks/filter", "query=today%20%7C%20overdue&limit=100",
        token, false, true, deadline_us, accumulator);
    if (result.error[0]) return result;
    accumulator.finish();
    ESP_LOGI(TAG, "Todoist snapshot normalized: total=%u visible=%u pending=%u completed=%u overdue=%u",
             snapshot.total_count, snapshot.item_count, snapshot.pending_count,
             snapshot.completed_count, snapshot.overdue_count);
    return {};
}

struct DidaMcpSession {
    const char *token = nullptr;
    char session_id[129]{};
    char protocol_version[33] = "2025-03-26";
    uint32_t next_id = 1;
    int64_t deadline_us = 0;
    bool initialized = false;
};

struct DidaTaskStreamTarget {
    const char *input = nullptr;
    ProviderAccumulator *accumulator = nullptr;
    bool completed_from_today = false;
    bool active_source = false;
    bool consumed = false;
    bool over_limit = false;
    bool invalid_task = false;
    size_t task_count = 0;
};

bool dida_stream_task_object(void *context, const agenda_dida_stream::Span &span) {
    auto *target = static_cast<DidaTaskStreamTarget *>(context);
    cJSON *task = cJSON_ParseWithLength(target->input + span.begin, span.end - span.begin);
    if (!task) {
        target->invalid_task = true;
        return false;
    }
    const bool accepted = target->accumulator->add("dida365", task,
        target->completed_from_today, target->active_source);
    cJSON_Delete(task);
    if (!accepted) {
        target->over_limit = true;
        return false;
    }
    ++target->task_count;
    return true;
}

bool dida_stream_structured_content(const char *body, size_t length, DidaTaskStreamTarget &target,
                                   network::JobResult &outcome) {
    size_t first = 0;
    while (first < length && std::isspace(static_cast<unsigned char>(body[first]))) ++first;
    if (first >= length || body[first] != '{') return false;
    agenda_dida_stream::Envelope envelope{};
    if (!agenda_dida_stream::scan_envelope(body + first, length - first, envelope) ||
        !envelope.has_result || envelope.has_error) return false;
    agenda_dida_stream::Span result{
        first + envelope.result.begin, first + envelope.result.end, envelope.result.present};
    agenda_dida_stream::Span is_error{};
    if (agenda_dida_stream::find_member(body, result, "isError", is_error) &&
        body[is_error.begin] == 't') {
        target.consumed = true;
        outcome = {"mcp-tool-failed", false};
        return true;
    }
    agenda_dida_stream::Span structured{};
    if (!agenda_dida_stream::find_member(body, result, "structuredContent", structured)) return false;

    target.consumed = true;
    target.input = body;
    agenda_dida_stream::Span records{};
    if (!agenda_dida_stream::find_records(body, structured, records)) {
        target.consumed = false;
        return false;
    }
    size_t task_count = 0;
    if (!agenda_dida_stream::for_each_task(body, records, dida_stream_task_object, &target, task_count)) {
        outcome = target.over_limit ? network::JobResult{"provider-limit", false}
            : target.invalid_task ? network::JobResult{"provider-response-invalid", false}
                                 : network::JobResult{"provider-response-invalid", false};
        return true;
    }
    target.task_count = task_count;
    ESP_LOGI(TAG, "Dida MCP task result parsed: parser=stream source=structuredContent bytes=%u tasks=%u",
        static_cast<unsigned>(length), static_cast<unsigned>(task_count));
    outcome = {};
    return true;
}

cJSON *mcp_sse_response(const char *body, size_t length, uint32_t expected_id) {
    cJSON *fallback = nullptr;
    size_t offset = 0;
    while (offset < length) {
        size_t block_end = offset;
        while (block_end < length && !(body[block_end] == '\n' &&
            (block_end + 1 >= length || body[block_end + 1] == '\n' || body[block_end + 1] == '\r'))) ++block_end;
        size_t line = offset;
        while (line < block_end) {
            size_t line_end = line;
            while (line_end < block_end && body[line_end] != '\n' && body[line_end] != '\r') ++line_end;
            if (line_end - line > 5 && std::memcmp(body + line, "data:", 5) == 0) {
                size_t data_start = line + 5;
                while (data_start < line_end && body[data_start] == ' ') ++data_start;
                cJSON *candidate = cJSON_ParseWithLength(body + data_start, line_end - data_start);
                if (candidate) {
                    const cJSON *id = cJSON_GetObjectItemCaseSensitive(candidate, "id");
                    const cJSON *result = cJSON_GetObjectItemCaseSensitive(candidate, "result");
                    const cJSON *error = cJSON_GetObjectItemCaseSensitive(candidate, "error");
                    char expected_text[16]{};
                    std::snprintf(expected_text, sizeof(expected_text), "%" PRIu32, expected_id);
                    const bool id_matches = (cJSON_IsNumber(id) && id->valuedouble == expected_id) ||
                        (cJSON_IsString(id) && id->valuestring && std::strcmp(id->valuestring, expected_text) == 0);
                    if (id_matches && (result || error)) {
                        cJSON_Delete(fallback);
                        return candidate;
                    }
                    if (result || error) {
                        cJSON_Delete(fallback);
                        fallback = candidate;
                    } else {
                        cJSON_Delete(candidate);
                    }
                }
            }
            line = line_end + 1;
        }
        offset = block_end + 1;
        while (offset < length && (body[offset] == '\r' || body[offset] == '\n')) ++offset;
    }
    return fallback;
}

network::JobResult dida_parse_tools_catalog_response(const char *body, size_t length,
                                                    cJSON **result_out);

template<size_t ResponseCapacity>
network::JobResult dida_mcp_send_with_capacity(DidaMcpSession &session, const char *method,
                                               cJSON **params_io, bool notification,
                                               cJSON **result_out,
                                               DidaTaskStreamTarget *task_target = nullptr) {
    int status = 0;
    size_t response_length = 0;
    if (result_out) *result_out = nullptr;
    if (!session.token || !method || session.deadline_us <= esp_timer_get_time()) return {"provider-timeout", true};
    cJSON *request = cJSON_CreateObject();
    if (!request) return {"no-memory", false};
    bool ok = cJSON_AddStringToObject(request, "jsonrpc", "2.0") != nullptr;
    const uint32_t request_id = session.next_id++;
    if (session.next_id == 0) session.next_id = 1;
    if (ok && !notification) ok = cJSON_AddNumberToObject(request, "id", request_id) != nullptr;
    if (ok) ok = cJSON_AddStringToObject(request, "method", method) != nullptr;
    if (ok && params_io && *params_io) {
        if (cJSON_AddItemToObject(request, "params", *params_io)) *params_io = nullptr;
        else ok = false;
    }
    if (!ok) {
        cJSON_Delete(request);
        return {"no-memory", false};
    }
    // cJSON documents that preallocated printing may need five bytes beyond
    // the rendered text. Keep the existing 2 KiB wire limit after printing.
    network::Buffer<char, 2053> body;
    if (!body) {
        cJSON_Delete(request);
        return {"no-memory", false};
    }
    bool printed_preallocated = cJSON_PrintPreallocated(request, body.get(), 2053, false);
    char *printed_fallback = nullptr;
    if (!printed_preallocated) printed_fallback = cJSON_PrintUnformatted(request);
    cJSON_Delete(request);
    if (!printed_preallocated && !printed_fallback) return {"no-memory", false};
    const size_t printed_length = std::strlen(printed_preallocated ? body.get() : printed_fallback);
    if (printed_length >= 2048) {
        cJSON_free(printed_fallback);
        return {"mcp-request-too-large", false};
    }
    if (!printed_preallocated) {
        std::memcpy(body.get(), printed_fallback, printed_length + 1);
        cJSON_free(printed_fallback);
    }
    AuthorizationScratch authorization{};
    const int auth_length = std::snprintf(authorization.value, sizeof(authorization.value), "Bearer %s", session.token);
    if (auth_length <= 7 || static_cast<size_t>(auth_length) >= sizeof(authorization.value)) return {"provider-credential-invalid", false};
    char captured_session[sizeof(session.session_id)]{};
    TodoistSensitiveBuffer<ResponseCapacity> response;
    if (!response) return {"no-memory", false};
    int64_t declared_response_length = -1;
    const char *version_name = session.initialized ? "MCP-Protocol-Version" : nullptr;
    const char *version_value = session.initialized ? session.protocol_version : nullptr;
    const char *session_name = session.session_id[0] ? "Mcp-Session-Id" : nullptr;
    const char *session_value = session.session_id[0] ? session.session_id : nullptr;
    const esp_err_t http = perform_agenda_http("https://mcp.dida365.com", HTTP_METHOD_POST,
        "Authorization", authorization.value, "application/json", body.get(), session.deadline_us,
        response.get(), ResponseCapacity, response_length, status,
        "application/json, text/event-stream", version_name, version_value, session_name, session_value,
        "Mcp-Session-Id", captured_session, sizeof(captured_session), &declared_response_length);
    if (http != ESP_OK) {
        ESP_LOGW(TAG, "Dida MCP %s transport failed: err=%s http_status=%d response_bytes=%u declared_bytes=%" PRId64,
                 method, esp_err_to_name(http), status, static_cast<unsigned>(response_length), declared_response_length);
        if (http == ESP_ERR_TIMEOUT) return {"provider-timeout", true};
        if (http == ESP_ERR_INVALID_SIZE) return {"provider-response-too-large", false};
        return {"provider-network-failed", true};
    }
    if (captured_session[0]) (void)component::copy_bounded_text(captured_session, session.session_id);
    if (status == 401 || status == 403) return {"reauthorize", false};
    if (status == 429) return {"provider-rate-limited", true};
    if (notification && (status == 202 || status == 204 || status == 200)) return {};
    if (status != 200 || !response_length) {
        ESP_LOGW(TAG, "Dida MCP %s unexpected HTTP response: status=%d response_bytes=%u",
                 method, status, static_cast<unsigned>(response_length));
        return {"provider-unavailable", status >= 500};
    }
    if (std::strcmp(method, "tools/list") == 0) {
        const network::JobResult parsed = dida_parse_tools_catalog_response(response.get(), response_length, result_out);
        if (parsed.error[0])
            ESP_LOGW(TAG, "Dida MCP tools/list selective parse failed: result=%s response_bytes=%u",
                     parsed.error, static_cast<unsigned>(response_length));
        return parsed;
    }
    size_t first = 0;
    while (first < response_length && std::isspace(static_cast<unsigned char>(response.get()[first]))) ++first;
    cJSON *envelope = nullptr;
    if (std::strcmp(method, "tools/call") == 0) {
        if (task_target) {
            network::JobResult stream_outcome{};
            if (dida_stream_structured_content(response.get(), response_length, *task_target, stream_outcome))
                return stream_outcome;
            ESP_LOGI(TAG, "Dida MCP task response using compatibility DOM parser: bytes=%u sse=%u",
                static_cast<unsigned>(response_length),
                first < response_length && response.get()[first] != '{');
        }
        envelope = first < response_length && response.get()[first] == '{'
            ? cJSON_ParseWithLength(response.get(), response_length)
            : mcp_sse_response(response.get(), response_length, request_id);
    } else {
        envelope = first < response_length && response.get()[first] == '{'
            ? cJSON_ParseWithLength(response.get(), response_length)
            : mcp_sse_response(response.get(), response_length, request_id);
    }
    if (!envelope) {
        ESP_LOGW(TAG, "Dida MCP %s response parse failed: response_bytes=%u sse=%d",
                 method, static_cast<unsigned>(response_length),
                 first < response_length && response.get()[first] != '{');
        return {"mcp-response-invalid", false};
    }
    const cJSON *id = cJSON_GetObjectItemCaseSensitive(envelope, "id");
    const cJSON *error = cJSON_GetObjectItemCaseSensitive(envelope, "error");
    cJSON *result = cJSON_GetObjectItemCaseSensitive(envelope, "result");
    if (!notification && (error || !result)) {
        ESP_LOGW(TAG, "Dida MCP %s rejected response: id_type=%d has_error=%d has_result=%d",
                 method, id ? id->type : 0, error != nullptr, result != nullptr);
        cJSON_Delete(envelope); return {"mcp-request-rejected", false};
    }
    if (result_out && result) {
        *result_out = cJSON_DetachItemViaPointer(envelope, result);
        if (!*result_out) {
            ESP_LOGE(TAG, "Dida MCP %s result ownership transfer failed", method);
            cJSON_Delete(envelope);
            return {"mcp-response-invalid", false};
        }
    }
    cJSON_Delete(envelope);
    return result_out && !*result_out ? network::JobResult{"no-memory", false} : network::JobResult{};
}

network::JobResult dida_mcp_send(DidaMcpSession &session, const char *method, cJSON **params_io,
                                 bool notification, cJSON **result_out,
                                 DidaTaskStreamTarget *task_target = nullptr) {
    if (method && std::strcmp(method, "tools/list") == 0)
        return dida_mcp_send_with_capacity<DIDA_TOOLS_RESPONSE_BYTES>(session, method, params_io,
            notification, result_out, task_target);
    return dida_mcp_send_with_capacity<PROVIDER_RESPONSE_BYTES>(session, method, params_io,
        notification, result_out, task_target);
}

network::JobResult dida_mcp_initialize(DidaMcpSession &session) {
    cJSON *params = cJSON_CreateObject();
    if (!params) return {"no-memory", false};
    cJSON_AddStringToObject(params, "protocolVersion", session.protocol_version);
    cJSON_AddItemToObject(params, "capabilities", cJSON_CreateObject());
    cJSON *client = cJSON_CreateObject();
    if (client) {
        cJSON_AddStringToObject(client, "name", "moshuiping-agenda-reader");
        cJSON_AddStringToObject(client, "version", "1.0.0");
        cJSON_AddItemToObject(params, "clientInfo", client);
    }
    cJSON *result = nullptr;
    network::JobResult outcome = dida_mcp_send(session, "initialize", &params, false, &result);
    cJSON_Delete(params);
    if (outcome.error[0]) { cJSON_Delete(result); return outcome; }
    const cJSON *version = cJSON_GetObjectItemCaseSensitive(result, "protocolVersion");
    if (!cJSON_IsString(version) || !version->valuestring ||
        !component::copy_bounded_text(version->valuestring, session.protocol_version)) {
        cJSON_Delete(result); return {"mcp-protocol-invalid", false};
    }
    cJSON_Delete(result);
    session.initialized = true;
    return dida_mcp_send(session, "notifications/initialized", nullptr, true, nullptr);
}

char dida_json_shape_type(const cJSON *value) {
    if (cJSON_IsObject(value)) return 'o';
    if (cJSON_IsArray(value)) return 'a';
    if (cJSON_IsString(value)) return 's';
    if (cJSON_IsNumber(value)) return 'n';
    if (cJSON_IsBool(value)) return 'b';
    return 'z';
}

void dida_append_json_shape(const cJSON *value, const char *path, unsigned depth,
                            size_t &visited, char *output, size_t capacity, size_t &used) {
    if (!value || !output || !capacity || depth > 3 || visited >= 20 || used >= capacity - 1) return;
    if (!cJSON_IsObject(value) && !cJSON_IsArray(value)) return;
    size_t array_index = 0;
    for (const cJSON *child = value->child; child && visited < 20 && used < capacity - 1; child = child->next) {
        char safe_key[25]{};
        const char *key = child->string;
        size_t key_used = 0;
        if (key) {
            for (; key[key_used] && key_used < sizeof(safe_key) - 1; ++key_used) {
                const unsigned char c = static_cast<unsigned char>(key[key_used]);
                safe_key[key_used] = ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                    (c >= '0' && c <= '9') || c == '_' || c == '-') ? static_cast<char>(c) : '_';
            }
        }
        char child_path[72]{};
        int path_size = 0;
        if (cJSON_IsArray(value))
            path_size = std::snprintf(child_path, sizeof(child_path), "%s[%u]", path ? path : "",
                static_cast<unsigned>(array_index++));
        else
            path_size = std::snprintf(child_path, sizeof(child_path), "%s%s%s", path ? path : "",
                path && path[0] ? "." : "", safe_key[0] ? safe_key : "field");
        if (path_size < 0) return;
        child_path[sizeof(child_path) - 1] = '\0';
        char entry[96]{};
        int written = std::snprintf(entry, sizeof(entry), "%s%s:%c", used ? "," : "", child_path, dida_json_shape_type(child));
        if (written < 0 || static_cast<size_t>(written) >= sizeof(entry)) return;
        size_t entry_size = static_cast<size_t>(written);
        if (cJSON_IsArray(child)) {
            written = std::snprintf(entry + entry_size, sizeof(entry) - entry_size, "[%d]", cJSON_GetArraySize(child));
            if (written < 0 || static_cast<size_t>(written) >= sizeof(entry) - entry_size) return;
            entry_size += static_cast<size_t>(written);
        } else if (cJSON_IsString(child)) {
            written = std::snprintf(entry + entry_size, sizeof(entry) - entry_size, "#%u",
                static_cast<unsigned>(child->valuestring ? std::strlen(child->valuestring) : 0));
            if (written < 0 || static_cast<size_t>(written) >= sizeof(entry) - entry_size) return;
            entry_size += static_cast<size_t>(written);
        }
        if (entry_size >= capacity - used) return;
        std::memcpy(output + used, entry, entry_size);
        used += entry_size;
        output[used] = '\0';
        ++visited;
        if (cJSON_IsObject(child) || cJSON_IsArray(child))
            dida_append_json_shape(child, child_path, depth + 1, visited, output, capacity, used);
    }
}

void dida_json_shape(const cJSON *value, char *output, size_t capacity) {
    if (!output || capacity == 0) return;
    output[0] = '\0';
    size_t visited = 0;
    size_t used = 0;
    dida_append_json_shape(value, "", 0, visited, output, capacity, used);
}

cJSON *dida_parse_json_from_text(const char *text) {
    if (!text) return nullptr;
    cJSON *parsed = cJSON_Parse(text);
    if (parsed) return parsed;
    unsigned attempts = 0;
    for (const char *candidate = text; *candidate && attempts < 8; ++candidate) {
        if (*candidate != '{' && *candidate != '[') continue;
        ++attempts;
        const char *end = nullptr;
        parsed = cJSON_ParseWithOpts(candidate, &end, false);
        if (parsed && end && end > candidate) return parsed;
        cJSON_Delete(parsed);
    }
    return nullptr;
}

network::JobResult dida_mcp_call_tool(DidaMcpSession &session, const char *name,
                                      cJSON **arguments_io, cJSON **result_out,
                                      DidaTaskStreamTarget *task_target = nullptr) {
    cJSON *params = cJSON_CreateObject();
    if (!params || !name || !arguments_io || !*arguments_io) {
        cJSON_Delete(params); return {"mcp-request-invalid", false};
    }
    cJSON_AddStringToObject(params, "name", name);
    if (cJSON_AddItemToObject(params, "arguments", *arguments_io)) *arguments_io = nullptr;
    cJSON *wrapped = nullptr;
    network::JobResult outcome = dida_mcp_send(session, "tools/call", &params, false, &wrapped, task_target);
    cJSON_Delete(params);
    if (outcome.error[0]) { cJSON_Delete(wrapped); return outcome; }
    if (task_target && task_target->consumed) return {};
    const cJSON *is_error = cJSON_GetObjectItemCaseSensitive(wrapped, "isError");
    if (cJSON_IsTrue(is_error)) { cJSON_Delete(wrapped); return {"mcp-tool-failed", false}; }
    cJSON *structured = cJSON_GetObjectItemCaseSensitive(wrapped, "structuredContent");
    if (structured) {
        *result_out = cJSON_DetachItemViaPointer(wrapped, structured);
        if (!*result_out) {
            ESP_LOGE(TAG, "Dida MCP structuredContent ownership transfer failed");
            cJSON_Delete(wrapped);
            return {"mcp-response-invalid", false};
        }
    }
    else {
        const cJSON *content = cJSON_GetObjectItemCaseSensitive(wrapped, "content");
        const cJSON *text = nullptr;
        if (cJSON_IsArray(content)) {
            for (const cJSON *part = content->child; part; part = part->next) {
                const cJSON *type = cJSON_GetObjectItemCaseSensitive(part, "type");
                const cJSON *value = cJSON_GetObjectItemCaseSensitive(part, "text");
                if (cJSON_IsString(type) && std::strcmp(type->valuestring, "text") == 0 && cJSON_IsString(value)) { text = value; break; }
            }
        }
        if (text && text->valuestring) {
            *result_out = dida_parse_json_from_text(text->valuestring);
        }
        if (!*result_out) {
            *result_out = wrapped;
            wrapped = nullptr;
        }
    }
    cJSON_Delete(wrapped);
    return *result_out ? network::JobResult{} : network::JobResult{"no-memory", false};
}

struct DidaToolRef {
    const cJSON *tool = nullptr;
    char name[DIDA_TOOL_NAME_MAX_BYTES + 1]{};
};

bool dida_tool_name(const cJSON *tool, char name[DIDA_TOOL_NAME_MAX_BYTES + 1]) {
    const cJSON *value = cJSON_GetObjectItemCaseSensitive(tool, "name");
    return cJSON_IsString(value) && value->valuestring &&
        std::strlen(value->valuestring) <= DIDA_TOOL_NAME_MAX_BYTES &&
        copy_text_bounded(value->valuestring, name, DIDA_TOOL_NAME_MAX_BYTES + 1);
}

bool dida_tool_safe_read(const char *name) {
    if (!name) return false;
    char lower[128]{};
    const size_t length = std::min(std::strlen(name), sizeof(lower) - 1);
    for (size_t i = 0; i < length; ++i)
        lower[i] = static_cast<char>(std::tolower(static_cast<unsigned char>(name[i])));
    bool has_read_verb = false;
    size_t offset = 0;
    while (offset < length) {
        while (offset < length && (lower[offset] == '_' || lower[offset] == '-' ||
            std::isspace(static_cast<unsigned char>(lower[offset])))) ++offset;
        const size_t begin = offset;
        while (offset < length && lower[offset] != '_' && lower[offset] != '-' &&
            !std::isspace(static_cast<unsigned char>(lower[offset]))) ++offset;
        if (begin == offset) continue;
        const size_t token_length = offset - begin;
        for (const char *word : {"create", "add", "update", "edit", "delete", "remove", "complete",
                                 "finish", "check", "move", "archive", "unarchive", "mark", "set"}) {
            if (std::strlen(word) == token_length && std::memcmp(lower + begin, word, token_length) == 0)
                return false;
        }
        for (const char *word : {"list", "get", "search", "query", "read", "fetch"}) {
            if (std::strlen(word) == token_length && std::memcmp(lower + begin, word, token_length) == 0)
                has_read_verb = true;
        }
    }
    return has_read_verb;
}

struct DidaJsonSpan { size_t start = 0; size_t end = 0; };

void dida_json_skip_space(const char *json, size_t length, size_t &offset) {
    while (offset < length && std::isspace(static_cast<unsigned char>(json[offset]))) ++offset;
}

bool dida_json_string_span(const char *json, size_t length, size_t &offset, DidaJsonSpan &span) {
    if (offset >= length || json[offset] != '"') return false;
    span.start = offset++;
    while (offset < length) {
        const char ch = json[offset++];
        if (ch == '\\') {
            if (offset >= length) return false;
            ++offset;
        } else if (ch == '"') {
            span.end = offset;
            return true;
        }
    }
    return false;
}

bool dida_json_value_span(const char *json, size_t length, size_t &offset, DidaJsonSpan &span) {
    dida_json_skip_space(json, length, offset);
    if (offset >= length) return false;
    span.start = offset;
    if (json[offset] == '"') return dida_json_string_span(json, length, offset, span);
    if (json[offset] == '{' || json[offset] == '[') {
        char closers[64]{};
        size_t depth = 0;
        closers[depth++] = json[offset] == '{' ? '}' : ']';
        ++offset;
        bool in_string = false;
        bool escaped = false;
        while (offset < length && depth) {
            const char ch = json[offset++];
            if (in_string) {
                if (escaped) escaped = false;
                else if (ch == '\\') escaped = true;
                else if (ch == '"') in_string = false;
                continue;
            }
            if (ch == '"') in_string = true;
            else if (ch == '{' || ch == '[') {
                if (depth >= sizeof(closers)) return false;
                closers[depth++] = ch == '{' ? '}' : ']';
            } else if (ch == '}' || ch == ']') {
                if (!depth || closers[depth - 1] != ch) return false;
                --depth;
            }
        }
        if (depth || in_string) return false;
        span.end = offset;
        return true;
    }
    while (offset < length && json[offset] != ',' && json[offset] != '}' && json[offset] != ']' &&
           !std::isspace(static_cast<unsigned char>(json[offset]))) ++offset;
    span.end = offset;
    return span.end > span.start;
}

bool dida_json_member(const char *json, size_t length, const DidaJsonSpan &object,
                      const char *wanted, DidaJsonSpan &value) {
    if (object.start >= object.end || object.end > length || json[object.start] != '{') return false;
    size_t offset = object.start + 1;
    dida_json_skip_space(json, object.end, offset);
    while (offset < object.end && json[offset] != '}') {
        DidaJsonSpan key{};
        if (!dida_json_string_span(json, object.end, offset, key)) return false;
        dida_json_skip_space(json, object.end, offset);
        if (offset >= object.end || json[offset++] != ':') return false;
        if (!dida_json_value_span(json, object.end, offset, value)) return false;
        const size_t key_length = key.end - key.start;
        const size_t wanted_length = std::strlen(wanted);
        if (key_length == wanted_length + 2 &&
            std::memcmp(json + key.start + 1, wanted, wanted_length) == 0) return true;
        dida_json_skip_space(json, object.end, offset);
        if (offset < object.end && json[offset] == ',') {
            ++offset;
            dida_json_skip_space(json, object.end, offset);
        } else return false;
    }
    return false;
}

bool dida_catalog_tool_candidate(const char *name) {
    if (!dida_tool_safe_read(name)) return false;
    char lower[128]{};
    const size_t length = std::min(std::strlen(name), sizeof(lower) - 1);
    for (size_t i = 0; i < length; ++i)
        lower[i] = static_cast<char>(std::tolower(static_cast<unsigned char>(name[i])));
    const bool task_tool = std::strstr(lower, "task") || std::strstr(lower, "todo");
    const bool project_tool = std::strstr(lower, "project");
    if (project_tool) return true;
    if (!task_tool) return false;
    return std::strstr(lower, "undone") || std::strstr(lower, "incomplete") ||
        std::strstr(lower, "uncompleted") || std::strstr(lower, "open") ||
        std::strstr(lower, "pending") || std::strstr(lower, "complet") ||
        std::strstr(lower, "done");
}

network::JobResult dida_append_catalog_tool(const char *json, size_t length,
                                           const DidaJsonSpan &tool_span, cJSON *tools,
                                           size_t &schema_bytes, size_t &relevant_count) {
    DidaJsonSpan name_span{}, schema_span{};
    if (!dida_json_member(json, length, tool_span, "name", name_span)) return {};
    cJSON *name_value = cJSON_ParseWithLength(json + name_span.start, name_span.end - name_span.start);
    if (!cJSON_IsString(name_value) || !name_value->valuestring ||
        std::strlen(name_value->valuestring) > DIDA_TOOL_NAME_MAX_BYTES) {
        cJSON_Delete(name_value);
        return {};
    }
    char name[DIDA_TOOL_NAME_MAX_BYTES + 1]{};
    (void)component::copy_bounded_text(name_value->valuestring, name);
    cJSON_Delete(name_value);
    if (!dida_catalog_tool_candidate(name)) return {};
    if (relevant_count >= DIDA_RELEVANT_TOOLS_MAX) return {"provider-tool-limit", false};

    cJSON *schema = nullptr;
    if (dida_json_member(json, length, tool_span, "inputSchema", schema_span)) {
        const size_t bytes = schema_span.end - schema_span.start;
        if (bytes > DIDA_TOOL_SCHEMA_TOTAL_BYTES_MAX - schema_bytes)
            return {"provider-tool-schema-limit", false};
        schema = cJSON_ParseWithLength(json + schema_span.start, bytes);
        if (!schema) return {"mcp-schema-invalid", false};
        schema_bytes += bytes;
    } else {
        schema = cJSON_CreateObject();
        if (!schema) return {"no-memory", false};
    }
    cJSON *tool = cJSON_CreateObject();
    if (!tool) { cJSON_Delete(schema); return {"no-memory", false}; }
    if (!cJSON_AddStringToObject(tool, "name", name) || !cJSON_AddItemToObject(tool, "inputSchema", schema)) {
        if (!cJSON_GetObjectItemCaseSensitive(tool, "inputSchema")) cJSON_Delete(schema);
        cJSON_Delete(tool); return {"no-memory", false};
    }
    if (!cJSON_AddItemToArray(tools, tool)) { cJSON_Delete(tool); return {"no-memory", false}; }
    ++relevant_count;
    return {};
}

network::JobResult dida_parse_tools_catalog_json(const char *json, size_t length,
                                                cJSON **result_out) {
    size_t offset = 0;
    DidaJsonSpan root{};
    if (!dida_json_value_span(json, length, offset, root) || json[root.start] != '{')
        return {"mcp-response-invalid", false};
    DidaJsonSpan error_span{}, result_span{}, tools_span{};
    if (dida_json_member(json, length, root, "error", error_span)) return {"mcp-request-rejected", false};
    if (!dida_json_member(json, length, root, "result", result_span) || json[result_span.start] != '{' ||
        !dida_json_member(json, length, result_span, "tools", tools_span) || json[tools_span.start] != '[')
        return {"provider-capability", false};

    cJSON *page = cJSON_CreateObject();
    cJSON *tools = cJSON_CreateArray();
    if (!page || !tools) {
        cJSON_Delete(page);
        cJSON_Delete(tools);
        return {"no-memory", false};
    }
    if (!cJSON_AddItemToObject(page, "tools", tools)) {
        cJSON_Delete(tools);
        cJSON_Delete(page);
        return {"no-memory", false};
    }
    size_t schema_bytes = 0;
    size_t relevant_count = 0;
    size_t scanned_count = 0;
    size_t item = tools_span.start + 1;
    dida_json_skip_space(json, tools_span.end, item);
    while (item < tools_span.end && json[item] != ']') {
        if (++scanned_count > DIDA_PROVIDER_TOOLS_MAX) {
            cJSON_Delete(page);
            return {"provider-tool-catalog-limit", false};
        }
        DidaJsonSpan tool_span{};
        if (!dida_json_value_span(json, tools_span.end, item, tool_span) || json[tool_span.start] != '{') {
            cJSON_Delete(page);
            return {"mcp-schema-invalid", false};
        }
        network::JobResult added = dida_append_catalog_tool(json, length, tool_span, tools,
                                                            schema_bytes, relevant_count);
        if (added.error[0]) { cJSON_Delete(page); return added; }
        dida_json_skip_space(json, tools_span.end, item);
        if (item < tools_span.end && json[item] == ',') {
            ++item;
            dida_json_skip_space(json, tools_span.end, item);
        } else if (item < tools_span.end && json[item] != ']') {
            cJSON_Delete(page);
            return {"mcp-schema-invalid", false};
        }
    }
    DidaJsonSpan cursor_span{};
    if (dida_json_member(json, length, result_span, "nextCursor", cursor_span) &&
        json[cursor_span.start] == '"') {
        cJSON *cursor = cJSON_ParseWithLength(json + cursor_span.start, cursor_span.end - cursor_span.start);
        if (!cJSON_IsString(cursor) || !cursor->valuestring ||
            !cJSON_AddStringToObject(page, "nextCursor", cursor->valuestring)) {
            cJSON_Delete(cursor); cJSON_Delete(page); return {"provider-cursor-invalid", false};
        }
        cJSON_Delete(cursor);
    }
    if (!cJSON_AddNumberToObject(page, "schemaBytes", static_cast<double>(schema_bytes))) {
        cJSON_Delete(page);
        return {"no-memory", false};
    }
    if (!cJSON_AddNumberToObject(page, "scannedTools", static_cast<double>(scanned_count))) {
        cJSON_Delete(page);
        return {"no-memory", false};
    }
    *result_out = page;
    return {};
}

network::JobResult dida_parse_tools_catalog_response(const char *body, size_t length,
                                                    cJSON **result_out) {
    if (!body || !result_out) return {"mcp-response-invalid", false};
    *result_out = nullptr;
    size_t first = 0;
    while (first < length && std::isspace(static_cast<unsigned char>(body[first]))) ++first;
    if (first < length && body[first] == '{')
        return dida_parse_tools_catalog_json(body + first, length - first, result_out);
    size_t line = 0;
    while (line < length) {
        size_t line_end = line;
        while (line_end < length && body[line_end] != '\n' && body[line_end] != '\r') ++line_end;
        size_t data = line;
        if (line_end - data >= 5 && std::memcmp(body + data, "data:", 5) == 0) {
            data += 5;
            while (data < line_end && body[data] == ' ') ++data;
            network::JobResult parsed = dida_parse_tools_catalog_json(body + data, line_end - data, result_out);
            if (!parsed.error[0]) return parsed;
        }
        line = line_end + 1;
        while (line < length && body[line] == '\n') ++line;
    }
    return {"mcp-response-invalid", false};
}

bool dida_find_tool(const cJSON *tools, const char *exact, const char *concept_name, DidaToolRef &found) {
    if (!cJSON_IsArray(tools)) return false;
    for (const cJSON *tool = tools->child; tool; tool = tool->next) {
        char name[DIDA_TOOL_NAME_MAX_BYTES + 1]{};
        if (dida_tool_name(tool, name) && std::strcmp(name, exact) == 0 && dida_tool_safe_read(name)) {
            found.tool = tool; std::memcpy(found.name, name, sizeof(name)); return true;
        }
    }
    for (const cJSON *tool = tools->child; tool; tool = tool->next) {
        char name[DIDA_TOOL_NAME_MAX_BYTES + 1]{};
        if (!dida_tool_name(tool, name) || !dida_tool_safe_read(name)) continue;
        char lower[128]{};
        for (size_t i = 0; name[i] && i < sizeof(lower) - 1; ++i)
            lower[i] = static_cast<char>(std::tolower(static_cast<unsigned char>(name[i])));
        if (std::strcmp(concept_name, "projects") == 0) {
            if (std::strstr(lower, "project") || std::strstr(lower, "projects") || std::strstr(lower, "lists")) {
                found.tool = tool; std::memcpy(found.name, name, sizeof(name)); return true;
            }
        } else if (std::strstr(lower, "task") || std::strstr(lower, "todo")) {
            const bool matches = std::strcmp(concept_name, "completed") == 0
                ? (std::strstr(lower, "complet") || std::strstr(lower, "done"))
                : (std::strstr(lower, "undone") || std::strstr(lower, "incomplete") ||
                   std::strstr(lower, "uncompleted") || std::strstr(lower, "open") || std::strstr(lower, "pending"));
            if (matches) { found.tool = tool; std::memcpy(found.name, name, sizeof(name)); return true; }
        }
    }
    return false;
}

network::JobResult dida_list_tools(DidaMcpSession &session, cJSON **tools_out) {
    *tools_out = cJSON_CreateArray();
    if (!*tools_out) return {"no-memory", false};
    char cursor[256]{};
    size_t total_schema_bytes = 0;
    size_t total_scanned_tools = 0;
    for (size_t page = 0; page < PROVIDER_MAX_PAGES; ++page) {
        cJSON *params = cJSON_CreateObject();
        if (!params) { cJSON_Delete(*tools_out); *tools_out = nullptr; return {"no-memory", false}; }
        if (cursor[0]) cJSON_AddStringToObject(params, "cursor", cursor);
        cJSON *result = nullptr;
        network::JobResult outcome = dida_mcp_send(session, "tools/list", &params, false, &result);
        cJSON_Delete(params);
        if (outcome.error[0]) {
            ESP_LOGW(TAG, "Dida MCP tools/list failed: %s", outcome.error);
            cJSON_Delete(result); cJSON_Delete(*tools_out); *tools_out = nullptr;
            return outcome;
        }
        cJSON *tools = cJSON_GetObjectItemCaseSensitive(result, "tools");
        if (!cJSON_IsArray(tools)) {
            ESP_LOGW(TAG, "Dida MCP tools/list result has no tools array: result_type=%d",
                     result ? result->type : 0);
            cJSON_Delete(result); cJSON_Delete(*tools_out); *tools_out = nullptr;
            return {"provider-capability", false};
        }
        uint32_t page_schema_bytes = 0;
        if (!json_uint(result, "schemaBytes", DIDA_TOOL_SCHEMA_TOTAL_BYTES_MAX, page_schema_bytes) ||
            page_schema_bytes > DIDA_TOOL_SCHEMA_TOTAL_BYTES_MAX - total_schema_bytes) {
            cJSON_Delete(result); cJSON_Delete(*tools_out); *tools_out = nullptr;
            return {"provider-tool-schema-limit", false};
        }
        total_schema_bytes += page_schema_bytes;
        uint32_t page_scanned_tools = 0;
        if (!json_uint(result, "scannedTools", DIDA_PROVIDER_TOOLS_MAX, page_scanned_tools) ||
            page_scanned_tools > DIDA_PROVIDER_TOOLS_MAX - total_scanned_tools) {
            cJSON_Delete(result); cJSON_Delete(*tools_out); *tools_out = nullptr;
            return {"provider-tool-catalog-limit", false};
        }
        total_scanned_tools += page_scanned_tools;
        while (tools->child) {
            if (cJSON_GetArraySize(*tools_out) >= static_cast<int>(DIDA_TOOLS_MAX)) {
                cJSON_Delete(result); cJSON_Delete(*tools_out); *tools_out = nullptr;
                return {"provider-limit", false};
            }
            cJSON *tool = cJSON_DetachItemViaPointer(tools, tools->child);
            if (!tool || !cJSON_AddItemToArray(*tools_out, tool)) {
                cJSON_Delete(tool); cJSON_Delete(result); cJSON_Delete(*tools_out); *tools_out = nullptr;
                return {"no-memory", false};
            }
        }
        const cJSON *next = cJSON_GetObjectItemCaseSensitive(result, "nextCursor");
        cursor[0] = '\0';
        if (cJSON_IsString(next) && next->valuestring && *next->valuestring &&
            !component::copy_bounded_text(next->valuestring, cursor)) {
            cJSON_Delete(result); cJSON_Delete(*tools_out); *tools_out = nullptr;
            return {"provider-cursor-invalid", false};
        }
        cJSON_Delete(result);
        if (!cursor[0]) {
            ESP_LOGI(TAG, "Dida MCP tools/list parsed: pages=%u scanned=%u retained=%u schema_bytes=%u",
                static_cast<unsigned>(page + 1), static_cast<unsigned>(total_scanned_tools),
                static_cast<unsigned>(cJSON_GetArraySize(*tools_out)),
                static_cast<unsigned>(total_schema_bytes));
            return {};
        }
    }
    cJSON_Delete(*tools_out); *tools_out = nullptr;
    return {"provider-page-limit", false};
}

bool dida_supported_arg(const char *key) {
    char lower[40]{};
    const size_t length = std::min(std::strlen(key), sizeof(lower) - 1);
    for (size_t i = 0; i < length; ++i) lower[i] = static_cast<char>(std::tolower(static_cast<unsigned char>(key[i])));
    return std::strcmp(lower, "date") == 0 || std::strcmp(lower, "today") == 0 ||
        std::strcmp(lower, "due_date") == 0 || std::strcmp(lower, "duedate") == 0 ||
        std::strcmp(lower, "completion_date") == 0 || std::strcmp(lower, "completiondate") == 0 ||
        std::strcmp(lower, "since") == 0 || std::strcmp(lower, "from") == 0 || std::strcmp(lower, "start") == 0 ||
        std::strcmp(lower, "startdate") == 0 || std::strcmp(lower, "start_date") == 0 ||
        std::strcmp(lower, "until") == 0 || std::strcmp(lower, "to") == 0 || std::strcmp(lower, "end") == 0 ||
        std::strcmp(lower, "enddate") == 0 || std::strcmp(lower, "end_date") == 0 ||
        std::strcmp(lower, "timezone") == 0 || std::strcmp(lower, "tz") == 0 ||
        std::strcmp(lower, "query") == 0 || std::strcmp(lower, "query_command") == 0 ||
        std::strcmp(lower, "filter") == 0 || std::strcmp(lower, "time_query") == 0 ||
        std::strcmp(lower, "timequery") == 0 || std::strcmp(lower, "limit") == 0 ||
        std::strcmp(lower, "page_size") == 0 || std::strcmp(lower, "pagesize") == 0 ||
        std::strcmp(lower, "projectid") == 0 || std::strcmp(lower, "project_id") == 0 ||
        std::strcmp(lower, "listid") == 0 || std::strcmp(lower, "list_id") == 0 ||
        std::strcmp(lower, "projectids") == 0 || std::strcmp(lower, "project_ids") == 0 ||
        std::strcmp(lower, "listids") == 0 || std::strcmp(lower, "list_ids") == 0 ||
        std::strcmp(lower, "search") == 0;
}

bool dida_schema_has_date_scope(const cJSON *schema, const char *intent, unsigned depth = 0) {
    if (depth > 5 || !cJSON_IsObject(schema)) return false;
    const cJSON *properties = cJSON_GetObjectItemCaseSensitive(schema, "properties");
    for (const cJSON *property = cJSON_IsObject(properties) ? properties->child : nullptr;
         property; property = property->next) {
        if (!property->string) continue;
        char lower[40]{};
        const size_t length = std::min(std::strlen(property->string), sizeof(lower) - 1);
        for (size_t i = 0; i < length; ++i)
            lower[i] = static_cast<char>(std::tolower(static_cast<unsigned char>(property->string[i])));
        if (std::strcmp(lower, "date") == 0 || std::strcmp(lower, "today") == 0 ||
            std::strcmp(lower, "due_date") == 0 || std::strcmp(lower, "duedate") == 0 ||
            std::strcmp(lower, "completion_date") == 0 || std::strcmp(lower, "completiondate") == 0 ||
            std::strcmp(lower, "since") == 0 || std::strcmp(lower, "from") == 0 ||
            std::strcmp(lower, "start") == 0 || std::strcmp(lower, "startdate") == 0 ||
            std::strcmp(lower, "start_date") == 0 || std::strcmp(lower, "until") == 0 ||
            std::strcmp(lower, "to") == 0 || std::strcmp(lower, "end") == 0 ||
            std::strcmp(lower, "enddate") == 0 || std::strcmp(lower, "end_date") == 0 ||
            std::strstr(lower, "completion") || std::strstr(lower, "completed_date")) return true;
        if (std::strcmp(intent, "active") == 0 &&
            (std::strcmp(lower, "time_query") == 0 || std::strcmp(lower, "timequery") == 0 ||
             std::strcmp(lower, "query_command") == 0 || std::strcmp(lower, "query") == 0 ||
             std::strcmp(lower, "filter") == 0)) return true;
        if (std::strcmp(lower, "search") == 0 && dida_schema_has_date_scope(property, intent, depth + 1))
            return true;
    }
    return false;
}

bool dida_build_args(const cJSON *schema, const char *date, const char *intent, const char *project_id,
                     cJSON *output, unsigned depth);

bool dida_build_date_tool_args(const cJSON *tool, const char *date, const char *intent,
                               const char *project_id, cJSON *output) {
    if (!tool || !date || !intent || !cJSON_IsObject(output)) return false;
    const cJSON *schema = cJSON_GetObjectItemCaseSensitive(tool, "inputSchema");
    const cJSON *name_value = cJSON_GetObjectItemCaseSensitive(tool, "name");
    const char *name = cJSON_IsString(name_value) ? name_value->valuestring : "";
    const bool exact_date_tool = std::strcmp(name, "list_undone_tasks_by_date") == 0 ||
        std::strcmp(name, "list_completed_tasks_by_date") == 0;
    const bool built = dida_build_args(schema, date, intent, project_id, output, 0);
    if (built && dida_schema_has_date_scope(schema, intent)) return true;
    if (!exact_date_tool) return false;

    const cJSON *required = cJSON_GetObjectItemCaseSensitive(schema, "required");
    for (const cJSON *item = cJSON_IsArray(required) ? required->child : nullptr; item; item = item->next) {
        if (!cJSON_IsString(item) || !item->valuestring) return false;
        const char *key = item->valuestring;
        if (std::strcmp(key, "search") != 0 && !cJSON_GetObjectItemCaseSensitive(output, key)) return false;
    }
    cJSON_DeleteItemFromObjectCaseSensitive(output, "search");
    char active_since[32]{}, today_since[32]{}, today_until[32]{};
    if (!make_local_day_range(date, 7, active_since, today_until) ||
        !make_local_day_range(date, 0, today_since, today_until)) return false;
    cJSON *search = cJSON_CreateObject();
    if (!search) return false;
    const char *start = std::strcmp(intent, "completed") == 0 ? today_since : active_since;
    bool ok = cJSON_AddStringToObject(search, "startDate", start) != nullptr &&
        cJSON_AddStringToObject(search, "endDate", today_until) != nullptr;
    if (ok && project_id) {
        cJSON *ids = cJSON_CreateArray();
        cJSON *id = cJSON_CreateString(project_id);
        if (!ids || !id) {
            cJSON_Delete(ids);
            cJSON_Delete(id);
            ok = false;
        } else if (!cJSON_AddItemToArray(ids, id)) {
            cJSON_Delete(id);
            cJSON_Delete(ids);
            ok = false;
        } else if (!cJSON_AddItemToObject(search, "projectIds", ids)) {
            cJSON_Delete(ids);
            ok = false;
        }
    }
    if (!ok || !cJSON_AddItemToObject(output, "search", search)) {
        cJSON_Delete(search);
        return false;
    }
    return true;
}

bool dida_build_args(const cJSON *schema, const char *date, const char *intent, const char *project_id,
                     cJSON *output, unsigned depth = 0) {
    if (depth > 5 || !cJSON_IsObject(schema) || !cJSON_IsObject(output)) return false;
    const cJSON *properties = cJSON_GetObjectItemCaseSensitive(schema, "properties");
    const cJSON *required = cJSON_GetObjectItemCaseSensitive(schema, "required");
    char active_since[32]{}, today_since[32]{}, today_until[32]{};
    if (!make_local_day_range(date, 7, active_since, today_until) ||
        !make_local_day_range(date, 0, today_since, today_until)) return false;
    const bool completed = std::strcmp(intent, "completed") == 0;
    const char *start = completed ? today_since : active_since;
    for (const cJSON *property = cJSON_IsObject(properties) ? properties->child : nullptr; property; property = property->next) {
        const char *key = property->string;
        if (!key || !dida_supported_arg(key)) continue;
        char lower[40]{};
        const size_t length = std::min(std::strlen(key), sizeof(lower) - 1);
        for (size_t i = 0; i < length; ++i) lower[i] = static_cast<char>(std::tolower(static_cast<unsigned char>(key[i])));
        if (std::strcmp(lower, "search") == 0) {
            cJSON *nested = cJSON_CreateObject();
            if (!nested || !dida_build_args(property, date, intent, project_id, nested, depth + 1)) {
                cJSON_Delete(nested); continue;
            }
            if (!cJSON_AddItemToObject(output, key, nested)) { cJSON_Delete(nested); return false; }
        } else if (std::strcmp(lower, "projectid") == 0 || std::strcmp(lower, "project_id") == 0 ||
                   std::strcmp(lower, "listid") == 0 || std::strcmp(lower, "list_id") == 0) {
            if (project_id) cJSON_AddStringToObject(output, key, project_id);
        } else if (std::strcmp(lower, "projectids") == 0 || std::strcmp(lower, "project_ids") == 0 ||
                   std::strcmp(lower, "listids") == 0 || std::strcmp(lower, "list_ids") == 0) {
            if (project_id) { cJSON *ids = cJSON_CreateArray(); if (ids) { cJSON_AddItemToArray(ids, cJSON_CreateString(project_id)); cJSON_AddItemToObject(output, key, ids); } }
        } else if (std::strcmp(lower, "startdate") == 0 || std::strcmp(lower, "start_date") == 0 ||
                   std::strcmp(lower, "since") == 0 || std::strcmp(lower, "from") == 0 || std::strcmp(lower, "start") == 0) {
            cJSON_AddStringToObject(output, key, start);
        } else if (std::strcmp(lower, "enddate") == 0 || std::strcmp(lower, "end_date") == 0 ||
                   std::strcmp(lower, "until") == 0 || std::strcmp(lower, "to") == 0 || std::strcmp(lower, "end") == 0) {
            cJSON_AddStringToObject(output, key, today_until);
        } else if (std::strcmp(lower, "date") == 0 || std::strcmp(lower, "today") == 0 ||
                   std::strstr(lower, "completion_date") || std::strstr(lower, "completed_date")) {
            cJSON_AddStringToObject(output, key, date);
        } else if (std::strcmp(lower, "timezone") == 0 || std::strcmp(lower, "tz") == 0) {
            cJSON_AddStringToObject(output, key, AGENDA_TIME_ZONE);
        } else if (std::strcmp(lower, "time_query") == 0 || std::strcmp(lower, "timequery") == 0 ||
                   std::strcmp(lower, "query_command") == 0) {
            cJSON_AddStringToObject(output, key, completed ? "today" : "last7day");
        } else if (std::strcmp(lower, "limit") == 0 || std::strcmp(lower, "page_size") == 0 ||
                   std::strcmp(lower, "pagesize") == 0) {
            cJSON_AddNumberToObject(output, key, 100);
        } else if (std::strcmp(lower, "query") == 0 || std::strcmp(lower, "filter") == 0) {
            cJSON_AddStringToObject(output, key, completed ? "completed" : "today | overdue");
        }
    }
    if (cJSON_IsArray(required)) {
        for (const cJSON *required_key = required->child; required_key; required_key = required_key->next) {
            if (!cJSON_IsString(required_key) || !required_key->valuestring ||
                !cJSON_GetObjectItemCaseSensitive(output, required_key->valuestring)) return false;
            if (!dida_supported_arg(required_key->valuestring)) return false;
        }
    }
    return true;
}

bool dida_task_array_candidate(const cJSON *records) {
    if (!cJSON_IsArray(records) || !records->child || !cJSON_IsObject(records->child)) return false;
    const cJSON *task = records->child;
    const bool has_task_id = cJSON_GetObjectItemCaseSensitive(task, "taskId") ||
        cJSON_GetObjectItemCaseSensitive(task, "task_id");
    const bool has_task_field = cJSON_GetObjectItemCaseSensitive(task, "title") ||
        cJSON_GetObjectItemCaseSensitive(task, "content") ||
        cJSON_GetObjectItemCaseSensitive(task, "dueDate") ||
        cJSON_GetObjectItemCaseSensitive(task, "due_date") ||
        cJSON_GetObjectItemCaseSensitive(task, "completedTime") ||
        cJSON_GetObjectItemCaseSensitive(task, "completed_time");
    return has_task_id ||
        (cJSON_GetObjectItemCaseSensitive(task, "id") && has_task_field);
}

const cJSON *dida_collect_records(const cJSON *value, unsigned depth = 0) {
    if (depth > 5 || !value) return nullptr;
    if (cJSON_IsArray(value)) return value;
    if (!cJSON_IsObject(value)) return nullptr;
    for (const char *key : {"tasks", "todos", "items", "results", "data", "taskList", "task_list", "records", "result"}) {
        const cJSON *nested = cJSON_GetObjectItemCaseSensitive(value, key);
        if (cJSON_IsArray(nested)) return nested;
        if (cJSON_IsObject(nested)) { const cJSON *found = dida_collect_records(nested, depth + 1); if (found) return found; }
    }
    for (const cJSON *nested = value->child; nested; nested = nested->next) {
        if (cJSON_IsArray(nested) && dida_task_array_candidate(nested)) return nested;
        if (!cJSON_IsObject(nested)) continue;
        const cJSON *found = dida_collect_records(nested, depth + 1);
        if (found) return found;
    }
    return nullptr;
}

struct DidaProjectArrayMatch {
    cJSON *array = nullptr;
    cJSON *parent = nullptr;
};

DidaProjectArrayMatch dida_collect_projects(cJSON *value, unsigned depth = 0) {
    if (depth > 5 || !value) return {};
    if (cJSON_IsArray(value)) return {value, nullptr};
    if (!cJSON_IsObject(value)) return {};
    for (const char *key : {"projects", "lists", "items", "results", "data"}) {
        cJSON *nested = cJSON_GetObjectItemCaseSensitive(value, key);
        if (cJSON_IsArray(nested)) return {nested, value};
        if (cJSON_IsObject(nested)) {
            DidaProjectArrayMatch found = dida_collect_projects(nested, depth + 1);
            if (found.array) return found;
        }
    }
    for (cJSON *nested = value->child; nested; nested = nested->next) {
        if (cJSON_IsArray(nested)) {
            const cJSON *first = nested->child;
            if (first && cJSON_IsObject(first) &&
                (cJSON_GetObjectItemCaseSensitive(first, "id") ||
                 cJSON_GetObjectItemCaseSensitive(first, "projectId") ||
                 cJSON_GetObjectItemCaseSensitive(first, "project_id") ||
                 cJSON_GetObjectItemCaseSensitive(first, "listId") ||
                 cJSON_GetObjectItemCaseSensitive(first, "list_id"))) return {nested, value};
        }
        if (!cJSON_IsObject(nested)) continue;
        DidaProjectArrayMatch found = dida_collect_projects(nested, depth + 1);
        if (found.array) return found;
    }
    return {};
}

bool dida_project_identifier(const cJSON *project, char id[DIDA_PROJECT_ID_MAX_BYTES + 1]) {
    return copy_json_identifier(object_member(project, "id", "projectId", "project_id"), id,
                                DIDA_PROJECT_ID_MAX_BYTES + 1);
}

bool dida_build_completed_batch_args(const DidaToolRef &tool, const char *date,
                                     const cJSON *projects, size_t offset, size_t count,
                                     cJSON *args) {
    if (!tool.tool || std::strcmp(tool.name, "list_completed_tasks_by_date") != 0 ||
        !projects || !cJSON_IsArray(projects) || !count ||
        count > DIDA_PROJECT_BATCH_SIZE ||
        !dida_build_date_tool_args(tool.tool, date, "completed", nullptr, args)) return false;
    cJSON *search = cJSON_GetObjectItemCaseSensitive(args, "search");
    if (!cJSON_IsObject(search)) return false;
    cJSON *ids = cJSON_CreateArray();
    if (!ids) return false;
    const cJSON *project = projects->child;
    for (size_t i = 0; project && i < offset; ++i) project = project->next;
    for (size_t i = 0; i < count && project; ++i, project = project->next) {
        char id[DIDA_PROJECT_ID_MAX_BYTES + 1]{};
        if (!dida_project_identifier(project, id)) { cJSON_Delete(ids); return false; }
        cJSON *id_value = cJSON_CreateString(id);
        if (!id_value || !cJSON_AddItemToArray(ids, id_value)) {
            cJSON_Delete(id_value);
            cJSON_Delete(ids);
            return false;
        }
    }
    if (cJSON_GetArraySize(ids) != static_cast<int>(count)) { cJSON_Delete(ids); return false; }
    cJSON_DeleteItemFromObjectCaseSensitive(search, "projectIds");
    if (!cJSON_AddItemToObject(search, "projectIds", ids)) { cJSON_Delete(ids); return false; }
    return true;
}

network::JobResult dida_add_tool_records(DidaMcpSession &session, const DidaToolRef &tool,
                                         cJSON **args_io, const char *provider_date,
                                         bool completed_from_today, bool active_source,
                                         ProviderAccumulator &accumulator, size_t *record_count = nullptr) {
    cJSON *result = nullptr;
    DidaTaskStreamTarget stream_target{};
    stream_target.accumulator = &accumulator;
    stream_target.completed_from_today = completed_from_today;
    stream_target.active_source = active_source;
    network::JobResult outcome = dida_mcp_call_tool(session, tool.name, args_io, &result, &stream_target);
    if (outcome.error[0]) { cJSON_Delete(result); return outcome; }
    if (stream_target.consumed) {
        if (record_count) *record_count = stream_target.task_count;
        return {};
    }
    const cJSON *records = dida_collect_records(result);
    if (!records) {
        char shape[384]{};
        dida_json_shape(result, shape, sizeof(shape));
        ESP_LOGW(TAG, "Dida MCP task response has no recognizable array: tool=%s completed=%u root_type=%d shape=%s",
            tool.name, completed_from_today, result ? result->type : 0, shape[0] ? shape : "empty");
        cJSON_Delete(result); return {"provider-response-invalid", false};
    }
    if (record_count) *record_count = static_cast<size_t>(std::max(0, cJSON_GetArraySize(records)));
    for (const cJSON *task = records->child; task; task = task->next) {
        if (!accumulator.add("dida365", task, completed_from_today, active_source)) {
            cJSON_Delete(result); return {"provider-limit", false};
        }
    }
    cJSON_Delete(result);
    (void)provider_date;
    return {};
}

network::JobResult dida_list_projects(DidaMcpSession &session, const DidaToolRef &tool, const char *date,
                                      cJSON **projects_out) {
    *projects_out = nullptr;
    const cJSON *schema = cJSON_GetObjectItemCaseSensitive(tool.tool, "inputSchema");
    cJSON *args = cJSON_CreateObject();
    if (!args || !dida_build_args(schema, date, "projects", nullptr, args)) {
        cJSON_Delete(args); return {"provider-capability", false};
    }
    cJSON *result = nullptr;
    network::JobResult outcome = dida_mcp_call_tool(session, tool.name, &args, &result);
    cJSON_Delete(args);
    if (outcome.error[0]) { cJSON_Delete(result); return outcome; }
    DidaProjectArrayMatch records = dida_collect_projects(result);
    const int project_count = records.array ? cJSON_GetArraySize(records.array) : -1;
    ESP_LOGI(TAG, "Dida MCP project list parsed: projects=%d", project_count);
    if (!records.array) {
        ESP_LOGW(TAG, "Dida MCP project response has no recognizable project array");
        cJSON_Delete(result); return {"provider-response-invalid", false};
    }
    if (project_count > static_cast<int>(DIDA_PROJECTS_MAX)) {
        cJSON_Delete(result); return {"provider-project-limit", false};
    }
    if (records.parent) {
        *projects_out = cJSON_DetachItemViaPointer(records.parent, records.array);
    } else if (records.array == result) {
        *projects_out = result;
        result = nullptr;
    } else {
        *projects_out = cJSON_Duplicate(records.array, true);
    }
    cJSON_Delete(result);
    return *projects_out ? network::JobResult{} : network::JobResult{"no-memory", false};
}

network::JobResult fetch_dida_direct(const char *token, const char *date, int64_t deadline_us,
                                     ProviderAccumulator &accumulator) {
    AgendaTodaySnapshot &snapshot = accumulator.snapshot;
    if (!accumulator.valid) return {"no-memory", false};
    DidaMcpSession session{};
    session.token = token;
    session.deadline_us = deadline_us;
    network::JobResult outcome = dida_mcp_initialize(session);
    if (outcome.error[0]) return outcome;
    cJSON *tools = nullptr;
    outcome = dida_list_tools(session, &tools);
    if (outcome.error[0]) { cJSON_Delete(tools); return outcome; }
    DidaToolRef active{}, active_time_query{}, completed{}, projects_tool{};
    const bool has_active = dida_find_tool(tools, "list_undone_tasks_by_date", "active", active);
    const bool has_active_time_query = dida_find_tool(tools, "list_undone_tasks_by_time_query", "active", active_time_query) &&
        std::strcmp(active_time_query.name, "list_undone_tasks_by_time_query") == 0;
    const bool has_completed = dida_find_tool(tools, "list_completed_tasks_by_date", "completed", completed);
    const bool has_projects = dida_find_tool(tools, "list_projects", "projects", projects_tool);
    if (!has_active || !has_completed || !has_projects) {
        ESP_LOGW(TAG, "Dida MCP required read tools unavailable: active=%u completed=%u projects=%u tools=%d",
            has_active, has_completed, has_projects, cJSON_GetArraySize(tools));
        cJSON_Delete(tools); return {"provider-capability", false};
    }
    cJSON *projects = nullptr;
    outcome = dida_list_projects(session, projects_tool, date, &projects);
    if (outcome.error[0]) {
        ESP_LOGW(TAG, "Dida MCP project query rejected: %s", outcome.error);
        cJSON_Delete(tools); cJSON_Delete(projects); return outcome;
    }
    cJSON *active_args = cJSON_CreateObject();
    const bool active_all_projects = active_args &&
        dida_build_date_tool_args(active.tool, date, "active", nullptr, active_args);
    size_t active_record_count = 0;
    if (active_all_projects) {
        outcome = dida_add_tool_records(session, active, &active_args, date, false, true, accumulator, &active_record_count);
        cJSON_Delete(active_args);
        if (outcome.error[0]) { cJSON_Delete(tools); cJSON_Delete(projects); return outcome; }
    } else {
        cJSON_Delete(active_args);
        for (const cJSON *project = projects->child; project; project = project->next) {
            char project_id[DIDA_PROJECT_ID_MAX_BYTES + 1]{};
            if (!dida_project_identifier(project, project_id)) { cJSON_Delete(tools); cJSON_Delete(projects); return {"provider-project-invalid", false}; }
            cJSON *args = cJSON_CreateObject();
            if (!args || !dida_build_date_tool_args(active.tool, date, "active", project_id, args)) {
                ESP_LOGW(TAG, "Dida MCP active task tool has no safe date-scoped query schema");
                cJSON_Delete(args); cJSON_Delete(tools); cJSON_Delete(projects); return {"provider-capability", false};
            }
            size_t project_records = 0;
            outcome = dida_add_tool_records(session, active, &args, date, false, true, accumulator, &project_records);
            active_record_count += project_records;
            cJSON_Delete(args);
            if (outcome.error[0]) { cJSON_Delete(tools); cJSON_Delete(projects); return outcome; }
        }
    }
    if (active_record_count == 0 && has_active_time_query) {
        cJSON *fallback_args = cJSON_CreateObject();
        if (fallback_args && dida_build_date_tool_args(active_time_query.tool, date, "active", nullptr, fallback_args)) {
            size_t fallback_records = 0;
            ESP_LOGI(TAG, "Dida MCP date query returned no active records; using last-7-day read tool");
            outcome = dida_add_tool_records(session, active_time_query, &fallback_args, date, false, true,
                                            accumulator, &fallback_records);
            cJSON_Delete(fallback_args);
            if (outcome.error[0]) { cJSON_Delete(tools); cJSON_Delete(projects); return outcome; }
            ESP_LOGI(TAG, "Dida MCP last-7-day fallback parsed: records=%u",
                static_cast<unsigned>(fallback_records));
        } else {
            cJSON_Delete(fallback_args);
            ESP_LOGW(TAG, "Dida MCP last-7-day fallback unavailable: no safe date-scoped schema");
        }
    }
    const size_t project_count = static_cast<size_t>(cJSON_GetArraySize(projects));
    for (size_t offset = 0; offset < project_count; offset += DIDA_PROJECT_BATCH_SIZE) {
        const size_t count = std::min(DIDA_PROJECT_BATCH_SIZE, project_count - offset);
        cJSON *args = cJSON_CreateObject();
        if (!args || !dida_build_completed_batch_args(completed, date, projects, offset, count, args)) {
            cJSON_Delete(args); cJSON_Delete(tools); cJSON_Delete(projects);
            ESP_LOGW(TAG, "Dida MCP completed task tool has no safe batched date/project query schema");
            return {"provider-capability", false};
        }
        outcome = dida_add_tool_records(session, completed, &args, date, true, false, accumulator);
        cJSON_Delete(args);
        if (outcome.error[0]) { cJSON_Delete(tools); cJSON_Delete(projects); return outcome; }
    }
    ESP_LOGI(TAG, "Dida MCP completed tasks queried: projects=%u batches=%u",
        static_cast<unsigned>(project_count),
        static_cast<unsigned>((project_count + DIDA_PROJECT_BATCH_SIZE - 1) / DIDA_PROJECT_BATCH_SIZE));
    cJSON_Delete(tools);
    cJSON_Delete(projects);
    accumulator.finish();
    ESP_LOGI(TAG, "Dida snapshot normalized: total=%u visible=%u pending=%u completed=%u overdue=%u",
        static_cast<unsigned>(snapshot.total_count), static_cast<unsigned>(snapshot.item_count),
        static_cast<unsigned>(snapshot.pending_count), static_cast<unsigned>(snapshot.completed_count),
        static_cast<unsigned>(snapshot.overdue_count));
    return {};
}

esp_err_t persist_rotated_refresh_token(uint32_t expected_revision, const char *refresh_token,
                                        uint32_t &updated_revision) {
    updated_revision = expected_revision;
    if (!valid_todoist_refresh_token(refresh_token)) return ESP_ERR_INVALID_ARG;
    esp_err_t result = component_config::rotate_agenda_todoist_token(
        expected_revision, refresh_token, updated_revision);
    if (result != ESP_OK) return result;

    // The canonical manager commit runs without lifecycle_mutex. Reacquire in
    // the established lifecycle -> manager order to rebind only if this exact
    // Agenda generation is still active after the commit.
    if (!lifecycle_mutex || xSemaphoreTake(lifecycle_mutex, pdMS_TO_TICKS(500)) != pdTRUE)
        return ESP_ERR_TIMEOUT;
    auto *snapshot = manager_agenda_export_locked();
    if (!snapshot) result = ESP_ERR_NO_MEM;
    uint32_t current_revision = 0;
    if (result == ESP_OK) result = component_config::copy_agenda(*snapshot, current_revision);
    if (result == ESP_OK && (!snapshot->settings.configured ||
        snapshot->settings.source != AgendaSourceMode::Todoist || current_revision != updated_revision))
        result = ESP_ERR_INVALID_STATE;
    if (result == ESP_OK) {
        if (provider_poll_pending && provider_poll_pending_revision == expected_revision)
            provider_poll_pending_revision = updated_revision;
        manager_provider_revision = updated_revision;
        if (latest_data_ready && !latest_data.rebind_revision(0, expected_revision, updated_revision))
            latest_data.reset(0, updated_revision);
        provider_next_poll_at_us = esp_timer_get_time() + static_cast<int64_t>(PROVIDER_POLL_INTERVAL_MS) * 1000;
    }
    if (snapshot) clear_manager_agenda_export(snapshot);
    xSemaphoreGive(lifecycle_mutex);
    return result;
}

network::JobResult refresh_todoist_access_token(const char *client_id, const char *refresh_token,
                                                uint32_t config_revision, int64_t deadline_us,
                                                char (&access_token)[257], uint32_t &updated_revision) {
    access_token[0] = '\0';
    updated_revision = config_revision;
    const int64_t now_utc = static_cast<int64_t>(std::time(nullptr));
    if (!lifecycle_mutex || xSemaphoreTake(lifecycle_mutex, pdMS_TO_TICKS(250)) != pdTRUE)
        return {"component-busy", true};
    const bool cache_valid = todoist_access_cache.config_revision == config_revision &&
        todoist_access_cache.token[0] && todoist_access_cache.expires_at_utc > now_utc + 60;
    if (cache_valid) (void)component::copy_bounded_text(todoist_access_cache.token, access_token);
    xSemaphoreGive(lifecycle_mutex);
    if (cache_valid) {
        return {};
    }
    TodoistSensitiveBuffer<PROVIDER_RESPONSE_BYTES> response;
    TodoistSensitiveBuffer<1200> body;
    if (!response || !body) return {"no-memory", false};
    size_t used = 0;
    int n = std::snprintf(body.get(), 1200, "grant_type=refresh_token&client_id=");
    if (n <= 0 || static_cast<size_t>(n) >= 1200) return {"oauth-request-invalid", false};
    used = static_cast<size_t>(n);
    if (!append_form_encoded(client_id, body.get(), 1200, used)) return {"oauth-request-invalid", false};
    constexpr char refresh_separator[] = "&refresh_token=";
    constexpr size_t separator_length = sizeof(refresh_separator) - 1;
    if (used + separator_length >= 1200) return {"oauth-request-invalid", false};
    std::memcpy(body.get() + used, refresh_separator, separator_length);
    used += separator_length;
    body.get()[used] = '\0';
    if (!append_form_encoded(refresh_token, body.get(), 1200, used)) return {"oauth-request-invalid", false};
    size_t length = 0;
    int status = 0;
    const esp_err_t result = perform_agenda_http("https://api.todoist.com/oauth/access_token",
        HTTP_METHOD_POST, nullptr, nullptr, "application/x-www-form-urlencoded", body.get(), deadline_us,
        response.get(), PROVIDER_RESPONSE_BYTES, length, status);
    if (result != ESP_OK) {
        ESP_LOGW(TAG, "Todoist OAuth transport failed: err=%s http_status=%d response_bytes=%u",
                 esp_err_to_name(result), status, static_cast<unsigned>(length));
        return {"oauth-network-failed", true};
    }
    if (status == 400 || status == 401 || status == 403) {
        ESP_LOGW(TAG, "Todoist OAuth rejected credentials: http_status=%d", status);
        return {"reauthorize", false};
    }
    if (status != 200 || !length) {
        ESP_LOGW(TAG, "Todoist OAuth unexpected response: http_status=%d response_bytes=%u",
                 status, static_cast<unsigned>(length));
        return {"oauth-provider-failed", status >= 500};
    }
    cJSON *root = cJSON_ParseWithLength(response.get(), length);
    if (!root) return {"oauth-response-invalid", false};
    const cJSON *access = cJSON_GetObjectItemCaseSensitive(root, "access_token");
    const cJSON *rotated = cJSON_GetObjectItemCaseSensitive(root, "refresh_token");
    const bool refresh_valid = cJSON_IsString(rotated) && rotated->valuestring &&
        valid_todoist_refresh_token(rotated->valuestring);
    if (!refresh_valid) {
        if (cJSON_IsString(access) && access->valuestring)
            mbedtls_platform_zeroize(access->valuestring, std::strlen(access->valuestring));
        if (cJSON_IsString(rotated) && rotated->valuestring)
            mbedtls_platform_zeroize(rotated->valuestring, std::strlen(rotated->valuestring));
        cJSON_Delete(root);
        return {"reauthorize", false};
    }
    uint32_t expires_in = 0;
    bool valid = cJSON_IsString(access) && access->valuestring && std::strlen(access->valuestring) < 257 &&
        json_uint(root, "expires_in", 315360000, expires_in) && expires_in > 0;
    TodoistSensitiveBuffer<257> next_refresh;
    if (!next_refresh || !esp_ptr_external_ram(next_refresh.get())) valid = false;
    if (valid) {
        const size_t rotated_bytes = std::strlen(rotated->valuestring);
        if (rotated_bytes >= 257) valid = false;
        else std::memcpy(next_refresh.get(), rotated->valuestring, rotated_bytes + 1);
    }
    if (valid) valid = component::copy_bounded_text(access->valuestring, access_token);
    if (cJSON_IsString(access) && access->valuestring)
        mbedtls_platform_zeroize(access->valuestring, std::strlen(access->valuestring));
    if (cJSON_IsString(rotated) && rotated->valuestring)
        mbedtls_platform_zeroize(rotated->valuestring, std::strlen(rotated->valuestring));
    cJSON_Delete(root);
    if (!valid) {
        if (next_refresh) mbedtls_platform_zeroize(next_refresh.get(), 257);
        return {"oauth-response-invalid", false};
    }
    const esp_err_t persisted = persist_rotated_refresh_token(config_revision, next_refresh.get(), updated_revision);
    mbedtls_platform_zeroize(next_refresh.get(), 257);
    if (persisted != ESP_OK) {
        mbedtls_platform_zeroize(access_token, 257);
        return {"reauthorize", false};
    }
    if (!lifecycle_mutex || xSemaphoreTake(lifecycle_mutex, pdMS_TO_TICKS(250)) != pdTRUE) {
        mbedtls_platform_zeroize(access_token, 257);
        return {"component-busy", true};
    }
    auto *current = manager_agenda_export_locked();
    uint32_t current_revision = 0;
    const esp_err_t current_result = current
        ? component_config::copy_agenda(*current, current_revision) : ESP_ERR_NO_MEM;
    const bool current_matches = current_result == ESP_OK && current_revision == updated_revision &&
        current->settings.configured && current->settings.source == AgendaSourceMode::Todoist;
    if (current) clear_manager_agenda_export(current);
    if (!current_matches) {
        clear_todoist_access_cache_locked();
        xSemaphoreGive(lifecycle_mutex);
        mbedtls_platform_zeroize(access_token, 257);
        return {"config-changed", false};
    }
    clear_todoist_access_cache_locked();
    (void)component::copy_bounded_text(access_token, todoist_access_cache.token);
    todoist_access_cache.config_revision = updated_revision;
    todoist_access_cache.expires_at_utc = now_utc + expires_in;
    xSemaphoreGive(lifecycle_mutex);
    return {};
}

network::JobResult run_agenda_provider_poll(const network::Job &job, const char *prerequisite_error, void *) {
    if (prerequisite_error) return {prerequisite_error, false};
    if (job.payloadLength != sizeof(AgendaPollPayload)) return {"invalid-payload", false};
    AgendaPollPayload payload{};
    std::memcpy(&payload, job.payload, sizeof(payload));
    if (!valid_date(payload.date)) return {"invalid-date", false};
    char poll_date[11]{};
    if (!current_local_date(poll_date)) return {"time-not-synced", true};
    if (std::strcmp(poll_date, payload.date) != 0) return {"agenda-date-changed", true};
    AgendaSourceMode source = AgendaSourceMode::ManualHttp;
    TodoistCredentialScratch credentials{};
    esp_err_t result = copy_provider_config(payload.config_revision, source,
        credentials.client_id, credentials.provider_token);
    if (result != ESP_OK) return {result == ESP_ERR_NOT_FOUND ? "reauthorize" : "config-changed", false};
    uint32_t active_revision = payload.config_revision;
    if (source == AgendaSourceMode::Todoist) {
        network::JobResult token_result = refresh_todoist_access_token(credentials.client_id,
            credentials.provider_token, active_revision, job.deadlineUs, credentials.access_token, active_revision);
        if (token_result.error[0]) return token_result;
    } else if (!component::copy_bounded_text(credentials.provider_token, credentials.access_token)) {
        return {"reauthorize", false};
    }

    AgendaSnapshotScratch snapshot;
    if (!snapshot) return {"no-memory", false};
    ProviderAccumulator accumulator(payload.date, *snapshot, true);
    if (!accumulator.valid) return {"no-memory", false};
    network::JobResult provider_result = source == AgendaSourceMode::Dida365
        ? fetch_dida_direct(credentials.access_token, payload.date, job.deadlineUs, accumulator)
        : fetch_todoist_direct(credentials.access_token, payload.date, job.deadlineUs, accumulator);
    if (provider_result.error[0] && source == AgendaSourceMode::Todoist &&
        std::strcmp(provider_result.error, "reauthorize") == 0) {
        if (lifecycle_mutex && xSemaphoreTake(lifecycle_mutex, pdMS_TO_TICKS(250)) == pdTRUE) {
            clear_todoist_access_cache_locked();
            xSemaphoreGive(lifecycle_mutex);
        }
        mbedtls_platform_zeroize(credentials.access_token, sizeof(credentials.access_token));
        if (copy_provider_config(active_revision, source, credentials.client_id,
            credentials.provider_token) != ESP_OK) return {"config-changed", false};
        network::JobResult token_result = refresh_todoist_access_token(credentials.client_id, credentials.provider_token,
            active_revision, job.deadlineUs, credentials.access_token, active_revision);
        if (token_result.error[0]) return token_result;
        accumulator.reset();
        provider_result = fetch_todoist_direct(credentials.access_token, payload.date, job.deadlineUs, accumulator);
    }
    if (provider_result.error[0]) return provider_result;
    if (!current_local_date(poll_date) || std::strcmp(poll_date, payload.date) != 0)
        return {"agenda-date-changed", true};
    snapshot->revision = job.id;
    bool published = false;
    const char *history_error = nullptr;
    if (lifecycle_mutex && xSemaphoreTake(lifecycle_mutex, pdMS_TO_TICKS(250)) == pdTRUE) {
        AgendaComponentSettings current{};
        uint32_t current_revision = 0;
        if (manager_provider_active) {
            auto *current_config = manager_agenda_export_locked();
            if (current_config && component_config::copy_agenda(*current_config, current_revision) == ESP_OK)
                current = current_config->settings;
            if (current_config) clear_manager_agenda_export(current_config);
        } else {
            config_settings.read([&](const AgendaConfigStore &store, uint32_t revision) {
                current = settings_from_store(store);
                current_revision = revision;
            });
        }
        if (current.configured && current.source == source &&
            current_revision == active_revision && latest_data_ready) {
            history_error = apply_provider_daily_history_locked(source, payload.date, accumulator.index.get(),
                accumulator.count, snapshot->total_count, snapshot->pending_count, snapshot->completed_count);
            if (!history_error) {
                snapshot->overdue_count = std::min<uint16_t>(snapshot->overdue_count, snapshot->pending_count);
                snapshot->truncated = snapshot->total_count > snapshot->item_count;
                published = latest_data.publish(0, current_revision, *snapshot, component::Source::Http,
                    esp_timer_get_time(), PROVIDER_POLL_INTERVAL_MS * 2000LL);
            }
        }
        xSemaphoreGive(lifecycle_mutex);
    }
    std::memset(snapshot.get(), 0, sizeof(*snapshot));
    if (published) return {};
    return history_error ? network::JobResult{history_error, false}
                         : network::JobResult{"config-changed", false};
}

void complete_agenda_provider_poll(const network::Job &job, network::JobTerminal terminal,
                                   const network::JobResult &result, void *) {
    AgendaPollPayload payload{};
    const bool has_payload = job.payloadLength == sizeof(AgendaPollPayload);
    if (has_payload) std::memcpy(&payload, job.payload, sizeof(payload));
    if (lifecycle_mutex && xSemaphoreTake(lifecycle_mutex, pdMS_TO_TICKS(250)) == pdTRUE) {
        uint32_t current_revision = 0;
        if (manager_provider_active) {
            auto *current_config = manager_agenda_export_locked();
            if (current_config) {
                (void)component_config::copy_agenda(*current_config, current_revision);
                clear_manager_agenda_export(current_config);
            }
        } else {
            config_settings.read([&](const AgendaConfigStore &, uint32_t revision) { current_revision = revision; });
        }
        char today[11]{};
        const bool same_day = has_payload && current_local_date(today) && std::strcmp(today, payload.date) == 0;
        const bool owns_pending = provider_poll_pending && provider_poll_pending_job_id == job.id;
        if (owns_pending) {
            const uint32_t effective_revision = provider_poll_pending_revision;
            provider_poll_pending = false;
            provider_poll_pending_job_id = 0;
            provider_poll_pending_revision = 0;
            if (terminal != network::JobTerminal::Succeeded && has_payload &&
                effective_revision == current_revision && same_day && latest_data_ready) {
                latest_data.fail(0, effective_revision,
                    result.error[0] ? result.error : "provider-failed");
            }
            provider_next_poll_at_us = effective_revision == current_revision && same_day
                ? esp_timer_get_time() + static_cast<int64_t>(PROVIDER_POLL_INTERVAL_MS) * 1000
                : 0;
        }
        xSemaphoreGive(lifecycle_mutex);
    }
    component_runtime_notify(COMPONENT_EVENT_CONFIG_CHANGED);
}

__attribute__((noinline)) const char *collect_manual_daily_history_locked(
    const char *today, uint16_t &total_count, uint16_t &pending_count, uint16_t &completed_count) {
    ProviderIndexEntry observed[AGENDA_TODAY_MAX_ITEMS]{};
    size_t observed_count = 0;
    bool ids_valid = true;
    settings.read([&](const AgendaStore &store, uint32_t) {
        for (size_t index = 0; index < store.count; ++index) {
            const AgendaManualItem &item = store.records[index].item;
            if (item_expired(item, today) || day_ordinal(item.due_date) > day_ordinal(today)) continue;
            if (observed_count >= AGENDA_TODAY_MAX_ITEMS) { ids_valid = false; break; }
            char stable_id[33]{};
            auto &entry = observed[observed_count];
            ids_valid = provider_task_digest("manual_http", item.id, entry.digest, stable_id);
            if (!ids_valid) break;
            entry.used = 1;
            entry.reserved = item.completed ? 0 : 1;
            ++observed_count;
        }
    });
    if (!ids_valid) return "provider-response-invalid";
    return apply_provider_daily_history_locked(AgendaSourceMode::ManualHttp, today, observed, observed_count,
        total_count, pending_count, completed_count);
}

uint32_t agenda_runtime_job(void *, uint32_t) {
    if (!initialized || !runtime_registered) return 0;
    if (!lifecycle_mutex || xSemaphoreTake(lifecycle_mutex, 0) != pdTRUE) return 100;
    if ((!manager_provider_active && !config_loaded) || !latest_data_ready) {
        xSemaphoreGive(lifecycle_mutex);
        return 0;
    }

    AgendaComponentSettings config{};
    uint32_t revision = 0;
    bool provider_credentials_ready = false;
    if (manager_provider_active) {
        auto *manager_config = manager_agenda_export_locked();
        const esp_err_t copy_result = manager_config
            ? component_config::copy_agenda(*manager_config, revision) : ESP_ERR_NO_MEM;
        if (copy_result == ESP_OK) {
            config = manager_config->settings;
            const bool provider = manager_config->credential_kind == AgendaLegacyCredentialKind::Todoist ||
                manager_config->credential_kind == AgendaLegacyCredentialKind::Dida365;
            const bool common = provider && valid_todoist_refresh_token(manager_config->provider_token);
            provider_credentials_ready = common &&
                (config.source == AgendaSourceMode::Todoist
                    ? manager_config->credential_kind == AgendaLegacyCredentialKind::Todoist &&
                      valid_todoist_client_id(manager_config->todoist_client_id)
                    : config.source == AgendaSourceMode::Dida365 &&
                      manager_config->credential_kind == AgendaLegacyCredentialKind::Dida365 &&
                      manager_config->todoist_client_id[0] == '\0');
        }
        if (manager_config) clear_manager_agenda_export(manager_config);
        if (copy_result != ESP_OK) {
            xSemaphoreGive(lifecycle_mutex);
            return 1000;
        }
    } else {
        config_settings.read([&](const AgendaConfigStore &store, uint32_t value) {
            config = settings_from_store(store);
            const bool common = valid_todoist_refresh_token(store.dida_api_token);
            provider_credentials_ready = common &&
                (config.source == AgendaSourceMode::Todoist ? valid_todoist_client_id(store.todoist_client_id) :
                 config.source == AgendaSourceMode::Dida365 ? store.todoist_client_id[0] == '\0' : false);
            revision = value;
        });
    }
    if (!config.configured) {
        xSemaphoreGive(lifecycle_mutex);
        return 0;
    }
    if (config.source == AgendaSourceMode::ManualHttp) {
        if (!settings_loaded) { xSemaphoreGive(lifecycle_mutex); return 0; }
        settings.read([&](const AgendaStore &, uint32_t value) { revision = value; });
    }

    time_t utc{};
    tm local{};
    char today[11]{};
    int32_t microseconds = 0;
    if (!time_service_is_synchronized() || !time_service_get_utc(utc, microseconds) ||
        time_service_to_local(utc, AGENDA_TIME_ZONE, local) != ESP_OK ||
        std::strftime(today, sizeof(today), "%Y-%m-%d", &local) == 0) {
        latest_data.fail(0, revision, "time-not-synced");
        xSemaphoreGive(lifecycle_mutex);
        return UNSYNCED_RETRY_MS;
    }

    if (config.source == AgendaSourceMode::Todoist || config.source == AgendaSourceMode::Dida365) {
        const int64_t now_us = esp_timer_get_time();
        AgendaTodaySnapshot cached{};
        component::DataMeta meta{};
        (void)latest_data.copy(0, revision, cached, meta);
        if (cached.valid && valid_date(cached.date) && std::strcmp(cached.date, today) != 0) {
            latest_data.reset(0, revision);
            provider_last_poll_date[0] = '\0';
            provider_next_poll_at_us = 0;
            cached = {};
            meta = {};
        }
        const bool have_current_snapshot = meta.valid && cached.valid && valid_date(cached.date);
        const bool new_day = have_current_snapshot
            ? std::strcmp(cached.date, today) != 0
            : (!provider_last_poll_date[0] || std::strcmp(provider_last_poll_date, today) != 0);
        if (!provider_credentials_ready) {
            latest_data.fail(0, revision, "reauthorize");
            provider_next_poll_at_us = now_us + static_cast<int64_t>(PROVIDER_POLL_INTERVAL_MS) * 1000;
            xSemaphoreGive(lifecycle_mutex);
            return std::min(delay_to_midnight(local, microseconds), PROVIDER_POLL_INTERVAL_MS);
        }
        const bool poll_due = new_day || provider_next_poll_at_us <= now_us;
        network::Job job{};
        bool submit_job = false;
        uint32_t next_delay = delay_to_midnight(local, microseconds);
        if (poll_due && !provider_poll_pending) {
            provider_poll_pending = true;
            provider_next_poll_at_us = now_us + static_cast<int64_t>(PROVIDER_POLL_INTERVAL_MS) * 1000;
            job.id = provider_next_job_id++;
            if (job.id == 0) job.id = provider_next_job_id++;
            provider_poll_pending_job_id = job.id;
            provider_poll_pending_revision = revision;
            job.kind = network::JobKind::AgendaTodayPoll;
            job.priority = network::JobPriority::Background;
            job.maxAttempts = 1;
            job.requiresTimeSync = true;
            job.deadlineUs = now_us + PROVIDER_JOB_TIMEOUT_US;
            AgendaPollPayload payload{};
            payload.config_revision = revision;
            (void)component::copy_bounded_text(today, payload.date);
            (void)component::copy_bounded_text(today, provider_last_poll_date);
            job.payloadLength = static_cast<uint16_t>(sizeof(payload));
            std::memcpy(job.payload, &payload, sizeof(payload));
            submit_job = true;
        }
        if (provider_poll_pending) next_delay = std::min(next_delay, PROVIDER_POLL_INTERVAL_MS);
        else if (provider_next_poll_at_us > now_us) {
            const int64_t remaining_ms = (provider_next_poll_at_us - now_us + 999) / 1000;
            next_delay = std::min<uint32_t>(next_delay, static_cast<uint32_t>(std::min<int64_t>(remaining_ms, UINT32_MAX)));
        }
        xSemaphoreGive(lifecycle_mutex);
        if (submit_job) {
            const esp_err_t submitted = network::submit(job);
            if (submitted != ESP_OK) {
                if (lifecycle_mutex && xSemaphoreTake(lifecycle_mutex, pdMS_TO_TICKS(100)) == pdTRUE) {
                    if (provider_poll_pending_job_id == job.id) {
                        provider_poll_pending = false;
                        provider_poll_pending_job_id = 0;
                        provider_poll_pending_revision = 0;
                    }
                    provider_next_poll_at_us = esp_timer_get_time() + 60000000LL;
                    latest_data.fail(0, revision, "scheduler-busy");
                    xSemaphoreGive(lifecycle_mutex);
                }
                return std::min<uint32_t>(delay_to_midnight(local, microseconds), 60000);
            }
        }
        return next_delay;
    }

    bool cleanup_needed = false;
    uint32_t next_delay = delay_to_midnight(local, microseconds);
    uint16_t manual_total = 0, manual_pending = 0, manual_completed = 0;
    const char *manual_history_error = collect_manual_daily_history_locked(today,
        manual_total, manual_pending, manual_completed);
    if (manual_history_error) {
        latest_data.fail(0, revision, manual_history_error);
        xSemaphoreGive(lifecycle_mutex);
        return std::min<uint32_t>(next_delay, STORAGE_QUEUE_RETRY_MS);
    }
    latest_data.edit(0, revision, [&](AgendaTodaySnapshot &snapshot, component::DataMeta &meta) {
        std::memset(&snapshot, 0, sizeof(snapshot));
        snapshot.valid = true;
        snapshot.synchronized = true;
        (void)component::copy_bounded_text(today, snapshot.date);
        snapshot.revision = component::next_revision(meta.sequence);

        settings.read([&](const AgendaStore &store, uint32_t) {
            for (size_t index = 0; index < store.count; ++index) {
                const AgendaManualItem &item = store.records[index].item;
                if (item_expired(item, today)) {
                    cleanup_needed = true;
                    continue;
                }
                const int64_t due_day = day_ordinal(item.due_date);
                const int64_t today_day = day_ordinal(today);
                if (due_day > today_day) continue;
                if (snapshot.item_count >= AGENDA_TODAY_MAX_ITEMS) break;
                bool overdue = due_day < today_day;
                if (!item.completed && due_day == today_day && item.due_time[0]) {
                    int due_seconds = 0;
                    const int now_seconds = local.tm_hour * 3600 + local.tm_min * 60 + local.tm_sec;
                    if (parse_due_time_seconds(item.due_time, due_seconds) && due_seconds < now_seconds) overdue = true;
                }
                auto &target = snapshot.items[snapshot.item_count++];
                fill_snapshot_item(item, target, overdue);
                ++snapshot.total_count;
                if (item.completed) ++snapshot.completed_count;
                else {
                    ++snapshot.pending_count;
                    if (overdue) ++snapshot.overdue_count;
                    if (due_day == today_day && item.due_time[0]) {
                        int due_seconds = 0;
                        if (parse_due_time_seconds(item.due_time, due_seconds)) {
                            const int now_seconds = local.tm_hour * 3600 + local.tm_min * 60 + local.tm_sec;
                            if (due_seconds >= now_seconds)
                                next_delay = std::min(next_delay, static_cast<uint32_t>((due_seconds - now_seconds + 1) * 1000));
                        }
                    }
                }
            }
        });
        snapshot.total_count = manual_total;
        snapshot.pending_count = manual_pending;
        snapshot.completed_count = manual_completed;
        snapshot.truncated = snapshot.total_count > snapshot.item_count;
        sort_snapshot(snapshot);
        component::DataBuffer<AgendaTodaySnapshot, 1>::mark_observed(
            meta, component::Source::SystemTime, esp_timer_get_time(),
            static_cast<int64_t>(next_delay) * 1000);
    });

    if (cleanup_needed && !cleanup_pending) {
        const int64_t now_us = esp_timer_get_time();
        if (cleanup_retry_at_us <= now_us) {
            const esp_err_t submitted = component::settings_work_submit(&settings, cleanup_expired_items, nullptr);
            if (submitted == ESP_OK) cleanup_pending = true;
            else next_delay = std::min(next_delay, STORAGE_QUEUE_RETRY_MS);
        } else {
            const int64_t remaining_ms = std::max<int64_t>(1, (cleanup_retry_at_us - now_us + 999) / 1000);
            next_delay = std::min<uint32_t>(next_delay,
                static_cast<uint32_t>(std::min<int64_t>(remaining_ms, UINT32_MAX)));
        }
    }
    xSemaphoreGive(lifecycle_mutex);
    return next_delay;
}

esp_err_t cleanup_expired_items(void *) {
    if (!initialized || !lifecycle_mutex || xSemaphoreTake(lifecycle_mutex, pdMS_TO_TICKS(1000)) != pdTRUE)
        return ESP_ERR_TIMEOUT;
    cleanup_pending = false;
    if (!settings_loaded) {
        xSemaphoreGive(lifecycle_mutex);
        return ESP_OK;
    }
    time_t utc{};
    tm local{};
    char today[11]{};
    if (!current_local_time(utc, local, today)) {
        cleanup_retry_at_us = esp_timer_get_time() + static_cast<int64_t>(UNSYNCED_RETRY_MS) * 1000;
        cleanup_pending = false;
        component_runtime_notify(COMPONENT_EVENT_CONFIG_CHANGED);
        xSemaphoreGive(lifecycle_mutex);
        return ESP_ERR_INVALID_STATE;
    }
    AgendaStore *candidate = nullptr;
    esp_err_t result = copy_candidate_locked(candidate);
    if (result == ESP_OK && prune_store(*candidate, today)) {
        result = settings_after_change(*candidate);
        if (result == ESP_OK) {
            cleanup_failures = 0;
            cleanup_retry_at_us = 0;
        }
    } else if (result == ESP_OK) {
        cleanup_failures = 0;
        cleanup_retry_at_us = 0;
    }
    release_candidate(candidate);
    if (result != ESP_OK) {
        const size_t retry_count = sizeof(STORAGE_RETRY_MS) / sizeof(STORAGE_RETRY_MS[0]);
        const size_t index = std::min<size_t>(cleanup_failures, retry_count - 1);
        cleanup_retry_at_us = esp_timer_get_time() + static_cast<int64_t>(STORAGE_RETRY_MS[index]) * 1000;
        if (cleanup_failures < UINT8_MAX) ++cleanup_failures;
    }
    component_runtime_notify(COMPONENT_EVENT_CONFIG_CHANGED);
    xSemaphoreGive(lifecycle_mutex);
    return result;
}

bool decode_manual_item(const cJSON *json, AgendaManualItem &item) {
    const cJSON *id = cJSON_GetObjectItemCaseSensitive(json, "id");
    const cJSON *title = cJSON_GetObjectItemCaseSensitive(json, "title");
    const cJSON *date = cJSON_GetObjectItemCaseSensitive(json, "dueDate");
    const cJSON *time = cJSON_GetObjectItemCaseSensitive(json, "dueTime");
    const cJSON *completed = cJSON_GetObjectItemCaseSensitive(json, "completed");
    const cJSON *priority = cJSON_GetObjectItemCaseSensitive(json, "priority");
    if (!cJSON_IsString(id) || !id->valuestring || !cJSON_IsString(title) || !title->valuestring ||
        !cJSON_IsString(date) || !date->valuestring || !cJSON_IsString(time) || !time->valuestring ||
        !cJSON_IsBool(completed) || !cJSON_IsString(priority) || !priority->valuestring) return false;
    std::memset(&item, 0, sizeof(item));
    if (!component::copy_bounded_text(id->valuestring, item.id) ||
        !component::copy_bounded_text(title->valuestring, item.title) ||
        !component::copy_bounded_text(date->valuestring, item.due_date) ||
        !component::copy_bounded_text(time->valuestring, item.due_time) ||
        !valid_id(item.id) || !valid_text(item.title, AGENDA_TODAY_TITLE_MAX_BYTES) ||
        !valid_date(item.due_date) || !valid_time(item.due_time)) return false;
    if (std::strcmp(priority->valuestring, "high") == 0) item.highest_priority = 1;
    else if (std::strcmp(priority->valuestring, "normal") != 0) return false;
    item.completed = cJSON_IsTrue(completed) ? 1 : 0;
    const cJSON *completion = cJSON_GetObjectItemCaseSensitive(json, "completedAtUtc");
    if (completion && (!cJSON_IsNumber(completion) || completion->valuedouble < 0 ||
        completion->valuedouble > 4102444800.0 || static_cast<double>(static_cast<int64_t>(completion->valuedouble)) != completion->valuedouble))
        return false;
    item.completed_at_utc = completion ? static_cast<int64_t>(completion->valuedouble) : 0;
    if (!item.completed && item.completed_at_utc != 0) return false;
    return true;
}

void json_add_manual_item(cJSON *target, const AgendaManualItem &item) {
    (void)cJSON_AddStringToObject(target, "id", item.id);
    (void)cJSON_AddStringToObject(target, "title", item.title);
    (void)cJSON_AddStringToObject(target, "dueDate", item.due_date);
    (void)cJSON_AddStringToObject(target, "dueTime", item.due_time);
    (void)cJSON_AddStringToObject(target, "priority", item.highest_priority ? "high" : "normal");
    (void)cJSON_AddBoolToObject(target, "completed", item.completed != 0);
    (void)cJSON_AddNumberToObject(target, "completedAtUtc", static_cast<double>(item.completed_at_utc));
    (void)cJSON_AddStringToObject(target, "completedDate", item.completed_date);
}

void add_api_error(cJSON *response, const char *operation, esp_err_t result, const char *source = nullptr) {
    const char *error = result == ESP_ERR_INVALID_STATE && operation && std::strcmp(operation, "configure") == 0 ? "active-limit" :
        result == ESP_ERR_NOT_FOUND && operation && std::strcmp(operation, "configure") == 0 ?
            (source && std::strcmp(source, "dida365") == 0 ? "dida-auth-required" : "todoist-auth-required") :
        result == ESP_ERR_INVALID_ARG && operation && std::strcmp(operation, "dida-auth") == 0 ? "dida-credentials-invalid" :
        result == ESP_ERR_INVALID_ARG && operation && std::strcmp(operation, "todoist-auth") == 0 ? "todoist-credentials-invalid" :
        result == ESP_ERR_NO_MEM ? "capacity" :
        result == ESP_ERR_TIMEOUT ? "busy" :
        result == ESP_ERR_INVALID_STATE ? "source-locked" :
        result == ESP_ERR_NOT_FOUND ? "task-missing" :
        result == ESP_ERR_INVALID_SIZE ? "task-limit" :
        result == ESP_ERR_INVALID_ARG ? "invalid-config" : "storage";
    (void)cJSON_AddBoolToObject(response, "ok", false);
    (void)cJSON_AddStringToObject(response, "error", error);
    (void)cJSON_AddStringToObject(response, "op", operation);
}

esp_err_t agenda_config_handler(uint32_t, const uint8_t *input, ssize_t input_len,
                                uint8_t **output, ssize_t *output_len, void *) {
    if (!input || !output || !output_len || input_len <= 0 || static_cast<size_t>(input_len) > REQUEST_MAX_BYTES)
        return ESP_ERR_INVALID_ARG;
    *output = nullptr;
    *output_len = 0;
    cJSON *request = cJSON_ParseWithLength(reinterpret_cast<const char *>(input), static_cast<size_t>(input_len));
    if (!request || !cJSON_IsObject(request)) {
        cJSON_Delete(request);
        return ESP_ERR_INVALID_ARG;
    }
    const cJSON *op = cJSON_GetObjectItemCaseSensitive(request, "op");
    char operation[20]{};
    if (cJSON_IsString(op) && op->valuestring) std::strncpy(operation, op->valuestring, sizeof(operation) - 1);
    const char *requested_source = nullptr;
    esp_err_t result = ESP_ERR_INVALID_ARG;
    cJSON *response = cJSON_CreateObject();
    if (!response) {
        cJSON_Delete(request);
        return ESP_ERR_NO_MEM;
    }

    if (std::strcmp(operation, "settings") == 0) {
        AgendaComponentSettings config{};
        size_t count = 0;
        result = agenda_today_component_copy_settings(config, count);
        if (result == ESP_OK) {
            cJSON_AddBoolToObject(response, "ok", true);
            cJSON_AddStringToObject(response, "op", "settings");
            cJSON_AddBoolToObject(response, "configured", config.configured);
            cJSON_AddStringToObject(response, "source", source_name(config.source));
            cJSON_AddBoolToObject(response, "privacy", config.privacy);
            cJSON_AddStringToObject(response, "language", language_name(config.language));
            cJSON_AddNumberToObject(response, "count", static_cast<double>(count));
        }
    } else if (std::strcmp(operation, "list") == 0) {
        const cJSON *offset_json = cJSON_GetObjectItemCaseSensitive(request, "offset");
        const size_t offset = cJSON_IsNumber(offset_json) && offset_json->valuedouble >= 0 &&
            offset_json->valuedouble <= AGENDA_TODAY_MAX_ITEMS &&
            static_cast<double>(static_cast<size_t>(offset_json->valuedouble)) == offset_json->valuedouble
            ? static_cast<size_t>(offset_json->valuedouble) : 0;
        AgendaComponentSettings config{};
        AgendaManualItem item{};
        size_t count = 0;
        bool found = false;
        result = agenda_today_component_copy_manual_page(offset, config, &item, count, found);
        if (result == ESP_OK) {
            cJSON_AddBoolToObject(response, "ok", true);
            cJSON_AddStringToObject(response, "op", "list");
            cJSON_AddBoolToObject(response, "configured", config.configured);
            cJSON_AddStringToObject(response, "source", source_name(config.source));
            cJSON_AddBoolToObject(response, "privacy", config.privacy);
            cJSON_AddStringToObject(response, "language", language_name(config.language));
            cJSON_AddNumberToObject(response, "count", static_cast<double>(count));
            cJSON_AddNumberToObject(response, "offset", static_cast<double>(offset));
            cJSON *items = cJSON_AddArrayToObject(response, "items");
            if (!items) result = ESP_ERR_NO_MEM;
            else if (found) {
                cJSON *entry = cJSON_CreateObject();
                if (!entry) result = ESP_ERR_NO_MEM;
                else {
                    json_add_manual_item(entry, item);
                    if (!cJSON_AddItemToArray(items, entry)) {
                        cJSON_Delete(entry);
                        result = ESP_ERR_NO_MEM;
                    }
                }
            }
        }
        std::memset(&item, 0, sizeof(item));
    } else if (std::strcmp(operation, "configure") == 0) {
        const cJSON *source = cJSON_GetObjectItemCaseSensitive(request, "source");
        const cJSON *privacy = cJSON_GetObjectItemCaseSensitive(request, "privacy");
        const cJSON *language = cJSON_GetObjectItemCaseSensitive(request, "language");
        const cJSON *configured = cJSON_GetObjectItemCaseSensitive(request, "configured");
        AgendaComponentSettings config{};
        if (cJSON_IsString(source) && source->valuestring && cJSON_IsBool(privacy) &&
            cJSON_IsString(language) && language->valuestring && cJSON_IsBool(configured) &&
            decode_source(source->valuestring, config.source) && decode_language(language->valuestring, config.language)) {
            requested_source = source->valuestring;
            config.configured = cJSON_IsTrue(configured);
            config.privacy = cJSON_IsTrue(privacy);
            result = agenda_today_component_set_settings(config);
        }
    } else if (std::strcmp(operation, "todoist-auth") == 0) {
        const cJSON *client_id = cJSON_GetObjectItemCaseSensitive(request, "clientId");
        const cJSON *refresh_token = cJSON_GetObjectItemCaseSensitive(request, "refreshToken");
        if (cJSON_IsString(client_id) && client_id->valuestring &&
            cJSON_IsString(refresh_token) && refresh_token->valuestring) {
            result = agenda_today_component_set_todoist_credentials(client_id->valuestring, refresh_token->valuestring);
            mbedtls_platform_zeroize(refresh_token->valuestring, std::strlen(refresh_token->valuestring));
        }
    } else if (std::strcmp(operation, "dida-auth") == 0) {
        const cJSON *api_token = cJSON_GetObjectItemCaseSensitive(request, "apiToken");
        if (cJSON_IsString(api_token) && api_token->valuestring) {
            result = agenda_today_component_set_dida_credentials(api_token->valuestring);
            mbedtls_platform_zeroize(api_token->valuestring, std::strlen(api_token->valuestring));
        }
    } else if (std::strcmp(operation, "upsert") == 0) {
        AgendaManualItem item{};
        result = decode_manual_item(request, item) ? agenda_today_component_upsert(item) : ESP_ERR_INVALID_ARG;
        std::memset(&item, 0, sizeof(item));
    } else if (std::strcmp(operation, "delete") == 0) {
        const cJSON *id = cJSON_GetObjectItemCaseSensitive(request, "id");
        result = cJSON_IsString(id) && id->valuestring ? agenda_today_component_delete(id->valuestring) : ESP_ERR_INVALID_ARG;
    }

    if (result != ESP_OK) {
        cJSON_Delete(response);
        response = cJSON_CreateObject();
        if (!response) {
            cJSON_Delete(request);
            return ESP_ERR_NO_MEM;
        }
        add_api_error(response, operation, result, requested_source);
    } else if (result == ESP_OK && std::strcmp(operation, "list") != 0) {
        cJSON_AddBoolToObject(response, "ok", true);
        cJSON_AddStringToObject(response, "op", operation);
    }
    cJSON_Delete(request);
    char *serialized = cJSON_PrintUnformatted(response);
    cJSON_Delete(response);
    if (!serialized) return ESP_ERR_NO_MEM;
    size_t length = std::strlen(serialized);
    if (length > RESPONSE_MAX_BYTES) {
        cJSON_free(serialized);
        return ESP_ERR_INVALID_SIZE;
    }
    *output = reinterpret_cast<uint8_t *>(serialized);
    *output_len = static_cast<ssize_t>(length);
    return ESP_OK;
}

} // namespace

esp_err_t agenda_today_component_init() {
    if (initialized) return ESP_ERR_INVALID_STATE;
    size_t stored_bytes = 0;
    bool found = false;
    esp_err_t result = component::settings_blob_size(CONFIG_NVS_KEY, stored_bytes, found);
    if (result != ESP_OK) return result;
    if (found) {
        result = config_settings.load_bounded_migrating(CONFIG_NVS_KEY,
            sizeof(AgendaConfigStoreV1), migrate_config_store);
        if (result != ESP_OK) return result;
        config_loaded = true;
    }
    AgendaComponentSettings initial{};
    if (config_loaded) config_settings.read([&](const AgendaConfigStore &store, uint32_t) {
        initial = settings_from_store(store);
    });
    if (initial.configured && initial.source == AgendaSourceMode::ManualHttp) {
        result = ensure_loaded_locked();
        if (result != ESP_OK) {
            if (config_loaded) { (void)config_settings.unload(); config_loaded = false; }
            return result;
        }
    }
    initialized = true;
    result = network::register_handler(network::JobKind::AgendaTodayPoll,
        run_agenda_provider_poll, complete_agenda_provider_poll, nullptr);
    if (result != ESP_OK) {
        initialized = false;
        if (settings_loaded) { (void)settings.unload(); settings_loaded = false; }
        if (config_loaded) { (void)config_settings.unload(); config_loaded = false; }
        return result;
    }
    result = component::active_workset_register(component::ActiveKind::Agenda, initial.configured ? 1 : 0);
    if (result != ESP_OK) {
        initialized = false;
        if (settings_loaded) { (void)settings.unload(); settings_loaded = false; }
        if (config_loaded) { (void)config_settings.unload(); config_loaded = false; }
        return result;
    }
    if (initial.configured) {
        result = prepare_manual_runtime_locked();
        if (result != ESP_OK) {
            initialized = false;
            (void)component_runtime_unregister(agenda_runtime_job, nullptr);
            runtime_registered = false;
            if (latest_data_ready) { latest_data.release(); latest_data_ready = false; }
            (void)component::active_workset_replace(component::ActiveKind::Agenda, 0, [] { return ESP_OK; });
            if (settings_loaded) { (void)settings.unload(); settings_loaded = false; }
            if (config_loaded) { (void)config_settings.unload(); config_loaded = false; }
            return result;
        }
        uint32_t revision = 0;
        if (initial.source == AgendaSourceMode::ManualHttp)
            settings.read([&](const AgendaStore &, uint32_t value) { revision = value; });
        else config_settings.read([&](const AgendaConfigStore &, uint32_t value) { revision = value; });
        latest_data.reset(0, revision);
    } else if (!initial.configured && config_loaded) {
        (void)config_settings.unload();
        config_loaded = false;
    }
    size_t item_count = 0;
    if (settings_loaded) settings.read([&](const AgendaStore &store, uint32_t) { item_count = store.count; });
    ESP_LOGI(TAG, "Agenda component ready: configured=%u source=%s items=%u max_items=%u",
             initial.configured, source_name(initial.source),
             static_cast<unsigned>(item_count), static_cast<unsigned>(AGENDA_TODAY_MAX_ITEMS));
    return ESP_OK;
}

esp_err_t agenda_today_component_sync_manager_config() {
    if (!initialized || !component_config::ready()) return ESP_ERR_INVALID_STATE;
    if (!lifecycle_mutex || xSemaphoreTake(lifecycle_mutex, pdMS_TO_TICKS(1000)) != pdTRUE)
        return ESP_ERR_TIMEOUT;

    auto *snapshot = manager_agenda_export_locked();
    if (!snapshot) {
        xSemaphoreGive(lifecycle_mutex);
        return ESP_ERR_NO_MEM;
    }
    uint32_t revision = 0;
    esp_err_t result = component_config::copy_agenda(*snapshot, revision);
    const bool provider_configured = result == ESP_OK && snapshot->settings.configured &&
        (snapshot->settings.source == AgendaSourceMode::Todoist ||
         snapshot->settings.source == AgendaSourceMode::Dida365);
    const AgendaSourceMode source = snapshot->settings.source;

    if (result == ESP_OK && provider_configured) {
        const bool had_runtime = runtime_registered;
        result = prepare_manual_runtime_locked();
        if (result == ESP_OK) {
            result = component::active_workset_replace(component::ActiveKind::Agenda, 1, [] { return ESP_OK; });
        }
        if (result == ESP_OK) {
            if (!manager_provider_active || manager_provider_revision != revision ||
                manager_provider_source != source) {
                latest_data.reset(0, revision);
                provider_poll_pending = false;
                provider_poll_pending_job_id = 0;
                provider_poll_pending_revision = 0;
                provider_last_poll_date[0] = '\0';
                provider_next_poll_at_us = 0;
                clear_todoist_access_cache_locked();
            }
            manager_provider_active = true;
            manager_provider_revision = revision;
            manager_provider_source = source;
        } else if (!had_runtime && runtime_registered) {
            (void)component_runtime_unregister(agenda_runtime_job, nullptr);
            runtime_registered = false;
            if (latest_data_ready) {
                latest_data.release();
                latest_data_ready = false;
            }
        }
    } else if (result == ESP_OK && manager_provider_active) {
        result = component::active_workset_replace(component::ActiveKind::Agenda, 0, [] { return ESP_OK; });
        if (result == ESP_OK) {
            if (runtime_registered) {
                (void)component_runtime_unregister(agenda_runtime_job, nullptr);
                runtime_registered = false;
            }
            if (latest_data_ready) {
                latest_data.release();
                latest_data_ready = false;
            }
            provider_poll_pending = false;
            provider_poll_pending_job_id = 0;
            provider_poll_pending_revision = 0;
            provider_last_poll_date[0] = '\0';
            provider_next_poll_at_us = 0;
            manager_provider_active = false;
            manager_provider_revision = 0;
            manager_provider_source = AgendaSourceMode::ManualHttp;
            clear_todoist_access_cache_locked();
        }
    }

    clear_manager_agenda_export(snapshot);
    xSemaphoreGive(lifecycle_mutex);
    return result;
}

bool agenda_today_component_ready() { return initialized; }

esp_err_t agenda_today_component_set_settings(const AgendaComponentSettings &next_config) {
    if (!initialized || next_config.source > AgendaSourceMode::Dida365 || next_config.language > AgendaLanguage::English)
        return ESP_ERR_INVALID_ARG;
    if (!lifecycle_mutex || xSemaphoreTake(lifecycle_mutex, pdMS_TO_TICKS(1000)) != pdTRUE) return ESP_ERR_TIMEOUT;
    const bool had_config = config_loaded;
    const bool had_store = settings_loaded;
    const bool had_runtime = runtime_registered;
    const bool target_manual = next_config.configured && next_config.source == AgendaSourceMode::ManualHttp;
    const bool target_runtime = next_config.configured && next_config.source != AgendaSourceMode::ManualHttp;
    AgendaSourceMode previous_source = AgendaSourceMode::ManualHttp;
    bool previous_configured = false;
    esp_err_t result = ensure_config_loaded_locked();
    if (result == ESP_OK && target_manual) result = ensure_loaded_locked();
    if (result == ESP_OK) config_settings.read([&](const AgendaConfigStore &store, uint32_t) {
        previous_source = static_cast<AgendaSourceMode>(store.source);
        previous_configured = store.configured != 0;
    });
    if (result == ESP_OK && next_config.configured &&
        (next_config.source == AgendaSourceMode::Todoist || next_config.source == AgendaSourceMode::Dida365)) {
        bool provider_credentials_ready = false;
        config_settings.read([&](const AgendaConfigStore &store, uint32_t) {
            provider_credentials_ready = valid_todoist_refresh_token(store.dida_api_token) &&
                (next_config.source == AgendaSourceMode::Todoist ? valid_todoist_client_id(store.todoist_client_id) :
                 store.todoist_client_id[0] == '\0');
        });
        if (!provider_credentials_ready) result = ESP_ERR_NOT_FOUND;
    }
    if (result == ESP_OK && target_runtime && !runtime_registered) result = prepare_manual_runtime_locked();
    if (result == ESP_OK) {
        AgendaConfigStore candidate{};
        config_settings.read([&](const AgendaConfigStore &store, uint32_t) { candidate = store; });
        candidate.configured = next_config.configured ? 1 : 0;
        candidate.source = static_cast<uint8_t>(next_config.source);
        candidate.privacy = next_config.privacy ? 1 : 0;
        candidate.language = static_cast<uint8_t>(next_config.language);
        bool changed = false;
        result = component::active_workset_replace(component::ActiveKind::Agenda,
            next_config.configured ? 1 : 0,
            [&]() { return config_settings.replace_bounded(candidate,
                next_config.configured ? sizeof(AgendaConfigStore) : 0, changed,
                !next_config.configured, [](const AgendaConfigStore &, uint32_t) {}); });
        mbedtls_platform_zeroize(&candidate, sizeof(candidate));
    }
    if (result == ESP_OK) {
        if (!previous_configured || !next_config.configured || previous_source != next_config.source)
            reset_provider_daily_history_locked(true);
        if (!next_config.configured || next_config.source != AgendaSourceMode::Todoist)
            clear_todoist_access_cache_locked();
        if (target_runtime) {
            uint32_t revision = 0;
            if (next_config.source == AgendaSourceMode::ManualHttp)
                settings.read([&](const AgendaStore &, uint32_t value) { revision = value; });
            else config_settings.read([&](const AgendaConfigStore &, uint32_t value) { revision = value; });
            latest_data.reset(0, revision);
            provider_next_poll_at_us = 0;
            provider_last_poll_date[0] = '\0';
            if (next_config.source != AgendaSourceMode::ManualHttp && settings_loaded) {
                const esp_err_t unload = settings.unload();
                if (unload == ESP_OK) settings_loaded = false;
                else result = unload;
            }
            notify_runtime();
        } else {
            if (runtime_registered) {
                (void)component_runtime_unregister(agenda_runtime_job, nullptr);
                runtime_registered = false;
            }
            if (latest_data_ready) {
                latest_data.release();
                latest_data_ready = false;
            }
            if (settings_loaded) {
                const esp_err_t unload = settings.unload();
                if (unload == ESP_OK) settings_loaded = false;
                else result = unload;
            }
            if (!next_config.configured && config_loaded) {
                const esp_err_t unload = config_settings.unload();
                if (unload == ESP_OK) config_loaded = false;
                else if (result == ESP_OK) result = unload;
            }
        }
    } else {
        if (!had_runtime && runtime_registered) {
            (void)component_runtime_unregister(agenda_runtime_job, nullptr);
            runtime_registered = false;
            if (latest_data_ready) { latest_data.release(); latest_data_ready = false; }
        }
        if (!had_store && settings_loaded) {
            if (settings.unload() == ESP_OK) settings_loaded = false;
        }
        if (!had_config && config_loaded) {
            if (config_settings.unload() == ESP_OK) config_loaded = false;
        }
    }
    xSemaphoreGive(lifecycle_mutex);
    return result;
}

esp_err_t agenda_today_component_set_todoist_credentials(const char *client_id,
                                                         const char *refresh_token) {
    if (!initialized || !client_id || !refresh_token) return ESP_ERR_INVALID_ARG;
    const bool clearing = !client_id[0] && !refresh_token[0];
    if (!clearing && (!valid_todoist_client_id(client_id) ||
        !valid_todoist_refresh_token(refresh_token)))
        return ESP_ERR_INVALID_ARG;
    if (!lifecycle_mutex || xSemaphoreTake(lifecycle_mutex, pdMS_TO_TICKS(1000)) != pdTRUE)
        return ESP_ERR_TIMEOUT;
    esp_err_t result = ensure_config_loaded_locked();
    AgendaConfigStore candidate{};
    if (result == ESP_OK) config_settings.read([&](const AgendaConfigStore &store, uint32_t) { candidate = store; });
    if (result == ESP_OK) {
        std::memset(candidate.gateway_base_url, 0, sizeof(candidate.gateway_base_url));
        std::memset(candidate.todoist_client_id, 0, sizeof(candidate.todoist_client_id));
        std::memset(candidate.todoist_refresh_token, 0, sizeof(candidate.todoist_refresh_token));
        if (!clearing && (!component::copy_bounded_text(client_id, candidate.todoist_client_id) ||
            !component::copy_bounded_text(refresh_token, candidate.todoist_refresh_token))) result = ESP_ERR_INVALID_SIZE;
    }
    if (result == ESP_OK) {
        bool changed = false;
        result = config_settings.replace_bounded(candidate, sizeof(candidate), changed, false,
            [](const AgendaConfigStore &, uint32_t) {});
        if (result == ESP_OK && changed) {
            reset_provider_daily_history_locked(true);
            clear_todoist_access_cache_locked();
            AgendaComponentSettings config{};
            uint32_t revision = 0;
            config_settings.read([&](const AgendaConfigStore &store, uint32_t value) {
                config = settings_from_store(store);
                revision = value;
            });
            if (config.configured && config.source == AgendaSourceMode::Todoist && latest_data_ready)
                latest_data.reset(0, revision);
            provider_next_poll_at_us = 0;
            provider_last_poll_date[0] = '\0';
            notify_runtime();
        }
    }
    std::memset(&candidate, 0, sizeof(candidate));
    xSemaphoreGive(lifecycle_mutex);
    return result;
}

esp_err_t agenda_today_component_set_dida_credentials(const char *api_token) {
    if (!initialized || !api_token) return ESP_ERR_INVALID_ARG;
    const bool clearing = !api_token[0];
    if (!clearing && !valid_dida_api_token(api_token))
        return ESP_ERR_INVALID_ARG;
    if (!lifecycle_mutex || xSemaphoreTake(lifecycle_mutex, pdMS_TO_TICKS(1000)) != pdTRUE)
        return ESP_ERR_TIMEOUT;
    esp_err_t result = ensure_config_loaded_locked();
    AgendaConfigStore candidate{};
    if (result == ESP_OK) config_settings.read([&](const AgendaConfigStore &store, uint32_t) { candidate = store; });
    if (result == ESP_OK) {
        std::memset(candidate.gateway_base_url, 0, sizeof(candidate.gateway_base_url));
        std::memset(candidate.todoist_client_id, 0, sizeof(candidate.todoist_client_id));
        std::memset(candidate.dida_api_token, 0, sizeof(candidate.dida_api_token));
        if (!clearing && !component::copy_bounded_text(api_token, candidate.dida_api_token)) result = ESP_ERR_INVALID_SIZE;
    }
    if (result == ESP_OK) {
        bool changed = false;
        result = config_settings.replace_bounded(candidate, sizeof(candidate), changed, false,
            [](const AgendaConfigStore &, uint32_t) {});
        if (result == ESP_OK && changed) {
            reset_provider_daily_history_locked(true);
            clear_todoist_access_cache_locked();
            AgendaComponentSettings config{};
            uint32_t revision = 0;
            config_settings.read([&](const AgendaConfigStore &store, uint32_t value) {
                config = settings_from_store(store);
                revision = value;
            });
            if (config.configured && (config.source == AgendaSourceMode::Todoist ||
                config.source == AgendaSourceMode::Dida365) && latest_data_ready)
                latest_data.reset(0, revision);
            provider_next_poll_at_us = 0;
            provider_last_poll_date[0] = '\0';
            notify_runtime();
        }
    }
    mbedtls_platform_zeroize(&candidate, sizeof(candidate));
    xSemaphoreGive(lifecycle_mutex);
    return result;
}

esp_err_t agenda_today_component_upsert(const AgendaManualItem &input) {
    if (!initialized || !valid_id(input.id) || !valid_text(input.title, AGENDA_TODAY_TITLE_MAX_BYTES) ||
        !valid_date(input.due_date) || !valid_time(input.due_time) || input.completed > 1 ||
        input.highest_priority > 1) return ESP_ERR_INVALID_ARG;
    if (!lifecycle_mutex || xSemaphoreTake(lifecycle_mutex, pdMS_TO_TICKS(1000)) != pdTRUE) return ESP_ERR_TIMEOUT;
    AgendaStore *candidate = nullptr;
    esp_err_t result = ensure_config_loaded_locked();
    AgendaComponentSettings config{};
    if (result == ESP_OK) config_settings.read([&](const AgendaConfigStore &store, uint32_t) {
        config = settings_from_store(store);
    });
    if (result == ESP_OK && (!config.configured || config.source != AgendaSourceMode::ManualHttp))
        result = ESP_ERR_INVALID_STATE;
    if (result == ESP_OK) result = copy_candidate_locked(candidate);
    time_t utc{};
    tm local{};
    char today[11]{};
    if (result == ESP_OK && !current_local_time(utc, local, today) && input.completed)
        result = ESP_ERR_INVALID_STATE;
    if (result == ESP_OK && today[0]) (void)prune_store(*candidate, today);
    if (result == ESP_OK) {
        size_t target = 0;
        while (target < candidate->count && std::strcmp(candidate->records[target].item.id, input.id) != 0) ++target;
        if (target == candidate->count && candidate->count >= AGENDA_TODAY_MAX_ITEMS) result = ESP_ERR_INVALID_SIZE;
        else {
            AgendaManualItem next = input;
            if (input.completed) {
                if (target < candidate->count && candidate->records[target].item.completed) {
                    next.completed_at_utc = candidate->records[target].item.completed_at_utc;
                    (void)component::copy_bounded_text(candidate->records[target].item.completed_date, next.completed_date);
                } else {
                    if (!current_local_time(utc, local, today) ||
                        std::strftime(next.completed_date, sizeof(next.completed_date), "%Y-%m-%d", &local) == 0) {
                        result = ESP_ERR_INVALID_STATE;
                    } else next.completed_at_utc = static_cast<int64_t>(utc);
                }
            } else {
                next.completed_at_utc = 0;
                next.completed_date[0] = '\0';
            }
            if (result == ESP_OK) {
                StoredAgendaItem record{};
                record.item = next;
                record.used = 1;
                candidate->records[target] = record;
                if (target == candidate->count) ++candidate->count;
                result = settings_after_change(*candidate);
            }
            std::memset(&next, 0, sizeof(next));
        }
    }
    release_candidate(candidate);
    xSemaphoreGive(lifecycle_mutex);
    return result;
}

esp_err_t agenda_today_component_delete(const char *id) {
    if (!initialized || !valid_id(id)) return ESP_ERR_INVALID_ARG;
    if (!lifecycle_mutex || xSemaphoreTake(lifecycle_mutex, pdMS_TO_TICKS(1000)) != pdTRUE) return ESP_ERR_TIMEOUT;
    AgendaStore *candidate = nullptr;
    esp_err_t result = ensure_config_loaded_locked();
    AgendaComponentSettings config{};
    if (result == ESP_OK) config_settings.read([&](const AgendaConfigStore &store, uint32_t) {
        config = settings_from_store(store);
    });
    if (result == ESP_OK && (!config.configured || config.source != AgendaSourceMode::ManualHttp))
        result = ESP_ERR_INVALID_STATE;
    if (result == ESP_OK) result = copy_candidate_locked(candidate);
    if (result == ESP_OK) {
        size_t target = 0;
        while (target < candidate->count && std::strcmp(candidate->records[target].item.id, id) != 0) ++target;
        if (target == candidate->count) result = ESP_ERR_NOT_FOUND;
        else {
            for (size_t index = target; index + 1 < candidate->count; ++index)
                candidate->records[index] = candidate->records[index + 1];
            --candidate->count;
            std::memset(&candidate->records[candidate->count], 0, sizeof(candidate->records[0]));
            result = settings_after_change(*candidate);
        }
    }
    release_candidate(candidate);
    xSemaphoreGive(lifecycle_mutex);
    return result;
}

esp_err_t agenda_today_component_copy_manual_page(size_t offset, AgendaComponentSettings &config,
                                                  AgendaManualItem *item, size_t &count, bool &found) {
    config = {};
    count = 0;
    found = false;
    if (!initialized || offset > AGENDA_TODAY_MAX_ITEMS) return ESP_ERR_INVALID_ARG;
    if (!lifecycle_mutex || xSemaphoreTake(lifecycle_mutex, pdMS_TO_TICKS(1000)) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }
    auto *snapshot = manager_agenda_export_locked();
    if (!snapshot) { xSemaphoreGive(lifecycle_mutex); return ESP_ERR_NO_MEM; }
    uint32_t revision = 0;
    esp_err_t result = component_config::copy_agenda(*snapshot, revision);
    (void)revision;
    if (result == ESP_OK) config = snapshot->settings;
    if (result == ESP_OK && (!config.configured || config.source != AgendaSourceMode::ManualHttp))
        result = ESP_ERR_INVALID_STATE;
    if (result == ESP_OK) {
        count = snapshot->manual_item_count;
        if (offset < snapshot->manual_item_count && item) {
            *item = snapshot->manual_items[offset];
            found = true;
        }
    }
    clear_manager_agenda_export(snapshot);
    xSemaphoreGive(lifecycle_mutex);
    return result;
}

esp_err_t agenda_today_component_copy_settings(AgendaComponentSettings &config, size_t &count) {
    config = {};
    count = 0;
    if (!initialized) return ESP_ERR_INVALID_STATE;
    if (!lifecycle_mutex || xSemaphoreTake(lifecycle_mutex, pdMS_TO_TICKS(250)) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }
    auto *snapshot = manager_agenda_export_locked();
    if (!snapshot) { xSemaphoreGive(lifecycle_mutex); return ESP_ERR_NO_MEM; }
    uint32_t revision = 0;
    esp_err_t result = component_config::copy_agenda(*snapshot, revision);
    (void)revision;
    if (result == ESP_OK) {
        config = snapshot->settings;
        count = config.configured && config.source == AgendaSourceMode::ManualHttp
            ? snapshot->manual_item_count : 0;
    }
    clear_manager_agenda_export(snapshot);
    xSemaphoreGive(lifecycle_mutex);
    return result;
}

esp_err_t agenda_today_component_copy_views(AgendaTodayComponentView *views, size_t capacity, size_t &count) {
    if (!initialized || (!views && capacity != 0)) return ESP_ERR_INVALID_ARG;
    count = 0;
    char today[11]{};
    const bool today_valid = current_local_date(today);
    if (!lifecycle_mutex || xSemaphoreTake(lifecycle_mutex, pdMS_TO_TICKS(250)) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }
    auto *snapshot = manager_agenda_export_locked();
    if (!snapshot) { xSemaphoreGive(lifecycle_mutex); return ESP_ERR_NO_MEM; }
    uint32_t config_revision = 0;
    esp_err_t result = component_config::copy_agenda(*snapshot, config_revision);
    if (result != ESP_OK) {
        clear_manager_agenda_export(snapshot);
        xSemaphoreGive(lifecycle_mutex);
        return result;
    }
    const AgendaComponentSettings &config = snapshot->settings;
    const uint32_t revision = config.source == AgendaSourceMode::ManualHttp
        ? snapshot->manual_store_revision : config_revision;
    const bool available = config.configured && latest_data_ready;
    if (available && !views) count = 1;
    else if (available && capacity < 1) {
        clear_manager_agenda_export(snapshot);
        xSemaphoreGive(lifecycle_mutex);
        return ESP_ERR_INVALID_SIZE;
    } else if (available) {
        std::memset(views, 0, sizeof(AgendaTodayComponentView) * capacity);
        (void)component::copy_bounded_text("agenda_today", views[0].id);
        views[0].settings = config;
        (void)latest_data.copy(0, revision, views[0].data, views[0].meta);
        if (config.source != AgendaSourceMode::ManualHttp &&
            (!today_valid || !views[0].data.valid || std::strcmp(views[0].data.date, today) != 0)) {
            views[0].data = {};
            views[0].meta = {};
        }
        count = 1;
    }
    clear_manager_agenda_export(snapshot);
    xSemaphoreGive(lifecycle_mutex);
    return result;
}

esp_err_t agenda_today_component_export_legacy(AgendaTodayLegacyExport &out) {
    mbedtls_platform_zeroize(&out, sizeof(out));
    out.unsupported_fields = AGENDA_LEGACY_EXPORT_UNSUPPORTED_GATEWAY_URL;
    if (!initialized) return ESP_ERR_INVALID_STATE;
    if (!lifecycle_mutex || xSemaphoreTake(lifecycle_mutex, pdMS_TO_TICKS(1000)) != pdTRUE)
        return ESP_ERR_TIMEOUT;

    const bool had_config = config_loaded;
    const bool had_store = settings_loaded;
    esp_err_t result = ensure_config_loaded_locked();
    if (result == ESP_OK) result = ensure_loaded_locked();
    bool unsupported_unclassified_credential = false;
    if (result == ESP_OK) {
        config_settings.read([&](const AgendaConfigStore &store, uint32_t revision) {
            out.settings = settings_from_store(store);
            out.config_present = store.configured != 0;
            out.config_revision = revision;
            std::memcpy(out.legacy_gateway_base_url, store.gateway_base_url,
                        sizeof(out.legacy_gateway_base_url));
            const bool has_token = store.dida_api_token[0] != '\0';
            const bool has_todoist_client = store.todoist_client_id[0] != '\0';
            std::memcpy(out.todoist_client_id, store.todoist_client_id, sizeof(out.todoist_client_id));
            std::memcpy(out.provider_token, store.dida_api_token, sizeof(out.provider_token));
            if (!has_token && !has_todoist_client) {
                out.credential_kind = AgendaLegacyCredentialKind::None;
            } else if (store.source == static_cast<uint8_t>(AgendaSourceMode::Todoist)) {
                out.credential_kind = AgendaLegacyCredentialKind::Todoist;
            } else if (store.source == static_cast<uint8_t>(AgendaSourceMode::Dida365)) {
                out.credential_kind = AgendaLegacyCredentialKind::Dida365;
            } else {
                // The stored union has no provider tag independent of source.
                // Preserve the bytes but never label them as Todoist or Dida.
                out.credential_kind = AgendaLegacyCredentialKind::UnsupportedUnclassified;
                unsupported_unclassified_credential = true;
            }
        });
    }
    if (result == ESP_OK) {
        settings.read([&](const AgendaStore &store, uint32_t revision) {
            if (store.count > AGENDA_TODAY_MAX_ITEMS) {
                result = ESP_ERR_INVALID_STATE;
                return;
            }
            out.manual_store_present = store.count != 0;
            out.manual_store_revision = revision;
            out.manual_store_configured = store.configured;
            out.manual_store_source = store.source;
            out.manual_store_privacy = store.privacy;
            out.manual_store_language = store.language;
            out.manual_item_count = store.count;
            for (size_t i = 0; i < store.count; ++i) {
                if (!store.records[i].used) {
                    result = ESP_ERR_INVALID_STATE;
                    return;
                }
                out.manual_items[i] = store.records[i].item;
            }
        });
    }

    if (!had_store && settings_loaded) {
        const esp_err_t unload = settings.unload();
        if (unload == ESP_OK) settings_loaded = false;
        else if (result == ESP_OK) result = unload;
    }
    if (!had_config && config_loaded) {
        const esp_err_t unload = config_settings.unload();
        if (unload == ESP_OK) config_loaded = false;
        else if (result == ESP_OK) result = unload;
    }
    xSemaphoreGive(lifecycle_mutex);

    if (result != ESP_OK) {
        mbedtls_platform_zeroize(&out, sizeof(out));
        return result;
    }
    return unsupported_unclassified_credential ? ESP_ERR_NOT_SUPPORTED : ESP_OK;
}

esp_err_t register_agenda_today_config_endpoint() {
    return initialized ? wifi_prov_mgr_endpoint_register("agenda-config", agenda_config_handler, nullptr)
                       : ESP_ERR_INVALID_STATE;
}
