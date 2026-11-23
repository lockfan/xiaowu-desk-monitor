#include "gmail_unread_component.hpp"

#include "bounded_text.hpp"
#include "component_config_manager.hpp"
#include "component_runtime.hpp"
#include "cJSON.h"
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "mbedtls/platform_util.h"
#include "network_buffer.hpp"
#include "network_scheduler.hpp"
#include "time_service.hpp"
#include "wifi_provisioning/manager.h"

#include "provider_origin.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <type_traits>

namespace {
constexpr char TAG[] = "gmail-unread";
constexpr char NVS_KEY[] = "gmail_v1";
constexpr uint32_t STORE_MAGIC = 0x474D4C31; // GML1
constexpr uint16_t STORE_VERSION = 2;
constexpr uint32_t POLL_INTERVAL_MS = 300000;
constexpr int64_t JOB_TIMEOUT_US = 60000000LL;
constexpr int64_t DATA_TTL_US = 900000000LL;
constexpr size_t REQUEST_MAX_BYTES = 2048;
constexpr size_t OAUTH_FORM_MAX_BYTES = 2560;
constexpr size_t RESPONSE_MAX_BYTES = 4096;
constexpr size_t CLIENT_ID_MAX_BYTES = 128;
constexpr size_t REFRESH_TOKEN_MAX_BYTES = 512;
constexpr size_t LEGACY_CLIENT_MATERIAL_BYTES = 258;
constexpr uint32_t ACCESS_TOKEN_CACHE_BYTES = 2048;
constexpr uint8_t MAX_JOB_ATTEMPTS = 1;

struct GmailAccountRecord {
    uint32_t generation = 0;
    uint8_t configured = 0;
    uint8_t reserved[3]{};
    char id[GMAIL_UNREAD_ID_MAX_BYTES + 1]{};
    char reserved_legacy_client_material[LEGACY_CLIENT_MATERIAL_BYTES]{};
    char refresh_token[REFRESH_TOKEN_MAX_BYTES + 1]{};
};

struct LegacyGmailAccountRecordV1 {
    uint32_t generation = 0;
    uint8_t configured = 0;
    uint8_t reserved[3]{};
    char id[GMAIL_UNREAD_ID_MAX_BYTES + 1]{};
    char client_id[CLIENT_ID_MAX_BYTES + 1]{};
    char client_secret[129]{};
    char refresh_token[REFRESH_TOKEN_MAX_BYTES + 1]{};
};

struct LegacyGmailStoreV1 {
    uint32_t magic = STORE_MAGIC;
    uint16_t version = 1;
    uint8_t configured = 0;
    uint8_t reserved = 0;
    LegacyGmailAccountRecordV1 account{};
};

struct GmailStore {
    uint32_t magic = STORE_MAGIC;
    uint16_t version = STORE_VERSION;
    uint8_t configured = 0;
    uint8_t reserved = 0;
    GmailAccountRecord account{};
};

struct GmailAccessTokenCache {
    uint32_t generation = 0;
    int64_t expires_at_us = 0;
    char value[ACCESS_TOKEN_CACHE_BYTES]{};
};

struct GmailPollPayload {
    uint32_t generation = 0;
    char id[GMAIL_UNREAD_ID_MAX_BYTES + 1]{};
};

struct HttpResponse {
    char *data = nullptr;
    size_t capacity = 0;
    size_t size = 0;
    bool overflow = false;
};

enum class GmailConfigOperation : uint8_t { Set = 1, Remove = 2 };
struct GmailConfigWorkContext {
    uint32_t request_id = 0;
    GmailConfigOperation operation = GmailConfigOperation::Set;
    char id[GMAIL_UNREAD_ID_MAX_BYTES + 1]{};
    char refresh_token[REFRESH_TOKEN_MAX_BYTES + 1]{};
};
static_assert(sizeof(GmailConfigWorkContext) <= 576,
              "Gmail deferred config staging exceeded its PSRAM resource budget");

static_assert(std::is_trivially_copyable_v<GmailStore>);
static_assert(sizeof(GmailStore) <= 896, "Gmail credential store exceeded its resource budget");
static_assert(sizeof(GmailStore) == 820,
              "gmail_v1 persisted store size changed; review schema and resource budget");
static_assert(sizeof(LegacyGmailStoreV1) == sizeof(GmailStore), "Gmail v1 migration layout changed");
static_assert(offsetof(LegacyGmailAccountRecordV1, refresh_token) ==
              offsetof(GmailAccountRecord, refresh_token), "Gmail v1 refresh token offset changed");
static_assert(sizeof(GmailPollPayload) <= network::JOB_PAYLOAD_BYTES);
static_assert(sizeof(GmailUnreadSnapshot) + sizeof(component::DataMeta) <= 128,
              "Gmail DataBuffer entry exceeded its 128-byte resource budget");

component::Settings<GmailStore> settings;
component::DataBuffer<GmailUnreadSnapshot, 1> latest_data;
GmailAccessTokenCache *token_cache = nullptr; // allocated only while the optional component is configured
StaticSemaphore_t runtime_mutex_storage{};
SemaphoreHandle_t runtime_mutex = xSemaphoreCreateMutexStatic(&runtime_mutex_storage);
StaticSemaphore_t manager_copy_mutex_storage{};
SemaphoreHandle_t manager_copy_mutex = xSemaphoreCreateMutexStatic(&manager_copy_mutex_storage);
GmailUnreadLegacyExport *manager_copy_scratch = nullptr; // One reusable PSRAM snapshot; zeroed after every read.
StaticSemaphore_t config_work_mutex_storage{};
SemaphoreHandle_t config_work_mutex = xSemaphoreCreateMutexStatic(&config_work_mutex_storage);
const uint8_t config_work_owner = 0;
GmailConfigWorkContext *pending_config_work = nullptr; // bounded PSRAM staging, only during explicit save/remove
uint32_t config_work_request_id = 0;
bool config_work_pending = false;
bool config_work_complete = false;
esp_err_t config_work_result = ESP_OK;
bool initialized = false;
bool legacy_prepared = false;
bool settings_loaded = false;
bool rewrite_legacy_settings_pending = false;
bool snapshot_ready = false;
std::atomic<bool> poll_pending{false};
bool cache_reset_pending = false;
uint32_t snapshot_generation = 0;
uint32_t pending_job_id = 0;
uint32_t next_job_id = 1;
int64_t next_poll_at_us = 0;
std::atomic<uint32_t> account_generation_counter{0};

class ScopedRuntimeLock {
    bool locked_ = false;
public:
    ScopedRuntimeLock() : locked_(runtime_mutex && xSemaphoreTake(runtime_mutex, portMAX_DELAY) == pdTRUE) {}
    ~ScopedRuntimeLock() { if (locked_) xSemaphoreGive(runtime_mutex); }
    explicit operator bool() const { return locked_; }
};

void secure_clear(void *memory, size_t size) {
    if (memory && size) mbedtls_platform_zeroize(memory, size);
}

struct SensitiveMemoryGuard {
    void *blocks[8]{};
    size_t sizes[8]{};
    size_t count = 0;
    void add(void *memory, size_t size) {
        if (memory && count < sizeof(blocks) / sizeof(blocks[0])) {
            blocks[count] = memory;
            sizes[count++] = size;
        }
    }
    ~SensitiveMemoryGuard() {
        for (size_t index = 0; index < count; ++index) secure_clear(blocks[index], sizes[index]);
    }
};

uint32_t allocate_account_generation() {
    uint32_t current = account_generation_counter.load(std::memory_order_relaxed);
    for (;;) {
        const uint32_t next = component::next_revision(current);
        if (account_generation_counter.compare_exchange_weak(current, next,
                std::memory_order_relaxed, std::memory_order_relaxed)) return next;
    }
}

bool valid_id(const char *value) {
    if (!value || !*value || std::strlen(value) > GMAIL_UNREAD_ID_MAX_BYTES) return false;
    for (const unsigned char *ch = reinterpret_cast<const unsigned char *>(value); *ch; ++ch)
        if (!(std::isalnum(*ch) || *ch == '_' || *ch == '-')) return false;
    return true;
}

bool valid_ascii(const char *value, size_t maximum, bool token, bool allow_empty = false) {
    if (!value || (!allow_empty && !*value) || std::strlen(value) > maximum) return false;
    for (const unsigned char *ch = reinterpret_cast<const unsigned char *>(value); *ch; ++ch) {
        if (*ch < 0x21 || *ch > 0x7e) return false;
        if (!token && !(std::isalnum(*ch) || std::strchr("._-", *ch))) return false;
    }
    return true;
}

esp_err_t validate_store(const GmailStore &store) {
    if (store.magic != STORE_MAGIC || store.version != STORE_VERSION || store.reserved != 0 ||
        store.configured > 1 || !std::memchr(store.account.id, '\0', sizeof(store.account.id)) ||
        !std::memchr(store.account.refresh_token, '\0', sizeof(store.account.refresh_token)) ||
        store.account.configured > 1 || store.account.reserved[0] || store.account.reserved[1] ||
        store.account.reserved[2] || store.configured != store.account.configured ||
        std::any_of(store.account.reserved_legacy_client_material,
            store.account.reserved_legacy_client_material + sizeof(store.account.reserved_legacy_client_material),
            [](char value) { return value != 0; }))
        return ESP_ERR_INVALID_STATE;
    if (store.configured && (store.account.generation == 0 || !valid_id(store.account.id) ||
        !valid_ascii(store.account.refresh_token, REFRESH_TOKEN_MAX_BYTES, true))) return ESP_ERR_INVALID_STATE;
    return ESP_OK;
}

esp_err_t migrate_store(GmailStore &store, size_t actual_size) {
    if (actual_size != sizeof(GmailStore)) return ESP_ERR_INVALID_SIZE;
    if (store.magic != STORE_MAGIC || store.reserved != 0 || store.configured > 1)
        return ESP_ERR_INVALID_STATE;
    if (store.version == STORE_VERSION) return validate_store(store);
    if (store.version != 1) return ESP_ERR_INVALID_STATE;

    LegacyGmailStoreV1 legacy{};
    std::memcpy(&legacy, &store, sizeof(legacy));
    const bool legacy_valid = legacy.magic == STORE_MAGIC && legacy.version == 1 &&
        legacy.reserved == 0 && legacy.configured <= 1 && legacy.account.configured <= 1 &&
        legacy.configured == legacy.account.configured &&
        std::memchr(legacy.account.id, '\0', sizeof(legacy.account.id)) &&
        std::memchr(legacy.account.client_id, '\0', sizeof(legacy.account.client_id)) &&
        std::memchr(legacy.account.client_secret, '\0', sizeof(legacy.account.client_secret)) &&
        std::memchr(legacy.account.refresh_token, '\0', sizeof(legacy.account.refresh_token)) &&
        (!legacy.configured || (legacy.account.generation != 0 && valid_id(legacy.account.id) &&
            valid_ascii(legacy.account.client_id, CLIENT_ID_MAX_BYTES, false) &&
            valid_ascii(legacy.account.client_secret, 128, true, true) &&
            valid_ascii(legacy.account.refresh_token, REFRESH_TOKEN_MAX_BYTES, true)));
    if (!legacy_valid) {
        secure_clear(&legacy, sizeof(legacy));
        return ESP_ERR_INVALID_STATE;
    }
    store = GmailStore{};
    store.magic = STORE_MAGIC;
    store.version = STORE_VERSION;
    store.configured = legacy.configured;
    store.account.generation = legacy.account.generation;
    store.account.configured = legacy.account.configured;
    std::memcpy(store.account.id, legacy.account.id, sizeof(store.account.id));
    std::memcpy(store.account.refresh_token, legacy.account.refresh_token,
        sizeof(store.account.refresh_token));
    secure_clear(&legacy, sizeof(legacy));
    rewrite_legacy_settings_pending = true;
    return validate_store(store);
}

esp_err_t load_settings_if_present() {
    if (settings_loaded) return ESP_OK;
    size_t size = 0;
    bool found = false;
    esp_err_t result = component::settings_blob_size(NVS_KEY, size, found);
    if (result != ESP_OK) return result;
    if (!found || size <= 12) return ESP_OK; // metadata-only probe when no Gmail account is saved
    result = settings.load_bounded_migrating(NVS_KEY, sizeof(GmailStore), migrate_store);
    if (result == ESP_OK) settings_loaded = true;
    return result;
}

bool copy_account(GmailAccountRecord &record, uint32_t *settings_revision = nullptr,
                  esp_err_t *copy_status = nullptr) {
    secure_clear(&record, sizeof(record));
    if (!manager_copy_mutex || xSemaphoreTake(manager_copy_mutex, portMAX_DELAY) != pdTRUE) {
        if (copy_status) *copy_status = ESP_ERR_TIMEOUT;
        return false;
    }
    if (!manager_copy_scratch) manager_copy_scratch = static_cast<GmailUnreadLegacyExport *>(
        heap_caps_malloc(sizeof(GmailUnreadLegacyExport), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (!manager_copy_scratch) {
        if (copy_status) *copy_status = ESP_ERR_NO_MEM;
        xSemaphoreGive(manager_copy_mutex);
        return false;
    }
    std::memset(manager_copy_scratch, 0, sizeof(*manager_copy_scratch));
    uint32_t config_revision = 0;
    const esp_err_t copied = component_config::copy_gmail(*manager_copy_scratch, config_revision);
    if (copied == ESP_OK) manager_copy_scratch->settings_revision = config_revision;
    if (copy_status) *copy_status = copied;
    bool found = false;
    if (copied == ESP_OK && manager_copy_scratch->configured) {
        record.generation = manager_copy_scratch->generation;
        record.configured = 1;
        std::memcpy(record.id, manager_copy_scratch->id, sizeof(record.id));
        std::memcpy(record.refresh_token, manager_copy_scratch->refresh_token, sizeof(record.refresh_token));
        if (settings_revision) *settings_revision = config_revision;
        found = true;
    }
    secure_clear(manager_copy_scratch, sizeof(*manager_copy_scratch));
    xSemaphoreGive(manager_copy_mutex);
    return found;
}

bool account_generation_current(const char *id, uint32_t generation) {
    GmailAccountRecord current{};
    const bool found = copy_account(current);
    const bool same = found && current.generation == generation && std::strcmp(current.id, id) == 0;
    secure_clear(&current, sizeof(current));
    return same;
}

esp_err_t ensure_runtime_resources() {
    bool created_snapshot = false;
    if (!snapshot_ready) {
        const esp_err_t result = latest_data.init();
        if (result != ESP_OK) return result;
        snapshot_ready = true;
        created_snapshot = true;
    }
    if (!token_cache) {
        token_cache = static_cast<GmailAccessTokenCache *>(heap_caps_calloc(
            1, sizeof(GmailAccessTokenCache), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
        if (!token_cache) {
            if (created_snapshot) { latest_data.release(); snapshot_ready = false; }
            return ESP_ERR_NO_MEM;
        }
    }
    return ESP_OK;
}

void clear_token_cache() {
    if (!token_cache) return;
    secure_clear(token_cache, sizeof(*token_cache));
}

int event_handler(esp_http_client_event_t *event) {
    if (!event || !event->user_data) return ESP_OK;
    auto *response = static_cast<HttpResponse *>(event->user_data);
    if (event->event_id == HTTP_EVENT_ON_DATA && event->data && event->data_len > 0) {
        const size_t bytes = static_cast<size_t>(event->data_len);
        if (bytes > response->capacity - response->size) {
            response->overflow = true;
            return ESP_OK;
        }
        std::memcpy(response->data + response->size, event->data, bytes);
        response->size += bytes;
        response->data[response->size] = '\0';
    }
    return ESP_OK;
}

bool perform_https(const char *url, esp_http_client_method_t method, const char *body,
                   const char *authorization, int64_t deadline_us, HttpResponse &response,
                   int &http_status) {
    http_status = 0;
    const int64_t now = esp_timer_get_time();
    if (now >= deadline_us) return false;
    const uint32_t remaining_ms = static_cast<uint32_t>(std::min<int64_t>(
        12000, std::max<int64_t>(1, (deadline_us - now) / 1000)));
    const bool use_tls = std::strncmp(url, "https://", 8) == 0;
    network::ScopedTlsSessionLease lease;
    if (use_tls && lease.acquire(remaining_ms) != ESP_OK) return false;

    esp_http_client_config_t config{};
    config.url = url;
    config.method = method;
    config.timeout_ms = static_cast<int>(remaining_ms);
    config.buffer_size = 1024;
    config.buffer_size_tx = 768;
    config.crt_bundle_attach = esp_crt_bundle_attach;
    config.event_handler = event_handler;
    config.user_data = &response;
    config.disable_auto_redirect = true;
    esp_http_client_handle_t client = esp_http_client_init(&config);
    if (!client) { if (use_tls) lease.release(); return false; }
    bool configured = esp_http_client_set_header(client, "Accept", "application/json") == ESP_OK;
    if (method == HTTP_METHOD_POST) {
        configured = configured && esp_http_client_set_header(
            client, "Content-Type", "application/json") == ESP_OK;
        if (body) configured = configured && esp_http_client_set_post_field(client, body, std::strlen(body)) == ESP_OK;
    }
    if (authorization) configured = configured && esp_http_client_set_header(client, "Authorization", authorization) == ESP_OK;
    const esp_err_t result = configured ? esp_http_client_perform(client) : ESP_FAIL;
    if (result == ESP_OK) http_status = esp_http_client_get_status_code(client);
    const bool complete = result == ESP_OK && !response.overflow &&
        esp_http_client_is_complete_data_received(client) && esp_timer_get_time() < deadline_us;
    esp_http_client_cleanup(client);
    if (use_tls) lease.release();
    return complete;
}

void mark_error(const GmailPollPayload &payload, const char *error) {
    if (payload.generation == 0 || !account_generation_current(payload.id, payload.generation)) return;
    latest_data.fail(0, payload.generation, error);
}

bool parse_access_token(const char *json, size_t size, char *output, size_t capacity,
                        uint32_t &expires_in) {
    output[0] = '\0';
    expires_in = 0;
    cJSON *root = cJSON_ParseWithLength(json, size);
    if (!root) return false;
    const cJSON *token = cJSON_GetObjectItemCaseSensitive(root, "access_token");
    const cJSON *expiry = cJSON_GetObjectItemCaseSensitive(root, "expires_in");
    bool valid = cJSON_IsString(token) && token->valuestring && token->valuestring[0] &&
        std::strlen(token->valuestring) < capacity && cJSON_IsNumber(expiry) &&
        expiry->valuedouble >= 60 && expiry->valuedouble <= 86400 &&
        static_cast<double>(static_cast<uint32_t>(expiry->valuedouble)) == expiry->valuedouble;
    if (valid) {
        std::strncpy(output, token->valuestring, capacity - 1);
        output[capacity - 1] = '\0';
        expires_in = static_cast<uint32_t>(expiry->valuedouble);
    }
    cJSON_Delete(root);
    return valid;
}

bool refresh_access_token(const GmailAccountRecord &account, int64_t deadline_us,
                          char *token_output, size_t token_capacity, char *response_memory,
                          const char *&error) {
    error = "token-refresh-failed";
    token_output[0] = '\0';
    const int64_t now = esp_timer_get_time();
    if (token_cache && token_cache->generation == account.generation &&
        token_cache->expires_at_us > now + 60000000LL && token_cache->value[0]) {
        std::strncpy(token_output, token_cache->value, token_capacity - 1);
        token_output[token_capacity - 1] = '\0';
        return true;
    }

    network::Buffer<char, 768> request;
    char origin[provider_origin::max_origin_bytes + 1]{};
    size_t origin_length = 0;
    SensitiveMemoryGuard sensitive;
    sensitive.add(request.get(), 768);
    sensitive.add(response_memory, RESPONSE_MAX_BYTES + 1);
    if (!request || !response_memory) { error = "no-memory"; return false; }
    if (provider_origin::read_service_origin(origin, sizeof(origin), origin_length) != ESP_OK) {
        error = "backend-origin-missing"; return false;
    }
    const int length = std::snprintf(request.get(), 768, "{\"refreshToken\":\"%s\"}", account.refresh_token);
    if (length <= 0 || length >= 768) { error = "credentials-invalid"; return false; }
    char url[provider_origin::max_origin_bytes + 64]{};
    const int url_length = std::snprintf(url, sizeof(url), "%s/api/v1/provider/gmail/refresh", origin);
    secure_clear(origin, sizeof(origin));
    if (url_length <= 0 || static_cast<size_t>(url_length) >= sizeof(url)) { error = "backend-origin-invalid"; return false; }
    HttpResponse response{response_memory, RESPONSE_MAX_BYTES, 0, false};
    int status = 0;
    const bool ok = perform_https(url, HTTP_METHOD_POST, request.get(), nullptr, deadline_us, response, status);
    secure_clear(url, sizeof(url));
    if (!ok) { error = response.overflow ? "provider-response-too-large" : "token-network-failed"; return false; }
    if (status == 400 || status == 401) {
        if (std::strstr(response.data, "invalid_grant") || std::strstr(response.data, "reauthorize")) error = "reauthorize";
        else error = "token-rejected";
        return false;
    }
    if (status != 200) { error = "token-http-error"; return false; }
    uint32_t expires_in = 0;
    if (!parse_access_token(response.data, response.size, token_output, token_capacity, expires_in)) {
        error = "token-response-invalid"; return false;
    }
    if (!account_generation_current(account.id, account.generation)) {
        secure_clear(token_output, token_capacity);
        error = "config-changed";
        return false;
    }
    if (token_cache) {
        clear_token_cache();
        token_cache->generation = account.generation;
        const int64_t valid_for = static_cast<int64_t>(expires_in > 120 ? expires_in - 60 : expires_in) * 1000000LL;
        token_cache->expires_at_us = esp_timer_get_time() + valid_for;
        std::strncpy(token_cache->value, token_output, sizeof(token_cache->value) - 1);
    }
    return true;
}

bool parse_unread_count(const char *json, size_t size, uint32_t &count) {
    cJSON *root = cJSON_ParseWithLength(json, size);
    if (!root) return false;
    const cJSON *unread = cJSON_GetObjectItemCaseSensitive(root, "messagesUnread");
    const bool valid = cJSON_IsNumber(unread) && unread->valuedouble >= 0 &&
        unread->valuedouble <= UINT32_MAX &&
        static_cast<double>(static_cast<uint32_t>(unread->valuedouble)) == unread->valuedouble;
    if (valid) count = static_cast<uint32_t>(unread->valuedouble);
    cJSON_Delete(root);
    return valid;
}

network::JobResult run_gmail_poll(const network::Job &job, const char *prerequisite_error, void *) {
    if (prerequisite_error) {
        GmailPollPayload payload{};
        if (job.payloadLength == sizeof(payload)) std::memcpy(&payload, job.payload, sizeof(payload));
        mark_error(payload, prerequisite_error);
        return {prerequisite_error, false};
    }
    if (job.payloadLength != sizeof(GmailPollPayload)) return {"payload-invalid", false};
    GmailPollPayload payload{};
    std::memcpy(&payload, job.payload, sizeof(payload));
    if (!account_generation_current(payload.id, payload.generation)) return {};

    network::Buffer<GmailAccountRecord> account_memory;
    network::Buffer<char, ACCESS_TOKEN_CACHE_BYTES> access_token;
    network::Buffer<char, RESPONSE_MAX_BYTES + 1> response_memory;
    SensitiveMemoryGuard sensitive;
    sensitive.add(account_memory.get(), sizeof(GmailAccountRecord));
    sensitive.add(access_token.get(), ACCESS_TOKEN_CACHE_BYTES);
    sensitive.add(response_memory.get(), RESPONSE_MAX_BYTES + 1);
    if (!account_memory || !access_token || !response_memory) {
        mark_error(payload, "no-memory"); return {"no-memory", false};
    }
    if (!copy_account(*account_memory) || account_memory->generation != payload.generation ||
        std::strcmp(account_memory->id, payload.id) != 0) return {};
    const char *error = nullptr;
    if (!refresh_access_token(*account_memory, job.deadlineUs, access_token.get(), ACCESS_TOKEN_CACHE_BYTES,
                              response_memory.get(), error)) {
        if (error && std::strcmp(error, "config-changed") == 0) return {};
        mark_error(payload, error ? error : "token-refresh-failed");
        return {error ? error : "token-refresh-failed", false};
    }
    if (!account_generation_current(payload.id, payload.generation)) {
        return {};
    }
    {
    network::Buffer<char, 2304> request;
    SensitiveMemoryGuard authorization_sensitive;
    authorization_sensitive.add(request.get(), 2304);
    if (!request) {
        mark_error(payload, "no-memory"); return {"no-memory", false};
    }
    const int auth_length = std::snprintf(request.get(), 2304, "{\"accessToken\":\"%s\"}", access_token.get());
    if (auth_length <= 0 || auth_length >= 2304) {
        mark_error(payload, "token-response-invalid");
        return {"token-response-invalid", false};
    }
    char origin[provider_origin::max_origin_bytes + 1]{};
    size_t origin_length = 0;
    if (provider_origin::read_service_origin(origin, sizeof(origin), origin_length) != ESP_OK) {
        mark_error(payload, "backend-origin-missing"); return {"backend-origin-missing", false};
    }
    char url[provider_origin::max_origin_bytes + 64]{};
    const int url_length = std::snprintf(url, sizeof(url), "%s/api/v1/provider/gmail/unread", origin);
    secure_clear(origin, sizeof(origin));
    if (url_length <= 0 || static_cast<size_t>(url_length) >= sizeof(url)) {
        mark_error(payload, "backend-origin-invalid"); return {"backend-origin-invalid", false};
    }
    HttpResponse response{response_memory.get(), RESPONSE_MAX_BYTES, 0, false};
    int status = 0;
    const bool ok = perform_https(url, HTTP_METHOD_POST, request.get(), nullptr, job.deadlineUs, response, status);
    secure_clear(url, sizeof(url));
    secure_clear(request.get(), 2304);
    if (!ok) {
        const char *failure = response.overflow ? "provider-response-too-large" : "gmail-network-failed";
        mark_error(payload, failure); return {failure, false};
    }
    if (status == 401 || std::strstr(response.data, "reauthorize")) {
        mark_error(payload, "reauthorize"); return {"reauthorize", false};
    }
    if (status == 403) { mark_error(payload, "gmail-forbidden"); return {"gmail-forbidden", false}; }
    if (status != 200) { mark_error(payload, "gmail-http-error"); return {"gmail-http-error", false}; }
    uint32_t unread = 0;
    if (!parse_unread_count(response.data, response.size, unread)) {
        mark_error(payload, "gmail-response-invalid"); return {"gmail-response-invalid", false};
    }
    if (!account_generation_current(payload.id, payload.generation)) return {};
    GmailUnreadSnapshot snapshot{};
    snapshot.unread_count = unread;
    snapshot.fetched_at_utc = static_cast<int64_t>(std::time(nullptr));
    const bool published = latest_data.publish(0, payload.generation, snapshot,
        component::Source::Http, esp_timer_get_time(), DATA_TTL_US);
    if (published) ESP_LOGI(TAG, "Unread count refreshed: count=%lu", static_cast<unsigned long>(unread));
    return published ? network::JobResult{} : network::JobResult{"config-changed", false};
    }
}

void complete_gmail_poll(const network::Job &job, network::JobTerminal,
                          const network::JobResult &, void *) {
    if (xSemaphoreTake(runtime_mutex, portMAX_DELAY) == pdTRUE) {
        if (job.id == pending_job_id) {
            poll_pending.store(false, std::memory_order_release);
            pending_job_id = 0;
        }
        xSemaphoreGive(runtime_mutex);
    }
    component_runtime_notify(COMPONENT_EVENT_GMAIL_RESULT);
}

uint32_t gmail_runtime_job(void *, uint32_t events) {
    // Keep the single type-level scheduler slot alive during initialization and
    // while no account is configured. A later unified-config commit only emits
    // CONFIG_CHANGED; without a registered waiter, first-time Gmail setup never
    // starts its poll cycle.
    if (!initialized) return 1000U;
    if (events & (COMPONENT_EVENT_CONFIG_CHANGED | COMPONENT_EVENT_NETWORK_READY | COMPONENT_EVENT_TIME_SYNCED))
        next_poll_at_us = 0;
    GmailAccountRecord account{};
    bool configured = false;
    bool pending = false;
    if (xSemaphoreTake(runtime_mutex, pdMS_TO_TICKS(50)) != pdTRUE) return 1000;
    configured = copy_account(account);
    pending = poll_pending.load(std::memory_order_acquire);
    esp_err_t resources = ESP_OK;
    if (!configured && !pending) {
        if (token_cache) { clear_token_cache(); heap_caps_free(token_cache); token_cache = nullptr; }
        if (snapshot_ready) { latest_data.release(); snapshot_ready = false; }
        if (settings_loaded) { (void)settings.unload(); settings_loaded = false; }
        cache_reset_pending = false;
        snapshot_generation = 0;
    }
    if (configured) resources = ensure_runtime_resources();
    if (configured && resources == ESP_OK && account.generation != snapshot_generation) {
        // Unified component-config saves update the Gmail credential generation
        // without going through the legacy Gmail NVS setter. Rebind the RAM
        // snapshot immediately so the next poll can publish under that generation.
        latest_data.reset(0, account.generation);
        latest_data.fail(0, account.generation, "updating");
        snapshot_generation = account.generation;
        account_generation_counter.store(account.generation, std::memory_order_relaxed);
        cache_reset_pending = true;
    }
    if (configured && cache_reset_pending && !pending) {
        clear_token_cache();
        cache_reset_pending = false;
    }
    xSemaphoreGive(runtime_mutex);
    if (!configured) {
        secure_clear(&account, sizeof(account));
        if (pending) {
            // Keep the type-level slot dormant until the network owner's
            // terminal callback confirms that the in-flight job has ended.
            ESP_LOGI(TAG, "Gmail scheduler node waiting for poll terminal");
            return 0;
        }
        return 0;
    }
    if (resources != ESP_OK) {
        secure_clear(&account, sizeof(account));
        next_poll_at_us = esp_timer_get_time() + 60000000LL;
        return 60000;
    }

    const int64_t now = esp_timer_get_time();
    if (!pending && now >= next_poll_at_us) {
        network::Job job{};
        job.id = next_job_id++;
        if (!job.id) job.id = next_job_id++;
        job.kind = network::JobKind::GmailUnreadPoll;
        job.priority = network::JobPriority::Background;
        job.maxAttempts = MAX_JOB_ATTEMPTS;
        job.requiresTimeSync = true;
        job.deadlineUs = now + JOB_TIMEOUT_US;
        GmailPollPayload payload{};
        payload.generation = account.generation;
        (void)component::copy_bounded_text(account.id, payload.id);
        job.payloadLength = sizeof(payload);
        std::memcpy(job.payload, &payload, sizeof(payload));
        esp_err_t submitted = ESP_ERR_TIMEOUT;
        if (xSemaphoreTake(runtime_mutex, pdMS_TO_TICKS(50)) == pdTRUE) {
            GmailAccountRecord current{};
            const bool still_configured = copy_account(current) && current.configured &&
                current.generation == payload.generation &&
                std::strcmp(current.id, payload.id) == 0;
            secure_clear(&current, sizeof(current));
            if (still_configured && !poll_pending.load(std::memory_order_relaxed)) {
                poll_pending.store(true, std::memory_order_release);
                pending_job_id = job.id;
                submitted = network::submit(job);
                if (submitted != ESP_OK) {
                    poll_pending.store(false, std::memory_order_release);
                    pending_job_id = 0;
                }
            } else submitted = ESP_ERR_INVALID_STATE;
            xSemaphoreGive(runtime_mutex);
        }
        if (submitted == ESP_OK) {
            next_poll_at_us = now + static_cast<int64_t>(POLL_INTERVAL_MS) * 1000LL;
            ESP_LOGI(TAG, "Unread poll queued: generation=%lu interval_s=%u",
                     static_cast<unsigned long>(payload.generation), POLL_INTERVAL_MS / 1000U);
        } else {
            next_poll_at_us = now + 5000000LL;
        }
    }
    secure_clear(&account, sizeof(account));
    const int64_t current = esp_timer_get_time();
    const int64_t target = poll_pending.load(std::memory_order_acquire) ? current + 60000000LL : next_poll_at_us;
    const uint32_t delay = target <= current ? 1000U : static_cast<uint32_t>(
        std::min<int64_t>(60000, std::max<int64_t>(1000, (target - current + 999) / 1000)));
    return delay;
}

constexpr uint32_t GMAIL_RUNTIME_EVENT_MASK =
    COMPONENT_EVENT_CONFIG_CHANGED | COMPONENT_EVENT_NETWORK_READY |
    COMPONENT_EVENT_TIME_SYNCED | COMPONENT_EVENT_GMAIL_RESULT;

esp_err_t register_gmail_runtime(uint32_t initial_delay_ms) {
    return component_runtime_register(gmail_runtime_job, nullptr, initial_delay_ms,
                                      GMAIL_RUNTIME_EVENT_MASK);
}

esp_err_t parse_credentials(const char *instance_id, const char *refresh_token) {
    if (!valid_id(instance_id) || !valid_ascii(refresh_token, REFRESH_TOKEN_MAX_BYTES, true))
        return ESP_ERR_INVALID_ARG;
    return ESP_OK;
}

const char *config_error_name(esp_err_t result) {
    if (result == ESP_ERR_NOT_SUPPORTED) return "gmail-backend-unavailable";
    if (result == ESP_ERR_INVALID_ARG) return "credentials-invalid";
    if (result == ESP_ERR_NO_MEM) return "no-memory";
    if (result == ESP_ERR_INVALID_STATE) return "active-limit";
    if (result == ESP_ERR_NOT_FOUND) return "not-found";
    if (result == ESP_ERR_TIMEOUT) return "storage-busy";
    return "storage-failed";
}

esp_err_t run_config_work(void *context) {
    auto *work = static_cast<GmailConfigWorkContext *>(context);
    if (!work) return ESP_ERR_INVALID_ARG;
    if (work->operation == GmailConfigOperation::Set)
        return gmail_unread_component_set_credentials(work->id, work->refresh_token);
    if (work->operation == GmailConfigOperation::Remove)
        return gmail_unread_component_remove(work->id);
    return ESP_ERR_INVALID_ARG;
}

void complete_config_work(void *context, esp_err_t result) {
    auto *work = static_cast<GmailConfigWorkContext *>(context);
    if (!work) return;
    if (config_work_mutex && xSemaphoreTake(config_work_mutex, portMAX_DELAY) == pdTRUE) {
        if (pending_config_work == work && config_work_request_id == work->request_id) {
            pending_config_work = nullptr;
            config_work_pending = false;
            config_work_complete = true;
            config_work_result = result;
        }
        xSemaphoreGive(config_work_mutex);
    }
    secure_clear(work, sizeof(*work));
    heap_caps_free(work);
}

esp_err_t submit_config_work(GmailConfigOperation operation, const char *instance_id,
                             const char *refresh_token, uint32_t &request_id) {
    request_id = 0;
    if (!initialized) return ESP_ERR_INVALID_STATE;
    if (operation == GmailConfigOperation::Set) {
        const esp_err_t valid = parse_credentials(instance_id, refresh_token);
        if (valid != ESP_OK) return valid;
    } else if (!valid_id(instance_id)) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!config_work_mutex || xSemaphoreTake(config_work_mutex, 0) != pdTRUE)
        return ESP_ERR_TIMEOUT;
    if (config_work_pending) {
        xSemaphoreGive(config_work_mutex);
        return ESP_ERR_TIMEOUT;
    }
    xSemaphoreGive(config_work_mutex);

    auto *work = static_cast<GmailConfigWorkContext *>(heap_caps_calloc(
        1, sizeof(GmailConfigWorkContext), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (!work) return ESP_ERR_NO_MEM;
    work->operation = operation;
    (void)component::copy_bounded_text(instance_id, work->id);
    if (operation == GmailConfigOperation::Set)
        (void)component::copy_bounded_text(refresh_token, work->refresh_token);

    if (xSemaphoreTake(config_work_mutex, portMAX_DELAY) != pdTRUE) {
        secure_clear(work, sizeof(*work));
        heap_caps_free(work);
        return ESP_ERR_TIMEOUT;
    }
    if (config_work_pending) {
        xSemaphoreGive(config_work_mutex);
        secure_clear(work, sizeof(*work));
        heap_caps_free(work);
        return ESP_ERR_TIMEOUT;
    }
    config_work_request_id = component::next_revision(config_work_request_id);
    work->request_id = config_work_request_id;
    pending_config_work = work;
    config_work_pending = true;
    config_work_complete = false;
    config_work_result = ESP_OK;
    request_id = work->request_id;
    xSemaphoreGive(config_work_mutex);

    const esp_err_t queued = component::settings_work_submit_with_completion(
        &config_work_owner, run_config_work, complete_config_work, work);
    if (queued == ESP_OK) return ESP_OK;

    if (xSemaphoreTake(config_work_mutex, portMAX_DELAY) == pdTRUE) {
        if (pending_config_work == work && config_work_request_id == work->request_id) {
            pending_config_work = nullptr;
            config_work_pending = false;
            config_work_complete = true;
            config_work_result = queued;
        }
        xSemaphoreGive(config_work_mutex);
    }
    secure_clear(work, sizeof(*work));
    heap_caps_free(work);
    return queued;
}

esp_err_t read_config_work_status(uint32_t request_id, bool &pending,
                                  bool &complete, esp_err_t &result) {
    pending = false;
    complete = false;
    result = ESP_OK;
    if (!config_work_mutex || xSemaphoreTake(config_work_mutex, portMAX_DELAY) != pdTRUE)
        return ESP_ERR_TIMEOUT;
    if (request_id == 0 || request_id != config_work_request_id ||
        (!config_work_pending && !config_work_complete)) {
        xSemaphoreGive(config_work_mutex);
        return ESP_ERR_NOT_FOUND;
    }
    pending = config_work_pending;
    complete = config_work_complete;
    result = config_work_result;
    xSemaphoreGive(config_work_mutex);
    return ESP_OK;
}

esp_err_t replace_store(const GmailStore &next, bool erase) {
    if (!settings_loaded) {
        const esp_err_t loaded = load_settings_if_present();
        if (loaded != ESP_OK) return loaded;
        if (!settings_loaded) {
            const esp_err_t result = settings.load(NVS_KEY, validate_store);
            if (result != ESP_OK) return result;
            settings_loaded = true;
        }
    }
    bool changed = false;
    const size_t count = next.configured ? 1 : 0;
    const esp_err_t result = component::active_workset_replace(component::ActiveKind::Gmail, count,
        [&]() { return settings.replace(next, changed, erase); });
    (void)changed;
    return result;
}

esp_err_t config_endpoint_handler(uint32_t, const uint8_t *input, ssize_t input_len,
                                  uint8_t **output, ssize_t *output_len, void *) {
    if (!input || !output || !output_len || input_len <= 0 ||
        static_cast<size_t>(input_len) > REQUEST_MAX_BYTES) return ESP_ERR_INVALID_ARG;
    *output = nullptr; *output_len = 0;
    cJSON *request = cJSON_ParseWithLength(reinterpret_cast<const char *>(input), static_cast<size_t>(input_len));
    if (!request || !cJSON_IsObject(request)) { cJSON_Delete(request); return ESP_ERR_INVALID_ARG; }
    const cJSON *op_item = cJSON_GetObjectItemCaseSensitive(request, "op");
    char operation[20]{};
    if (cJSON_IsString(op_item) && op_item->valuestring)
        std::strncpy(operation, op_item->valuestring, sizeof(operation) - 1);
    esp_err_t result = ESP_ERR_INVALID_ARG;
    bool queued = false;
    bool status_response = false;
    bool status_pending = false;
    bool status_complete = false;
    esp_err_t status_result = ESP_OK;
    uint32_t request_id = 0;
    if (std::strcmp(operation, "set") == 0) {
        const cJSON *id = cJSON_GetObjectItemCaseSensitive(request, "id");
        const cJSON *refresh = cJSON_GetObjectItemCaseSensitive(request, "refreshToken");
        if (cJSON_IsString(id) && id->valuestring && cJSON_IsString(refresh) && refresh->valuestring) {
            result = submit_config_work(GmailConfigOperation::Set, id->valuestring,
                                        refresh->valuestring, request_id);
            queued = result == ESP_OK;
        }
        if (refresh && cJSON_IsString(refresh) && refresh->valuestring)
            secure_clear(refresh->valuestring, std::strlen(refresh->valuestring));
    } else if (std::strcmp(operation, "remove") == 0) {
        const cJSON *id = cJSON_GetObjectItemCaseSensitive(request, "id");
        if (cJSON_IsString(id) && id->valuestring) {
            result = submit_config_work(GmailConfigOperation::Remove, id->valuestring, nullptr, request_id);
            queued = result == ESP_OK;
        }
    } else if (std::strcmp(operation, "status") == 0) {
        const cJSON *request_id_item = cJSON_GetObjectItemCaseSensitive(request, "requestId");
        if (cJSON_IsNumber(request_id_item) && request_id_item->valuedouble > 0 &&
            request_id_item->valuedouble <= static_cast<double>(UINT32_MAX) &&
            request_id_item->valuedouble == static_cast<double>(static_cast<uint32_t>(request_id_item->valuedouble))) {
            result = read_config_work_status(static_cast<uint32_t>(request_id_item->valuedouble),
                status_pending, status_complete, status_result);
            status_response = result == ESP_OK;
        }
    }
    cJSON *response = cJSON_CreateObject();
    if (!response) { cJSON_Delete(request); return ESP_ERR_NO_MEM; }
    (void)cJSON_AddBoolToObject(response, "ok", result == ESP_OK);
    (void)cJSON_AddStringToObject(response, "op", operation);
    if (queued) {
        (void)cJSON_AddBoolToObject(response, "pending", true);
        (void)cJSON_AddNumberToObject(response, "requestId", request_id);
    }
    if (status_response) {
        (void)cJSON_AddBoolToObject(response, "pending", status_pending);
        (void)cJSON_AddBoolToObject(response, "done", status_complete);
        if (status_complete) {
            (void)cJSON_AddBoolToObject(response, "resultOk", status_result == ESP_OK);
            if (status_result != ESP_OK)
                (void)cJSON_AddStringToObject(response, "error", config_error_name(status_result));
        }
    }
    if (result != ESP_OK) {
        (void)cJSON_AddStringToObject(response, "error", config_error_name(result));
    }
    char *json = cJSON_PrintUnformatted(response);
    cJSON_Delete(response);
    cJSON_Delete(request);
    if (!json) return ESP_ERR_NO_MEM;
    *output = reinterpret_cast<uint8_t *>(json);
    *output_len = static_cast<ssize_t>(std::strlen(json));
    return ESP_OK;
}
} // namespace

esp_err_t gmail_unread_component_prepare_legacy() {
    if (initialized) return ESP_ERR_INVALID_STATE;
    if (legacy_prepared) return ESP_OK;
    size_t stored_size = 0;
    bool found = false;
    esp_err_t result = component::settings_blob_size(NVS_KEY, stored_size, found);
    if (result != ESP_OK) return result;
    if (found && stored_size > 12) {
        result = settings.load_bounded_migrating(NVS_KEY, sizeof(GmailStore), migrate_store);
        if (result != ESP_OK) return result;
        settings_loaded = true;
    }
    legacy_prepared = true;
    return ESP_OK;
}

esp_err_t gmail_unread_component_init() {
    if (initialized || !legacy_prepared) return ESP_ERR_INVALID_STATE;
    GmailAccountRecord account{};
    esp_err_t result = ESP_OK;
    esp_err_t manager_result = ESP_OK;
    const bool configured = copy_account(account, nullptr, &manager_result);
    if (manager_result != ESP_OK) {
        secure_clear(&account, sizeof(account));
        return manager_result;
    }
    account_generation_counter.store(configured ? account.generation : 0, std::memory_order_relaxed);
    if (configured) {
        result = ensure_runtime_resources();
        if (result != ESP_OK) {
            if (settings_loaded) { (void)settings.unload(); settings_loaded = false; }
            secure_clear(&account, sizeof(account));
            return result;
        }
        latest_data.reset(0, account.generation);
        snapshot_generation = account.generation;
        next_poll_at_us = esp_timer_get_time();
    } else if (settings_loaded) {
        (void)settings.unload(); settings_loaded = false;
    }
    result = network::register_handler(network::JobKind::GmailUnreadPoll,
        run_gmail_poll, complete_gmail_poll, nullptr);
    if (result != ESP_OK) {
        if (token_cache) { secure_clear(token_cache, sizeof(*token_cache)); heap_caps_free(token_cache); token_cache = nullptr; }
        if (snapshot_ready) { latest_data.release(); snapshot_ready = false; }
        if (settings_loaded) { (void)settings.unload(); settings_loaded = false; }
        secure_clear(&account, sizeof(account));
        return result;
    }
    result = register_gmail_runtime(configured ? 1000U : 0U);
    if (result != ESP_OK) {
        if (token_cache) { secure_clear(token_cache, sizeof(*token_cache)); heap_caps_free(token_cache); token_cache = nullptr; }
        if (snapshot_ready) { latest_data.release(); snapshot_ready = false; }
        if (settings_loaded) { (void)settings.unload(); settings_loaded = false; }
        secure_clear(&account, sizeof(account));
        return result;
    }
    result = component::active_workset_register(component::ActiveKind::Gmail, configured ? 1 : 0);
    if (result != ESP_OK) {
        (void)component_runtime_unregister(gmail_runtime_job, nullptr);
        if (token_cache) { secure_clear(token_cache, sizeof(*token_cache)); heap_caps_free(token_cache); token_cache = nullptr; }
        if (snapshot_ready) { latest_data.release(); snapshot_ready = false; }
        if (settings_loaded) { (void)settings.unload(); settings_loaded = false; }
        secure_clear(&account, sizeof(account));
        return result;
    }
    initialized = true;
    if (configured) ESP_LOGI(TAG, "Gmail scheduler node registered from stored credentials");
    ESP_LOGI(TAG, "Gmail component ready: configured=%u poll_interval_s=%u scope=gmail.readonly",
             configured ? 1U : 0U, POLL_INTERVAL_MS / 1000U);
    secure_clear(&account, sizeof(account));
    return ESP_OK;
}

bool gmail_unread_component_ready() { return initialized; }

esp_err_t gmail_unread_component_set_credentials(const char *instance_id, const char *refresh_token) {
    if (!initialized) return ESP_ERR_INVALID_STATE;
    ScopedRuntimeLock state_lock;
    if (!state_lock) return ESP_ERR_TIMEOUT;
    const esp_err_t valid = parse_credentials(instance_id, refresh_token);
    if (valid != ESP_OK) return valid;
    if (!settings_loaded) {
        const esp_err_t loaded = settings.load(NVS_KEY, validate_store);
        if (loaded != ESP_OK) return loaded;
        settings_loaded = true;
    }
    auto *next = static_cast<GmailStore *>(component::settings_blob_allocate(sizeof(GmailStore)));
    if (!next) return ESP_ERR_NO_MEM;
    std::memset(next, 0, sizeof(*next));
    settings.read([&](const GmailStore &store, uint32_t) { *next = store; });
    const bool old_configured = next->configured && next->account.configured;
    if (old_configured && std::strcmp(next->account.id, instance_id) != 0) {
        secure_clear(next, sizeof(*next));
        component::settings_blob_free(next);
        return ESP_ERR_INVALID_STATE;
    }
    const bool same_credentials = old_configured &&
        !rewrite_legacy_settings_pending && std::all_of(next->account.reserved_legacy_client_material,
            next->account.reserved_legacy_client_material + sizeof(next->account.reserved_legacy_client_material),
            [](char value) { return value == 0; }) &&
        std::strcmp(next->account.refresh_token, refresh_token) == 0;
    if (same_credentials) {
        secure_clear(next, sizeof(*next));
        component::settings_blob_free(next);
        const esp_err_t scheduled = register_gmail_runtime(1U);
        if (scheduled != ESP_OK)
            ESP_LOGE(TAG, "Gmail credentials unchanged but scheduler registration failed: %s",
                     esp_err_to_name(scheduled));
        return scheduled;
    }
    if (!snapshot_ready || !token_cache) {
        const esp_err_t resources = ensure_runtime_resources();
        if (resources != ESP_OK) {
            secure_clear(next, sizeof(*next));
            component::settings_blob_free(next);
            return resources;
        }
    }
    secure_clear(&next->account, sizeof(next->account));
    GmailAccountRecord &updated = next->account;
    updated.configured = 1;
    updated.generation = allocate_account_generation();
    (void)component::copy_bounded_text(instance_id, updated.id);
    (void)component::copy_bounded_text(refresh_token, updated.refresh_token);
    next->configured = 1;
    next->account = updated;
    next->magic = STORE_MAGIC; next->version = STORE_VERSION; next->reserved = 0;
    const esp_err_t saved = replace_store(*next, false);
    if (saved == ESP_OK) {
        rewrite_legacy_settings_pending = false;
        latest_data.reset(0, updated.generation);
        latest_data.fail(0, updated.generation, "updating");
        snapshot_generation = updated.generation;
        cache_reset_pending = true;
    }
    esp_err_t scheduled = saved;
    if (saved == ESP_OK) {
        scheduled = register_gmail_runtime(1U);
        if (scheduled == ESP_OK)
            ESP_LOGI(TAG, "Gmail scheduler node registered after credentials saved; immediate poll requested");
        else
            ESP_LOGE(TAG, "Gmail credentials saved but scheduler registration failed: %s",
                     esp_err_to_name(scheduled));
    }
    secure_clear(next, sizeof(*next));
    component::settings_blob_free(next);
    return scheduled;
}

esp_err_t gmail_unread_component_remove(const char *instance_id) {
    if (!initialized || !valid_id(instance_id)) return ESP_ERR_INVALID_ARG;
    uint32_t pending_id = 0;
    esp_err_t removed = ESP_OK;
    {
        ScopedRuntimeLock state_lock;
        if (!state_lock) return ESP_ERR_TIMEOUT;
        if (!settings_loaded) return ESP_OK;
        auto *next = static_cast<GmailStore *>(component::settings_blob_allocate(sizeof(GmailStore)));
        if (!next) return ESP_ERR_NO_MEM;
        std::memset(next, 0, sizeof(*next));
        settings.read([&](const GmailStore &store, uint32_t) { *next = store; });
        if (!next->configured || std::strcmp(next->account.id, instance_id) != 0) {
            secure_clear(next, sizeof(*next));
            component::settings_blob_free(next);
            return ESP_OK;
        }
        const uint32_t removed_generation = next->account.generation;
        secure_clear(next, sizeof(*next));
        next->magic = STORE_MAGIC; next->version = STORE_VERSION;
        removed = replace_store(*next, true);
        if (removed == ESP_OK) {
            rewrite_legacy_settings_pending = false;
            latest_data.fail(0, removed_generation, "removed");
            (void)allocate_account_generation();
            cache_reset_pending = true;
            pending_id = pending_job_id;
        }
        secure_clear(next, sizeof(*next));
        component::settings_blob_free(next);
    }
    if (removed == ESP_OK) {
        if (pending_id) {
            // Queued jobs complete synchronously through network_scheduler;
            // running jobs remain owned there until their terminal callback.
            const esp_err_t cancel = network::cancel(network::JobKind::GmailUnreadPoll, pending_id);
            if (cancel == ESP_OK)
                ESP_LOGI(TAG, "Queued Gmail poll cancelled after account deletion");
            else if (cancel != ESP_ERR_INVALID_STATE && cancel != ESP_ERR_NOT_FOUND)
                ESP_LOGW(TAG, "Gmail poll cancellation deferred: %s", esp_err_to_name(cancel));
        }
        component_runtime_notify(COMPONENT_EVENT_CONFIG_CHANGED);
        ESP_LOGI(TAG, "Gmail account deleted; scheduler cleanup requested");
    }
    return removed;
}

esp_err_t gmail_unread_component_copy_views(GmailUnreadComponentView *views,
                                            size_t capacity, size_t &count) {
    count = 0;
    if (!initialized) return ESP_ERR_INVALID_STATE;
    ScopedRuntimeLock state_lock;
    if (!state_lock) return ESP_ERR_TIMEOUT;
    GmailAccountRecord account{};
    esp_err_t copy_result = ESP_OK;
    if (!copy_account(account, nullptr, &copy_result)) {
        secure_clear(&account, sizeof(account));
        return copy_result;
    }
    count = 1;
    if (!views || capacity == 0) { secure_clear(&account, sizeof(account)); return ESP_OK; }
    if (capacity < 1) { count = 0; secure_clear(&account, sizeof(account)); return ESP_ERR_INVALID_SIZE; }
    auto &view = views[0];
    std::memset(&view, 0, sizeof(view));
    (void)component::copy_bounded_text(account.id, view.id);
    view.configured = true;
    (void)latest_data.copy(0, account.generation, view.data, view.meta);
    secure_clear(&account, sizeof(account));
    return ESP_OK;
}

esp_err_t gmail_unread_component_export_legacy(GmailUnreadLegacyExport &out) {
    secure_clear(&out, sizeof(out));
    out.unsupported_fields = GMAIL_LEGACY_EXPORT_UNSUPPORTED_CLIENT_ID |
                             GMAIL_LEGACY_EXPORT_UNSUPPORTED_CLIENT_SECRET;
    if (!legacy_prepared) return ESP_ERR_INVALID_STATE;
    if (!settings_loaded) return ESP_OK;
    settings.read([&](const GmailStore &store, uint32_t revision) {
        out.configured = store.configured != 0;
        out.generation = store.account.generation;
        out.settings_revision = revision;
        std::memcpy(out.id, store.account.id, sizeof(out.id));
        std::memcpy(out.refresh_token, store.account.refresh_token, sizeof(out.refresh_token));
    });
    return ESP_OK;
}

esp_err_t register_gmail_unread_config_endpoint() {
    if (!initialized) return ESP_ERR_INVALID_STATE;
    return wifi_prov_mgr_endpoint_register("gmail-config", config_endpoint_handler, nullptr);
}

