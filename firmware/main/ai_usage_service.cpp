#include "ai_usage_service.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>

#include "ai_usage_component.hpp"
#include "ai_usage_protocol.hpp"
#include "ai_usage_poll_policy.hpp"
#include "claude_usage_protocol.hpp"
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "mbedtls/base64.h"
#include "mbedtls/platform_util.h"
#include "mbedtls/sha256.h"
#include "network_scheduler.hpp"
#include "component_runtime.hpp"
#include "component_config_manager.hpp"
#include "qweather_service.hpp"
#include "provider_origin.hpp"

namespace {
using namespace ai_usage_protocol;
constexpr char TAG[] = "ai-usage-service";
constexpr size_t AUTH_JSON_MAX_BYTES = 8192;
constexpr size_t PROVIDER_BODY_MAX_BYTES = 8192;
static_assert(JWT_MAX_BYTES + 1 + 1024 <= 6144);
constexpr uint32_t PENDING_TTL_SECONDS = 300;
constexpr uint32_t PENDING_TTL_MS = PENDING_TTL_SECONDS * 1000U;
constexpr int64_t PREVIEW_DEADLINE_US = 90LL * 1000000LL;
constexpr int64_t HTTP_TIMEOUT_US = 25000000LL;
constexpr uint32_t AI_USAGE_REFRESH_INTERVAL_MS = 60000;
constexpr int64_t TOKEN_PROACTIVE_REFRESH_US = 6LL * 24LL * 60LL * 60LL * 1000000LL;
constexpr int64_t ACCESS_TOKEN_EXPIRY_MARGIN_US = 5LL * 60LL * 1000000LL;
constexpr int64_t MIN_VALID_UTC_SECONDS = 1700000000LL;

constexpr char CLAUDE_CLIENT_ID[] = CONFIG_MSP_CLAUDE_CLIENT_ID;
constexpr char CLAUDE_REDIRECT[] = "http://localhost:18924/callback";
constexpr char CLAUDE_TOKEN_URL[] = "https://platform.claude.com/v1/oauth/token";
constexpr char CLAUDE_USAGE_URL[] = "https://api.anthropic.com/api/oauth/usage";
struct OAuthMaterial { char verifier[44]{}; char state[44]{}; char code[1025]{}; };
enum class PendingStatus : uint8_t { Empty, Queued, Running, Ready, Committing, Cancelling, Failed, AwaitingCallback };
struct PendingTransaction {
    PendingStatus status = PendingStatus::Empty;
    bool expired_while_running = false;
    bool saved_instance = false;
    bool token_refresh_test = false;
    bool token_refresh_succeeded = false;
    bool claude = false;
    bool oauth_succeeded = false;
    bool five_reset_known = false;
    bool seven_reset_known = false;
    int token_http_status = 0;
    int usage_http_status = 0;
    OAuthMaterial *oauth = nullptr;
    uint32_t revision = 0;
    int64_t fetched_at_utc = 0;
    int64_t refresh_issued_at_utc = 0;
    char *initial_access = nullptr;
    int64_t expires_at_us = 0;
    uint32_t job_id = 0;
    char pending_id[33]{};
    char owner_ticket[33]{};
    char instance_id[AI_USAGE_ID_MAX_BYTES + 1]{};
    AiUsageLanguage language = AiUsageLanguage::Default;
    char refresh_token[AI_USAGE_REFRESH_TOKEN_MAX_BYTES + 1]{};
    char account_id[AI_USAGE_ACCOUNT_ID_MAX_BYTES + 1]{};
    char error[48]{};
    bool has_five_hour = false;
    bool has_seven_day = false;
    float five_hour_used = 0;
    float seven_day_used = 0;
    uint32_t five_hour_reset_seconds = 0;
    uint32_t seven_day_reset_seconds = 0;
};
static_assert(sizeof(PendingTransaction) <= 1024,
              "Pending AI auth transaction must remain within its explicit PSRAM budget");

StaticSemaphore_t pending_mutex_storage{};
SemaphoreHandle_t pending_mutex = nullptr;
PendingTransaction *pending = nullptr;
bool initialized = false;

struct PeriodicAccount {
    bool used = false;
    bool in_flight = false;
    uint8_t failures = 0;
    uint32_t revision = 0;
    uint32_t job_id = 0;
    int64_t next_due_us = 0;
    int64_t access_expires_us = 0;
    int64_t last_refresh_us = 0;
    char instance_id[AI_USAGE_ID_MAX_BYTES + 1]{};
    char access_token[4097]{};
};
PeriodicAccount *periodic_accounts = nullptr;
StaticSemaphore_t periodic_mutex_storage{};
SemaphoreHandle_t periodic_mutex = nullptr;
uint32_t next_periodic_job_id = 1;
PeriodicAccount *find_periodic_locked(const char *id, uint32_t revision);

class PendingLock final {
public:
    explicit PendingLock(TickType_t timeout = pdMS_TO_TICKS(250))
        : held_(pending_mutex && xSemaphoreTake(pending_mutex, timeout) == pdTRUE) {}
    ~PendingLock() { if (held_) xSemaphoreGive(pending_mutex); }
    bool held() const { return held_; }
    void release() { if (held_) { xSemaphoreGive(pending_mutex); held_ = false; } }
private:
    bool held_ = false;
};

uint32_t pending_expiration_job(void *context, uint32_t events);
uint32_t ai_usage_runtime_job(void *context, uint32_t events);

int64_t current_refresh_issued_at_utc() {
    const int64_t now = static_cast<int64_t>(std::time(nullptr));
    return now >= MIN_VALID_UTC_SECONDS ? now : 0;
}

bool jwt_account_id(char *token, char *account, size_t account_capacity) {
    if (!token || !account || !account_capacity) return false;
    char *first = std::strchr(token, '.');
    if (!first) return false;
    char *second = std::strchr(first + 1, '.');
    if (!second) return false;
    const size_t encoded_length = static_cast<size_t>(second - (first + 1));
    if (!encoded_length || encoded_length > JWT_MAX_BYTES) return false;
    char *encoded = static_cast<char *>(heap_caps_malloc(encoded_length + 5, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    uint8_t *decoded = static_cast<uint8_t *>(heap_caps_malloc(JWT_MAX_BYTES + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (!encoded || !decoded) { if (encoded) heap_caps_free(encoded); if (decoded) heap_caps_free(decoded); return false; }
    std::memcpy(encoded, first + 1, encoded_length);
    size_t padded_length = encoded_length;
    for (size_t index = 0; index < encoded_length; ++index) {
        if (encoded[index] == '-') encoded[index] = '+';
        else if (encoded[index] == '_') encoded[index] = '/';
    }
    while (padded_length % 4) encoded[padded_length++] = '=';
    encoded[padded_length] = '\0';
    size_t decoded_length = 0;
    const int decoded_result = mbedtls_base64_decode(decoded, JWT_MAX_BYTES, &decoded_length,
        reinterpret_cast<const unsigned char *>(encoded), padded_length);
    bool found = false;
    if (decoded_result == 0 && decoded_length <= JWT_MAX_BYTES) {
        JsonParser parser{reinterpret_cast<const char *>(decoded),
            reinterpret_cast<const char *>(decoded) + decoded_length, 0, nullptr, nullptr,
            account, account_capacity, false};
        skip_ws(parser);
        if (parser.cursor < parser.end && *parser.cursor == '{' && parse_object(parser, 0, false, false, true)) {
            skip_ws(parser);
            found = parser.cursor == parser.end && parser.claim_seen;
        }
    }
    mbedtls_platform_zeroize(encoded, encoded_length + 5);
    mbedtls_platform_zeroize(decoded, JWT_MAX_BYTES + 1);
    heap_caps_free(encoded);
    heap_caps_free(decoded);
    return found;
}

bool valid_instance_id(const char *value) {
    if (!value || !value[0] || std::strlen(value) > AI_USAGE_ID_MAX_BYTES) return false;
    for (const unsigned char *ch = reinterpret_cast<const unsigned char *>(value); *ch; ++ch)
        if (!((*ch >= 'A' && *ch <= 'Z') || (*ch >= 'a' && *ch <= 'z') ||
              (*ch >= '0' && *ch <= '9') || *ch == '_' || *ch == '-')) return false;
    return true;
}

void clear_pending_locked() {
    (void)component_runtime_unregister(pending_expiration_job, nullptr);
    if (pending) {
        if (pending->oauth) {
            mbedtls_platform_zeroize(pending->oauth, sizeof(*pending->oauth));
            heap_caps_free(pending->oauth);
        }
        if (pending->initial_access) {
            mbedtls_platform_zeroize(pending->initial_access, 4097);
            heap_caps_free(pending->initial_access);
        }
        mbedtls_platform_zeroize(pending, sizeof(*pending));
        heap_caps_free(pending);
        pending = nullptr;
    }
}

void expire_pending_locked(int64_t now) {
    if (!pending || pending->status == PendingStatus::Empty || now < pending->expires_at_us) return;
    if (pending->status == PendingStatus::Queued || pending->status == PendingStatus::Running || pending->status == PendingStatus::Committing ||
        pending->status == PendingStatus::Cancelling)
        pending->expired_while_running = true;
    else clear_pending_locked();
}

uint32_t pending_expiration_job(void *, uint32_t) {
    PendingLock lock;
    if (!lock.held()) return 1000;
    if (!pending || pending->status == PendingStatus::Empty)
        return COMPONENT_RUNTIME_NO_RESCHEDULE;
    const int64_t now = esp_timer_get_time();
    if (now < pending->expires_at_us) {
        const uint64_t remaining_us = static_cast<uint64_t>(pending->expires_at_us - now);
        return static_cast<uint32_t>(std::min<uint64_t>((remaining_us + 999U) / 1000U, PENDING_TTL_MS));
    }
    if (pending->status == PendingStatus::Queued || pending->status == PendingStatus::Running || pending->status == PendingStatus::Committing ||
        pending->status == PendingStatus::Cancelling) {
        pending->expired_while_running = true;
        const uint32_t job_id = pending->job_id;
        lock.release();
        (void)network::cancel(network::JobKind::CodexUsagePreview, job_id);
        return 1000;
    }
    clear_pending_locked();
    return COMPONENT_RUNTIME_NO_RESCHEDULE;
}

const char *pending_status_text(PendingStatus status) {
    switch (status) {
        case PendingStatus::Queued: return "queued";
        case PendingStatus::Running: return "running";
        case PendingStatus::AwaitingCallback: return "awaiting_callback";
        case PendingStatus::Ready: return "ready";
        case PendingStatus::Committing: return "saving";
        case PendingStatus::Cancelling: return "cancelling";
        case PendingStatus::Failed: return "failed";
        default: return "empty";
    }
}

struct ProviderWork {
    char refresh_token[AI_USAGE_REFRESH_TOKEN_MAX_BYTES + 1]{};
    char account_id[AI_USAGE_ACCOUNT_ID_MAX_BYTES + 1]{};
    char owner_ticket[33]{};
    char authorization[4130]{};
    char form[2048]{};
    char response[PROVIDER_BODY_MAX_BYTES + 1]{};
    ParsedProviderTokens token_response{};
};
static_assert(sizeof(ProviderWork) <= 24 * 1024);
static_assert(sizeof(ParsedAuth) <= 10 * 1024);

bool parse_token_response(const char *body, size_t length, ParsedProviderTokens &tokens) {
    const bool valid = parse_provider_tokens(body, length, tokens);
    if (valid) {
        ESP_LOGI(TAG, "Codex token response accepted: expires_in_s=%lu",
            static_cast<unsigned long>(tokens.expires_in_seconds));
    } else {
        double expires = 0;
        const bool has_expiry = numeric_member({body, body + length}, "expires_in", expires);
        ESP_LOGW(TAG, "Codex token response rejected: bytes=%u access_seen=%u refresh_seen=%u expiry_present=%u expires_in_s=%.0f",
            static_cast<unsigned>(length), tokens.access_seen, tokens.refresh_seen, has_expiry, expires);
    }
    return valid;
}

bool url_encode(const char *source, char *target, size_t capacity) {
    static constexpr char HEX[] = "0123456789ABCDEF";
    size_t used = 0;
    for (const unsigned char *ch = reinterpret_cast<const unsigned char *>(source); *ch; ++ch) {
        const bool safe = (*ch >= 'a' && *ch <= 'z') || (*ch >= 'A' && *ch <= 'Z') ||
            (*ch >= '0' && *ch <= '9') || *ch == '-' || *ch == '_' || *ch == '.' || *ch == '~';
        const size_t needed = safe ? 1 : 3;
        if (used + needed + 1 > capacity) return false;
        if (safe) target[used++] = static_cast<char>(*ch);
        else { target[used++] = '%'; target[used++] = HEX[*ch >> 4]; target[used++] = HEX[*ch & 0x0f]; }
    }
    target[used] = '\0';
    return true;
}

esp_err_t exchange(const char *url, esp_http_client_method_t method, const char *authorization,
                   const char *account, const char *content_type, const char *body,
                   char *response, size_t response_capacity, size_t &response_length,
                   int &status, int64_t deadline_us) {
    response_length = 0;
    status = 0;
    if (!url || !response || response_capacity < 2 || deadline_us <= esp_timer_get_time()) return ESP_ERR_INVALID_ARG;
    response[0] = '\0';
    esp_http_client_config_t config{};
    config.url = url;
    config.method = method;
    config.timeout_ms = static_cast<int>(std::min<int64_t>(HTTP_TIMEOUT_US / 1000,
        std::max<int64_t>(1, (deadline_us - esp_timer_get_time()) / 1000)));
    config.buffer_size = 1024;
    // The bearer token may be up to 4096 B. Keep the serialized headers in
    // bounded PSRAM scratch; do not consume the internal/DMA reserve.
    config.buffer_size_tx = 6144;
    config.buffer_size_tx_spiram = true;
    const bool claude = std::strcmp(url, CLAUDE_TOKEN_URL) == 0 || std::strcmp(url, CLAUDE_USAGE_URL) == 0;
    config.user_agent = claude ? "claude-code/2.0.32" : "moshuiping-codex-usage/1";
    config.keep_alive_enable = false;
    config.disable_auto_redirect = true;
    config.crt_bundle_attach = esp_crt_bundle_attach;
    esp_http_client_handle_t client = esp_http_client_init(&config);
    if (!client) return ESP_ERR_NO_MEM;
    auto bound_timeout = [&]() {
        const int64_t remaining_us = deadline_us - esp_timer_get_time();
        if (remaining_us <= 0) return false;
        return esp_http_client_set_timeout_ms(client, static_cast<int>(std::max<int64_t>(1,
            std::min<int64_t>(HTTP_TIMEOUT_US, remaining_us) / 1000))) == ESP_OK;
    };
    esp_err_t result = esp_http_client_set_header(client, "Accept", "application/json");
    if (result == ESP_OK && claude) result = esp_http_client_set_header(client, "anthropic-beta", "oauth-2025-04-20");
    if (result == ESP_OK && authorization) result = esp_http_client_set_header(client, "Authorization", authorization);
    if (result == ESP_OK && account && account[0]) result = esp_http_client_set_header(client, "ChatGPT-Account-Id", account);
    if (result == ESP_OK && content_type) result = esp_http_client_set_header(client, "Content-Type", content_type);
    if (result == ESP_OK) result = esp_http_client_set_header(client, "Accept-Encoding", "identity");
    bool opened = false;
    const int body_length = body ? static_cast<int>(std::strlen(body)) : 0;
    if (result == ESP_OK) {
        result = esp_http_client_open(client, body_length);
        opened = result == ESP_OK;
    }
    if (result == ESP_OK && body_length) {
        if (!bound_timeout()) result = ESP_ERR_TIMEOUT;
        else if (esp_http_client_write(client, body, body_length) != body_length) result = ESP_FAIL;
    }
    if (result == ESP_OK && !bound_timeout()) result = ESP_ERR_TIMEOUT;
    if (result == ESP_OK) {
        const int64_t content_length = esp_http_client_fetch_headers(client);
        status = esp_http_client_get_status_code(client);
        if (content_length < 0) result = ESP_FAIL;
        else if (content_length > static_cast<int64_t>(response_capacity - 1)) result = ESP_ERR_INVALID_SIZE;
    }
    while (result == ESP_OK && response_length < response_capacity - 1) {
        if (!bound_timeout()) { result = ESP_ERR_TIMEOUT; break; }
        const size_t remaining = response_capacity - 1 - response_length;
        const int read = esp_http_client_read(client, response + response_length,
            static_cast<int>(std::min<size_t>(remaining, 512)));
        if (read < 0) { result = ESP_FAIL; break; }
        if (read == 0) break;
        response_length += static_cast<size_t>(read);
    }
    if (result == ESP_OK && response_length == response_capacity - 1) {
        char extra = 0;
        const int read = esp_http_client_read(client, &extra, 1);
        if (read > 0) result = ESP_ERR_INVALID_SIZE;
        else if (read < 0) result = ESP_FAIL;
    }
    if (result == ESP_OK && !esp_http_client_is_complete_data_received(client)) result = ESP_FAIL;
    if (opened) esp_http_client_close(client);
    esp_http_client_cleanup(client);
    if (result == ESP_OK) response[response_length] = '\0';
    return result;
}

esp_err_t exchange_claude_usage(ProviderWork &work, size_t &length, int &status, int64_t deadline_us) {
    return exchange(CLAUDE_USAGE_URL, HTTP_METHOD_GET, work.authorization, nullptr, nullptr, nullptr,
        work.response, sizeof(work.response), length, status, deadline_us);
}

esp_err_t exchange_claude_refresh(ProviderWork &work, size_t &length, int &status, int64_t deadline_us) {
    if (!claude_usage_protocol::refresh_body(work.form, sizeof(work.form), CLAUDE_CLIENT_ID, work.refresh_token))
        return ESP_ERR_INVALID_ARG;
    return exchange(CLAUDE_TOKEN_URL, HTTP_METHOD_POST, nullptr, nullptr, "application/json", work.form,
        work.response, sizeof(work.response), length, status, deadline_us);
}

esp_err_t exchange_codex(bool refresh, ProviderWork &work, size_t &length, int &status, int64_t deadline_us) {
    char url[provider_origin::max_origin_bytes + 40]{};
    size_t origin_length = 0;
    const esp_err_t result = provider_origin::read_service_origin(url, sizeof(url), origin_length);
    if (result != ESP_OK) return result;
    const char *path = refresh ? "/api/v1/provider/codex/refresh" : "/api/v1/provider/codex/usage";
    const int written = std::snprintf(url + origin_length, sizeof(url) - origin_length, "%s", path);
    if (written <= 0 || static_cast<size_t>(written) >= sizeof(url) - origin_length) return ESP_ERR_INVALID_SIZE;
    return exchange(url, HTTP_METHOD_POST, refresh ? nullptr : work.authorization,
        refresh ? nullptr : work.account_id, refresh ? "application/x-www-form-urlencoded" : nullptr,
        refresh ? work.form : nullptr, work.response, sizeof(work.response), length, status, deadline_us);
}

network::JobResult run_claude_preview(const network::Job &job, const char *pending_id) {
    network::ScopedTlsSessionLease tls;
    const int64_t now = esp_timer_get_time();
    const uint32_t left = job.deadlineUs > now ? static_cast<uint32_t>(std::min<int64_t>(30000, (job.deadlineUs - now) / 1000)) : 0;
    if (!left || tls.acquire(left) != ESP_OK) return {"tls-admission", false};
    auto *work = static_cast<ProviderWork *>(heap_caps_calloc(1, sizeof(ProviderWork), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (!work) return {"no-memory", false};
    esp_err_t result = ESP_OK;
    const char *failure = "OAUTH_EXCHANGE_FAILED";
    {
        PendingLock lock(portMAX_DELAY);
        if (!pending || std::strcmp(pending->pending_id, pending_id) || !pending->oauth || pending->expired_while_running ||
            esp_timer_get_time() >= pending->expires_at_us || !qweather_service_http_ticket_is_active(pending->owner_ticket)) result = ESP_ERR_INVALID_STATE;
        else {
            const auto &oauth = *pending->oauth;
            const int n = std::snprintf(work->form, sizeof(work->form),
                "{\"grant_type\":\"authorization_code\",\"code\":\"%s\",\"client_id\":\"%s\",\"redirect_uri\":\"%s\",\"code_verifier\":\"%s\",\"state\":\"%s\"}",
                oauth.code, CLAUDE_CLIENT_ID, CLAUDE_REDIRECT, oauth.verifier, oauth.state);
            if (n <= 0 || static_cast<size_t>(n) >= sizeof(work->form)) result = ESP_ERR_INVALID_SIZE;
            mbedtls_platform_zeroize(pending->oauth, sizeof(*pending->oauth));
            heap_caps_free(pending->oauth); pending->oauth = nullptr;
        }
    }
    size_t length = 0; int http_status = 0;
    if (result == ESP_OK) result = exchange(CLAUDE_TOKEN_URL, HTTP_METHOD_POST, nullptr, nullptr, "application/json",
        work->form, work->response, sizeof(work->response), length, http_status, job.deadlineUs);
    mbedtls_platform_zeroize(work->form, sizeof(work->form));
    bool authorized_ok = false;
    if (result == ESP_OK && http_status == 200) {
        authorized_ok = parse_provider_tokens(work->response, length, work->token_response, 28800);
        if (!authorized_ok) result = ESP_ERR_INVALID_RESPONSE;
        else if (!work->token_response.refresh_token[0] || std::strpbrk(work->token_response.refresh_token, "\"\\")) {
            result = ESP_ERR_INVALID_RESPONSE;
            failure = "CLAUDE_REFRESH_TOKEN_INVALID";
        }
    } else if (result == ESP_OK) result = ESP_FAIL;
    ESP_LOGI(TAG, "Claude OAuth exchange: http_status=%d authorized=%u result=%s", http_status, authorized_ok, esp_err_to_name(result));
    mbedtls_platform_zeroize(work->response, sizeof(work->response));
    claude_usage_protocol::Preview preview{};
    int usage_status = 0;
    if (result == ESP_OK) {
        PendingLock lock(portMAX_DELAY);
        if (!pending || std::strcmp(pending->pending_id, pending_id) || pending->expired_while_running ||
            esp_timer_get_time() >= pending->expires_at_us || !qweather_service_http_ticket_is_active(pending->owner_ticket)) result = ESP_ERR_INVALID_STATE;
    }
    if (result == ESP_OK) {
        std::snprintf(work->authorization, sizeof(work->authorization), "Bearer %s", work->token_response.access_token);
        result = exchange_claude_usage(*work, length, usage_status, job.deadlineUs);
        failure = usage_status == 429 ? "RATE_LIMITED" : usage_status == 401 || usage_status == 403 ? "AUTH_INVALID" : "CLAUDE_USAGE_FAILED";
        if (result == ESP_OK && usage_status != 200) result = ESP_FAIL;
        if (result == ESP_OK && !claude_usage_protocol::usage(work->response, preview, static_cast<int64_t>(std::time(nullptr)))) {
            result = ESP_ERR_INVALID_RESPONSE; failure = "CLAUDE_USAGE_INVALID";
        }
        if (result == ESP_OK && !preview.usage.has_five_hour && !preview.usage.has_seven_day) {
            result = ESP_ERR_NOT_FOUND; failure = "CLAUDE_NO_QUOTA_WINDOWS";
        }
        ESP_LOGI(TAG, "Claude usage preview: http_status=%d result=%s five_hour=%u seven_day=%u", usage_status,
            esp_err_to_name(result), preview.usage.has_five_hour, preview.usage.has_seven_day);
    }
    if (tls.held()) tls.release();
    {
        PendingLock lock(portMAX_DELAY);
        if (pending && !std::strcmp(pending->pending_id, pending_id)) {
            pending->oauth_succeeded = authorized_ok;
            pending->token_http_status = http_status;
            pending->usage_http_status = usage_status;
            if (result == ESP_OK && !pending->expired_while_running) {
                pending->fetched_at_utc = static_cast<int64_t>(std::time(nullptr));
                pending->refresh_issued_at_utc = current_refresh_issued_at_utc();
                std::snprintf(pending->refresh_token, sizeof(pending->refresh_token), "%s", work->token_response.refresh_token);
                pending->has_five_hour = preview.usage.has_five_hour;
                pending->has_seven_day = preview.usage.has_seven_day;
                pending->five_hour_used = preview.usage.five_hour_used;
                pending->seven_day_used = preview.usage.seven_day_used;
                pending->five_hour_reset_seconds = preview.usage.five_hour_reset_seconds;
                pending->seven_day_reset_seconds = preview.usage.seven_day_reset_seconds;
                pending->five_reset_known = preview.five_reset_known;
                pending->seven_reset_known = preview.seven_reset_known;
            } else std::snprintf(pending->error, sizeof(pending->error), "%s", failure);
        }
    }
    mbedtls_platform_zeroize(work, sizeof(*work)); heap_caps_free(work);
    return result == ESP_OK ? network::JobResult{} : network::JobResult{failure, false};
}

network::JobResult run_codex_preview(const network::Job &job, const char *prerequisite_error, void *) {
    if (prerequisite_error) return {prerequisite_error, false};
    if (job.payloadLength != 33) return {"invalid-payload", false};
    char pending_id[33]{};
    std::memcpy(pending_id, job.payload, 33);
    PendingLock lock;
    if (!lock.held() || !pending || pending->status != PendingStatus::Queued ||
        std::strcmp(pending->pending_id, pending_id) != 0) return {"pending-not-found", false};
    if (esp_timer_get_time() >= pending->expires_at_us) { pending->expired_while_running = true; return {"pending-expired", false}; }
    if (!qweather_service_http_ticket_is_active(pending->owner_ticket)) {
        pending->expired_while_running = true;
        return {"owner-ticket-expired", false};
    }
    pending->status = PendingStatus::Running;
    const bool token_refresh_test = pending->token_refresh_test;
    const bool claude = pending->claude;
    lock.release();
    if (claude) return run_claude_preview(job, pending_id);
    network::ScopedTlsSessionLease tls;
    const int64_t admission_now = esp_timer_get_time();
    const uint32_t left_ms = job.deadlineUs > admission_now
        ? static_cast<uint32_t>(std::min<int64_t>(30000, (job.deadlineUs - admission_now) / 1000)) : 0;
    if (!left_ms || tls.acquire(left_ms) != ESP_OK) return {"tls-admission", false};
    PendingLock acquired_lock(portMAX_DELAY);
    if (!pending || std::strcmp(pending->pending_id, pending_id) || pending->expired_while_running ||
        esp_timer_get_time() >= pending->expires_at_us || esp_timer_get_time() >= job.deadlineUs ||
        !qweather_service_http_ticket_is_active(pending->owner_ticket)) return {"cancelled", false};
    auto *work = static_cast<ProviderWork *>(heap_caps_calloc(1, sizeof(ProviderWork), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (!work) { std::strcpy(pending->error, "no-memory"); return {"no-memory", false}; }
    const bool saved_instance = pending->saved_instance;
    uint32_t saved_revision = pending->revision;
    char saved_instance_id[AI_USAGE_ID_MAX_BYTES + 1]{};
    if (saved_instance) std::strcpy(saved_instance_id, pending->instance_id);
    std::strcpy(work->refresh_token, pending->refresh_token);
    std::strcpy(work->account_id, pending->account_id);
    std::strcpy(work->owner_ticket, pending->owner_ticket);
    if (pending->initial_access) {
        std::strcpy(work->token_response.access_token, pending->initial_access);
        mbedtls_platform_zeroize(pending->initial_access, 4097);
        heap_caps_free(pending->initial_access); pending->initial_access = nullptr;
    }
    acquired_lock.release();

    esp_err_t result = ESP_OK;
    const char *failure = "provider-request-failed";
    UsagePreview preview{};
    // A newly uploaded auth.json may contain a still-valid access token and a
    // stale refresh token. Verify the renewable credential itself so commit
    // can persist the server-issued replacement, not the imported old token.
    bool need_refresh = !saved_instance || work->token_response.access_token[0] == '\0';
    for (unsigned attempt = 0; result == ESP_OK && attempt < 2; ++attempt) {
        {
            PendingLock current(portMAX_DELAY);
            if (!pending || std::strcmp(pending->pending_id, pending_id) || pending->expired_while_running ||
                esp_timer_get_time() >= pending->expires_at_us) { result = ESP_ERR_INVALID_STATE; failure = "cancelled"; break; }
        }
        size_t response_length = 0; int http_status = 0;
        if (need_refresh) {
            char *encoded = static_cast<char *>(heap_caps_malloc(1537, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
            if (!encoded) { result = ESP_ERR_NO_MEM; break; }
            if (!url_encode(work->refresh_token, encoded, 1537)) result = ESP_ERR_INVALID_SIZE;
            if (result == ESP_OK) {
                const int n = std::snprintf(work->form, sizeof(work->form),
                    "refresh_token=%s", encoded);
                if (n <= 0 || static_cast<size_t>(n) >= sizeof(work->form)) result = ESP_ERR_INVALID_SIZE;
            }
            mbedtls_platform_zeroize(encoded, 1537); heap_caps_free(encoded);
            if (result == ESP_OK) result = exchange_codex(true, *work, response_length, http_status, job.deadlineUs);
            mbedtls_platform_zeroize(work->form, sizeof(work->form));
            if (result == ESP_OK && http_status != 200) { failure = http_status == 429 ? "rate-limited" :
                http_status == 400 || http_status == 401 || http_status == 403 ? "reauthorize" : "token-http-error"; result = ESP_FAIL; }
            mbedtls_platform_zeroize(&work->token_response, sizeof(work->token_response));
            if (result == ESP_OK && !parse_token_response(work->response, response_length, work->token_response)) {
                result = ESP_ERR_INVALID_RESPONSE; failure = "token-response-invalid";
            }
            if (result == ESP_OK && !work->token_response.refresh_token[0]) {
                result = ESP_ERR_INVALID_RESPONSE; failure = "token-response-missing-refresh-token";
            }
            // Persist rotated credentials before the following usage request can fail.
            if (result == ESP_OK && work->token_response.refresh_token[0]) {
                const int64_t refresh_issued_at_utc = current_refresh_issued_at_utc();
                char rotation_instance[AI_USAGE_ID_MAX_BYTES + 1]{};
                uint32_t rotation_revision = 0;
                bool persist_rotation = false;
                {
                    PendingLock current(portMAX_DELAY);
                    if (pending && std::strcmp(pending->pending_id, pending_id) == 0) {
                        persist_rotation = pending->saved_instance;
                        if (persist_rotation) {
                            std::strcpy(rotation_instance, pending->instance_id);
                            rotation_revision = pending->revision;
                        } else {
                            std::strcpy(pending->refresh_token, work->token_response.refresh_token);
                            pending->refresh_issued_at_utc = refresh_issued_at_utc;
                        }
                    } else { result = ESP_ERR_INVALID_STATE; failure = "cancelled"; }
                }
                if (result == ESP_OK && persist_rotation) {
                    uint32_t updated_revision = rotation_revision;
                    result = component_config::rotate_ai_usage_token(rotation_instance, rotation_revision,
                        work->token_response.refresh_token, refresh_issued_at_utc, updated_revision);
                    if (result != ESP_OK) failure = "rotation-save-failed";
                    else {
                        PendingLock current(portMAX_DELAY);
                        if (pending && std::strcmp(pending->pending_id, pending_id) == 0) {
                            std::strcpy(pending->refresh_token, work->token_response.refresh_token);
                            pending->refresh_issued_at_utc = refresh_issued_at_utc;
                            pending->revision = updated_revision;
                            saved_revision = updated_revision;
                        } else { result = ESP_ERR_INVALID_STATE; failure = "cancelled"; }
                    }
                }
                mbedtls_platform_zeroize(rotation_instance, sizeof(rotation_instance));
            }
            if (result == ESP_OK) {
                const int64_t refreshed_at_us = esp_timer_get_time();
                if (saved_instance && periodic_mutex && xSemaphoreTake(periodic_mutex, portMAX_DELAY) == pdTRUE) {
                    PeriodicAccount *cached = find_periodic_locked(saved_instance_id, saved_revision);
                    if (cached) {
                        mbedtls_platform_zeroize(cached->access_token, sizeof(cached->access_token));
                        std::snprintf(cached->access_token, sizeof(cached->access_token), "%s", work->token_response.access_token);
                        cached->access_expires_us = refreshed_at_us +
                            static_cast<int64_t>(work->token_response.expires_in_seconds) * 1000000LL;
                        cached->last_refresh_us = refreshed_at_us;
                    }
                    xSemaphoreGive(periodic_mutex);
                }
            }
        }
        if (result == ESP_OK && token_refresh_test) break;
        mbedtls_platform_zeroize(work->response, sizeof(work->response));
        if (result != ESP_OK) break;
        {
            PendingLock current(portMAX_DELAY);
            if (!pending || std::strcmp(pending->pending_id, pending_id) || pending->expired_while_running) {
                result = ESP_ERR_INVALID_STATE; failure = "cancelled"; break;
            }
        }
        std::snprintf(work->authorization, sizeof(work->authorization), "Bearer %s", work->token_response.access_token);
        result = exchange_codex(false, *work, response_length, http_status, job.deadlineUs);
        if (result == ESP_OK && (http_status == 401 || http_status == 403) && !need_refresh) {
            need_refresh = true; continue;
        }
        if (result == ESP_OK && http_status != 200) { failure = http_status == 429 ? "rate-limited" :
            http_status == 401 || http_status == 403 ? "reauthorize" : "usage-http-error"; result = ESP_FAIL; }
        if (result == ESP_OK && !read_usage_preview(work->response, preview)) {
            result = ESP_ERR_INVALID_RESPONSE; failure = "usage-response-invalid";
        }
        break;
    }
    if (tls.held()) tls.release();

    PendingLock completion_lock(portMAX_DELAY);
    if (completion_lock.held() && pending && std::strcmp(pending->pending_id, pending_id) == 0) {
        if (pending->expired_while_running || esp_timer_get_time() >= pending->expires_at_us ||
            !qweather_service_http_ticket_is_active(pending->owner_ticket)) pending->expired_while_running = true;
        else if (result == ESP_OK) {
            if (token_refresh_test) {
                pending->token_refresh_succeeded = true;
            } else {
                pending->fetched_at_utc = static_cast<int64_t>(std::time(nullptr));
                pending->has_five_hour = preview.has_five_hour;
                pending->has_seven_day = preview.has_seven_day;
                pending->five_hour_used = preview.five_hour_used;
                pending->seven_day_used = preview.seven_day_used;
                pending->five_hour_reset_seconds = preview.five_hour_reset_seconds;
                pending->seven_day_reset_seconds = preview.seven_day_reset_seconds;
                if (work->token_response.refresh_token[0]) {
                    mbedtls_platform_zeroize(pending->refresh_token, sizeof(pending->refresh_token));
                    std::strcpy(pending->refresh_token, work->token_response.refresh_token);
                }
                // Terminal callback makes the result observable as Ready.
                if (pending->saved_instance) {
                    AiUsageData data{pending->fetched_at_utc,
                        pending->fetched_at_utc + preview.five_hour_reset_seconds,
                        pending->fetched_at_utc + preview.seven_day_reset_seconds,
                        preview.five_hour_used, preview.seven_day_used, preview.has_five_hour, preview.has_seven_day};
                    ai_usage_component_publish(pending->instance_id, pending->revision, &data, nullptr);
                }
            }
        } else {
            std::snprintf(pending->error, sizeof(pending->error), "%s",
                result == ESP_ERR_NO_MEM ? "no-memory" : result == ESP_ERR_TIMEOUT ? "provider-timeout" :
                failure);
            if (pending->saved_instance) ai_usage_component_publish(pending->instance_id, pending->revision, nullptr, pending->error);
        }
    }
    mbedtls_platform_zeroize(work, sizeof(*work));
    heap_caps_free(work);
    mbedtls_platform_zeroize(&preview, sizeof(preview));
    mbedtls_platform_zeroize(saved_instance_id, sizeof(saved_instance_id));
    mbedtls_platform_zeroize(pending_id, sizeof(pending_id));
    return result == ESP_OK ? network::JobResult{} : network::JobResult{"codex-preview-failed", false};
}

struct PeriodicJobPayload {
    char instance_id[AI_USAGE_ID_MAX_BYTES + 1]{};
    uint32_t revision = 0;
};
static_assert(sizeof(PeriodicJobPayload) <= network::JOB_PAYLOAD_BYTES);

PeriodicAccount *find_periodic_locked(const char *id, uint32_t revision) {
    if (!periodic_accounts || !id) return nullptr;
    for (size_t index = 0; index < AI_USAGE_MAX_INSTANCES; ++index) {
        auto &slot = periodic_accounts[index];
        if (slot.used && slot.revision == revision && std::strcmp(slot.instance_id, id) == 0)
            return &slot;
    }
    return nullptr;
}

network::JobResult run_periodic_usage(const network::Job &job, const char *prerequisite_error, void *) {
    if (prerequisite_error) return {prerequisite_error, false};
    if (job.payloadLength != sizeof(PeriodicJobPayload)) return {"invalid-ai-poll-payload", false};
    PeriodicJobPayload payload{};
    std::memcpy(&payload, job.payload, sizeof(payload));
    if (!valid_instance_id(payload.instance_id)) return {"invalid-ai-poll-instance", false};

    auto *work = static_cast<ProviderWork *>(heap_caps_calloc(1, sizeof(ProviderWork), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (!work) return {"no-memory", false};
    uint32_t current_revision = 0;
    int64_t refresh_issued_at_utc = 0;
    bool claude = false;
    const bool copied = ai_usage_component_copy_codex(payload.instance_id,
        work->refresh_token, sizeof(work->refresh_token), work->account_id, sizeof(work->account_id),
        &current_revision, nullptr, &refresh_issued_at_utc, &claude);
    if (!copied || current_revision != payload.revision) {
        mbedtls_platform_zeroize(work, sizeof(*work)); heap_caps_free(work);
        mbedtls_platform_zeroize(&payload, sizeof(payload));
        return {"ai-account-changed", false};
    }

    bool need_refresh = true;
    uint32_t active_revision = payload.revision;
    int64_t access_expires_us = 0;
    int64_t last_refresh_us = 0;
    if (periodic_mutex && xSemaphoreTake(periodic_mutex, pdMS_TO_TICKS(250)) == pdTRUE) {
        PeriodicAccount *cached = find_periodic_locked(payload.instance_id, payload.revision);
        if (cached) {
            access_expires_us = cached->access_expires_us;
            last_refresh_us = cached->last_refresh_us;
            if (cached->access_token[0])
                std::snprintf(work->token_response.access_token, sizeof(work->token_response.access_token), "%s", cached->access_token);
            const int64_t now = esp_timer_get_time();
            const int64_t now_utc = current_refresh_issued_at_utc();
            const bool refresh_token_due = refresh_issued_at_utc == 0 || now_utc == 0 ||
                now_utc < refresh_issued_at_utc ||
                now_utc - refresh_issued_at_utc >= TOKEN_PROACTIVE_REFRESH_US / 1000000LL;
            need_refresh = !work->token_response.access_token[0] || access_expires_us <= now + ACCESS_TOKEN_EXPIRY_MARGIN_US ||
                (!claude && (refresh_token_due || last_refresh_us == 0 || now - last_refresh_us >= TOKEN_PROACTIVE_REFRESH_US));
        }
        xSemaphoreGive(periodic_mutex);
    }

    network::ScopedTlsSessionLease tls;
    const int64_t now = esp_timer_get_time();
    const uint32_t left_ms = job.deadlineUs > now
        ? static_cast<uint32_t>(std::min<int64_t>(30000, (job.deadlineUs - now) / 1000)) : 0;
    esp_err_t result = left_ms ? tls.acquire(left_ms) : ESP_ERR_TIMEOUT;
    const char *failure = result == ESP_OK ? "provider-request-failed" : "tls-admission";
    UsagePreview preview{};
    bool five_reset_known = true, seven_reset_known = true;
    const char *stage = "tls";
    int last_http_status = 0;
    for (unsigned attempt = 0; result == ESP_OK && attempt < 2; ++attempt) {
        size_t response_length = 0;
        int http_status = 0;
        if (need_refresh) {
            stage = "token";
            if (claude) {
                result = exchange_claude_refresh(*work, response_length, http_status, job.deadlineUs);
            } else {
                char *encoded = static_cast<char *>(heap_caps_malloc(1537, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
                if (!encoded) { result = ESP_ERR_NO_MEM; failure = "no-memory"; break; }
                if (!url_encode(work->refresh_token, encoded, 1537)) result = ESP_ERR_INVALID_SIZE;
                if (result == ESP_OK) {
                    const int n = std::snprintf(work->form, sizeof(work->form),
                        "refresh_token=%s", encoded);
                    if (n <= 0 || static_cast<size_t>(n) >= sizeof(work->form)) result = ESP_ERR_INVALID_SIZE;
                }
                mbedtls_platform_zeroize(encoded, 1537); heap_caps_free(encoded);
                if (result == ESP_OK) result = exchange_codex(true, *work, response_length, http_status, job.deadlineUs);
            }
            last_http_status = http_status;
            mbedtls_platform_zeroize(work->form, sizeof(work->form));
            if (result == ESP_OK && http_status != 200) {
                failure = http_status == 429 ? "rate-limited" :
                    http_status == 400 || http_status == 401 || http_status == 403 ? "reauthorize" : "token-http-error";
                result = ESP_FAIL;
            }
            mbedtls_platform_zeroize(&work->token_response, sizeof(work->token_response));
            if (result == ESP_OK && !(claude ? parse_provider_tokens(work->response, response_length, work->token_response, 28800) :
                parse_token_response(work->response, response_length, work->token_response))) {
                result = ESP_ERR_INVALID_RESPONSE; failure = "token-response-invalid";
            }
            if (result == ESP_OK && !claude && !work->token_response.refresh_token[0]) {
                result = ESP_ERR_INVALID_RESPONSE; failure = "token-response-missing-refresh-token";
            }
            if (result == ESP_OK && work->token_response.refresh_token[0]) {
                const int64_t refresh_issued_at_utc = current_refresh_issued_at_utc();
                result = component_config::rotate_ai_usage_token(payload.instance_id, payload.revision,
                    work->token_response.refresh_token, refresh_issued_at_utc, active_revision);
                if (result != ESP_OK) failure = "rotation-save-failed";
            }
            if (result != ESP_OK) break;
            access_expires_us = esp_timer_get_time() +
                static_cast<int64_t>(work->token_response.expires_in_seconds) * 1000000LL;
            last_refresh_us = esp_timer_get_time();
            if (periodic_mutex && xSemaphoreTake(periodic_mutex, portMAX_DELAY) == pdTRUE) {
                PeriodicAccount *cached = nullptr;
                for (size_t i = 0; i < AI_USAGE_MAX_INSTANCES; ++i) {
                    auto &candidate = periodic_accounts[i];
                    if (candidate.used && candidate.in_flight && candidate.job_id == job.id &&
                        std::strcmp(candidate.instance_id, payload.instance_id) == 0) {
                        cached = &candidate;
                        candidate.revision = active_revision;
                        break;
                    }
                }
                if (cached) {
                    mbedtls_platform_zeroize(cached->access_token, sizeof(cached->access_token));
                    std::snprintf(cached->access_token, sizeof(cached->access_token), "%s", work->token_response.access_token);
                    cached->access_expires_us = access_expires_us;
                    cached->last_refresh_us = last_refresh_us;
                }
                xSemaphoreGive(periodic_mutex);
            }
            mbedtls_platform_zeroize(work->response, sizeof(work->response));
        }

        std::snprintf(work->authorization, sizeof(work->authorization), "Bearer %s", work->token_response.access_token);
        stage = "usage";
        result = claude ? exchange_claude_usage(*work, response_length, http_status, job.deadlineUs) :
            exchange_codex(false, *work, response_length, http_status, job.deadlineUs);
        last_http_status = http_status;
        if (result == ESP_OK && http_status == 401 && !need_refresh) {
            need_refresh = true;
            mbedtls_platform_zeroize(work->token_response.access_token, sizeof(work->token_response.access_token));
            continue;
        }
        if (result == ESP_OK && http_status != 200) {
            failure = http_status == 429 ? "rate-limited" :
                http_status == 401 || http_status == 403 ? "reauthorize" : "usage-http-error";
            result = ESP_FAIL;
        }
        if (result == ESP_OK && claude) {
            claude_usage_protocol::Preview parsed{};
            if (!claude_usage_protocol::usage(work->response, parsed, static_cast<int64_t>(std::time(nullptr)))) {
                result = ESP_ERR_INVALID_RESPONSE; failure = "usage-response-invalid";
            } else if (!parsed.usage.has_five_hour && !parsed.usage.has_seven_day) {
                result = ESP_ERR_NOT_FOUND; failure = "no-quota-windows";
            } else {
                preview = parsed.usage;
                five_reset_known = parsed.five_reset_known;
                seven_reset_known = parsed.seven_reset_known;
            }
        } else if (result == ESP_OK && !read_usage_preview(work->response, preview)) {
            result = ESP_ERR_INVALID_RESPONSE; failure = "usage-response-invalid";
        }
        break;
    }
    if (tls.held()) tls.release();

    if (result == ESP_OK) {
        const int64_t fetched = static_cast<int64_t>(std::time(nullptr));
        const AiUsageData data{fetched, five_reset_known ? fetched + preview.five_hour_reset_seconds : 0,
            seven_reset_known ? fetched + preview.seven_day_reset_seconds : 0, preview.five_hour_used, preview.seven_day_used,
            preview.has_five_hour, preview.has_seven_day};
        ai_usage_component_publish(payload.instance_id, active_revision, &data, nullptr);
    } else {
        const char *reason = result == ESP_ERR_NO_MEM ? "no-memory" : result == ESP_ERR_TIMEOUT ? "provider-timeout" : failure;
        char diagnostic[48]{};
        if (claude) std::snprintf(diagnostic, sizeof(diagnostic), "%s:%d:%s", stage, last_http_status,
            std::strcmp(reason, "provider-request-failed") == 0 ? esp_err_to_name(result) : reason);
        ai_usage_component_publish(payload.instance_id, active_revision, nullptr, claude ? diagnostic : reason);
    }
    mbedtls_platform_zeroize(work, sizeof(*work)); heap_caps_free(work);
    mbedtls_platform_zeroize(&preview, sizeof(preview));
    mbedtls_platform_zeroize(&payload, sizeof(payload));
    return result == ESP_OK ? network::JobResult{} : network::JobResult{failure, false};
}

void complete_periodic_usage(const network::Job &job, network::JobTerminal terminal,
                             const network::JobResult &result, void *) {
    if (job.payloadLength != sizeof(PeriodicJobPayload) || !periodic_mutex ||
        xSemaphoreTake(periodic_mutex, portMAX_DELAY) != pdTRUE) return;
    PeriodicJobPayload payload{};
    std::memcpy(&payload, job.payload, sizeof(payload));
    PeriodicAccount *slot = nullptr;
    for (size_t i = 0; i < AI_USAGE_MAX_INSTANCES; ++i) {
        auto &candidate = periodic_accounts[i];
        if (candidate.used && candidate.job_id == job.id &&
            std::strcmp(candidate.instance_id, payload.instance_id) == 0) { slot = &candidate; break; }
    }
    if (slot) {
        slot->in_flight = false;
        slot->job_id = 0;
        if (terminal == network::JobTerminal::Succeeded) slot->failures = 0;
        else if (slot->failures < 6) ++slot->failures;
        const uint32_t delay = terminal == network::JobTerminal::Succeeded ? AI_USAGE_REFRESH_INTERVAL_MS :
            std::min<uint32_t>(60U * 60U * 1000U, 60000U << std::min<unsigned>(slot->failures, 5));
        slot->next_due_us = esp_timer_get_time() + static_cast<int64_t>(delay) * 1000;
    }
    xSemaphoreGive(periodic_mutex);
    if (terminal == network::JobTerminal::Failed &&
        (!std::strcmp(result.error, "wifi-disconnected") || !std::strcmp(result.error, "time-not-synced") ||
         !std::strcmp(result.error, "job-deadline-exceeded") || !std::strcmp(result.error, "no-memory")))
        ai_usage_component_publish(payload.instance_id, payload.revision, nullptr, result.error);
    mbedtls_platform_zeroize(&payload, sizeof(payload));
    if (ai_usage_component_count() == 0) component_runtime_notify(COMPONENT_EVENT_CONFIG_CHANGED);
}

uint32_t ai_usage_runtime_job(void *, uint32_t) {
    char ids[AI_USAGE_MAX_INSTANCES][AI_USAGE_ID_MAX_BYTES + 1]{};
    uint32_t revisions[AI_USAGE_MAX_INSTANCES]{};
    size_t count = 0;
    const esp_err_t copy_result = ai_usage_component_copy_ids(ids, revisions, AI_USAGE_MAX_INSTANCES, count);
    if (copy_result != ESP_OK) {
        ESP_LOGW(TAG, "Codex poll schedule could not enumerate instances: %s", esp_err_to_name(copy_result));
        return 60000;
    }
    if (count == 0) {
        if (periodic_mutex && xSemaphoreTake(periodic_mutex, portMAX_DELAY) == pdTRUE) {
            bool running = false;
            if (periodic_accounts) for (size_t index = 0; index < AI_USAGE_MAX_INSTANCES; ++index)
                running = running || periodic_accounts[index].in_flight;
            if (!running && periodic_accounts) {
                mbedtls_platform_zeroize(periodic_accounts, sizeof(PeriodicAccount) * AI_USAGE_MAX_INSTANCES);
                heap_caps_free(periodic_accounts);
                periodic_accounts = nullptr;
            }
            xSemaphoreGive(periodic_mutex);
        }
        return 0;
    }
    if (!periodic_accounts) {
        auto *allocated = static_cast<PeriodicAccount *>(heap_caps_calloc(AI_USAGE_MAX_INSTANCES,
            sizeof(PeriodicAccount), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
        if (!allocated) {
            ESP_LOGW(TAG, "Codex poll state allocation failed: PSRAM bytes=%u",
                static_cast<unsigned>(sizeof(PeriodicAccount) * AI_USAGE_MAX_INSTANCES));
            return 60000;
        }
        if (periodic_mutex && xSemaphoreTake(periodic_mutex, portMAX_DELAY) == pdTRUE) {
            if (!periodic_accounts) periodic_accounts = allocated;
            else heap_caps_free(allocated);
            xSemaphoreGive(periodic_mutex);
        } else heap_caps_free(allocated);
    }
    if (!periodic_accounts || !periodic_mutex || xSemaphoreTake(periodic_mutex, portMAX_DELAY) != pdTRUE)
        return 60000;
    const int64_t now = esp_timer_get_time();
    for (size_t index = 0; index < AI_USAGE_MAX_INSTANCES; ++index) {
        auto &candidate = periodic_accounts[index];
        if (!candidate.used || candidate.in_flight) continue;
        bool still_configured = false;
        for (size_t configured = 0; configured < count; ++configured)
            still_configured = still_configured || (candidate.revision == revisions[configured] &&
                std::strcmp(candidate.instance_id, ids[configured]) == 0);
        if (!still_configured) mbedtls_platform_zeroize(&candidate, sizeof(candidate));
    }
    uint32_t earliest_ms = AI_USAGE_REFRESH_INTERVAL_MS;
    for (size_t index = 0; index < count; ++index) {
        PeriodicAccount *slot = find_periodic_locked(ids[index], revisions[index]);
        if (!slot) {
            const size_t candidate = ai_usage_poll_policy::first_free_slot(periodic_accounts, AI_USAGE_MAX_INSTANCES);
            if (candidate < AI_USAGE_MAX_INSTANCES) {
                slot = &periodic_accounts[candidate];
                mbedtls_platform_zeroize(slot, sizeof(*slot));
                slot->used = true;
                slot->revision = revisions[index];
                std::snprintf(slot->instance_id, sizeof(slot->instance_id), "%s", ids[index]);
                slot->next_due_us = now + 60000000LL + static_cast<int64_t>(index) * 5000000LL;
            }
        }
        if (!slot || slot->in_flight || slot->next_due_us > now) {
            if (slot && slot->next_due_us > now) {
                const uint64_t wait = static_cast<uint64_t>(slot->next_due_us - now);
                earliest_ms = std::min<uint32_t>(earliest_ms, static_cast<uint32_t>((wait + 999) / 1000));
            }
            continue;
        }
        PeriodicJobPayload payload{};
        std::snprintf(payload.instance_id, sizeof(payload.instance_id), "%s", slot->instance_id);
        payload.revision = slot->revision;
        uint32_t id = next_periodic_job_id++;
        if (!id) id = next_periodic_job_id++;
        slot->in_flight = true;
        slot->job_id = id;
        xSemaphoreGive(periodic_mutex);

        network::Job job{};
        job.id = id;
        job.kind = network::JobKind::CodexUsagePoll;
        job.priority = network::JobPriority::Normal;
        job.maxAttempts = 1;
        job.requiresTimeSync = true;
        job.deadlineUs = now + PREVIEW_DEADLINE_US;
        job.payloadLength = sizeof(payload);
        std::memcpy(job.payload, &payload, sizeof(payload));
        const esp_err_t submitted = network::submit(job);
        if (submitted != ESP_OK) {
            ESP_LOGW(TAG, "AI poll enqueue failed: instance=%s error=%s", ids[index], esp_err_to_name(submitted));
            ai_usage_component_publish(ids[index], revisions[index], nullptr, "scheduler-enqueue-failed");
        } else {
            ESP_LOGI(TAG, "AI poll queued: instance=%s job=%lu", ids[index], static_cast<unsigned long>(id));
        }
        mbedtls_platform_zeroize(&payload, sizeof(payload));
        if (xSemaphoreTake(periodic_mutex, portMAX_DELAY) == pdTRUE) {
            PeriodicAccount *current = find_periodic_locked(ids[index], revisions[index]);
            if (current && current->job_id == id && submitted != ESP_OK) {
                current->in_flight = false;
                current->job_id = 0;
                current->next_due_us = esp_timer_get_time() + 5000000LL;
                earliest_ms = std::min<uint32_t>(earliest_ms, 5000);
            }
            xSemaphoreGive(periodic_mutex);
        }
        if (!periodic_mutex || xSemaphoreTake(periodic_mutex, portMAX_DELAY) != pdTRUE) return 60000;
    }
    xSemaphoreGive(periodic_mutex);
    mbedtls_platform_zeroize(ids, sizeof(ids));
    mbedtls_platform_zeroize(revisions, sizeof(revisions));
    return std::max<uint32_t>(1000, earliest_ms);
}

void complete_codex_preview(const network::Job &job, network::JobTerminal terminal,
                            const network::JobResult &result, void *) {
    if (job.payloadLength != 33) return;
    char pending_id[33]{};
    std::memcpy(pending_id, job.payload, 33);
    PendingLock lock(portMAX_DELAY);
    if (pending && std::strcmp(pending->pending_id, pending_id) == 0) {
        if (pending->claude && pending->oauth) {
            mbedtls_platform_zeroize(pending->oauth, sizeof(*pending->oauth));
            heap_caps_free(pending->oauth); pending->oauth = nullptr;
        }
        if (pending->expired_while_running || esp_timer_get_time() >= pending->expires_at_us ||
            terminal == network::JobTerminal::Cancelled) clear_pending_locked();
        else if (pending->status == PendingStatus::Queued || pending->status == PendingStatus::Running) {
            if (terminal == network::JobTerminal::Succeeded && !pending->error[0]) pending->status = PendingStatus::Ready;
            else {
                pending->status = PendingStatus::Failed;
                if (!pending->error[0]) std::snprintf(pending->error, sizeof(pending->error), "%s", result.error[0] ? result.error : "provider-request-failed");
                if (pending->saved_instance) ai_usage_component_publish(pending->instance_id, pending->revision, nullptr, pending->error);
            }
        }
    }
    mbedtls_platform_zeroize(pending_id, sizeof(pending_id));
}

void response_json(httpd_req_t *request, const char *json) {
    httpd_resp_set_type(request, "application/json; charset=utf-8");
    const esp_err_t result = httpd_resp_send(request, json, HTTPD_RESP_USE_STRLEN);
    if (result != ESP_OK) ESP_LOGW(TAG, "AI local response send failed: %s", esp_err_to_name(result));
}

esp_err_t options_handler(httpd_req_t *request) {
    qweather_service_add_cors_headers(request, true);
    return httpd_resp_send(request, nullptr, 0);
}

bool authorized(httpd_req_t *request) {
    qweather_service_add_cors_headers(request, true);
    return qweather_service_validate_http_ticket(request);
}

bool get_header(httpd_req_t *request, const char *name, char *out, size_t capacity) {
    return capacity > 1 && httpd_req_get_hdr_value_str(request, name, out, capacity) == ESP_OK && out[0] != '\0';
}

bool read_language_header(httpd_req_t *request, AiUsageLanguage &language) {
    char value[16]{};
    if (!get_header(request, "X-MSP-AI-Language", value, sizeof(value))) {
        language = AiUsageLanguage::Default;
        return true;
    }
    if (std::strcmp(value, "default") == 0) language = AiUsageLanguage::Default;
    else if (std::strcmp(value, "zh") == 0) language = AiUsageLanguage::Chinese;
    else if (std::strcmp(value, "en") == 0) language = AiUsageLanguage::English;
    else { mbedtls_platform_zeroize(value, sizeof(value)); return false; }
    mbedtls_platform_zeroize(value, sizeof(value));
    return true;
}

bool same_ticket(const char *left, const char *right) {
    if (!left || !right || std::strlen(left) != 32 || std::strlen(right) != 32) return false;
    unsigned difference = 0;
    for (size_t index = 0; index < 32; ++index)
        difference |= static_cast<unsigned char>(left[index]) ^ static_cast<unsigned char>(right[index]);
    return difference == 0;
}

esp_err_t http_error(httpd_req_t *request, const char *status, const char *message) {
    httpd_resp_set_status(request, status);
    httpd_resp_set_type(request, "text/plain; charset=utf-8");
    return httpd_resp_send(request, message, HTTPD_RESP_USE_STRLEN);
}

struct LocalSecret {
    char *data; size_t capacity;
    explicit LocalSecret(size_t bytes) : data(static_cast<char *>(heap_caps_calloc(1, bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT))), capacity(bytes) {}
    ~LocalSecret() { if (data) { mbedtls_platform_zeroize(data, capacity); heap_caps_free(data); } }
    LocalSecret(const LocalSecret &) = delete;
    LocalSecret &operator=(const LocalSecret &) = delete;
};
bool base64url32(const uint8_t *bytes, char *out) {
    size_t length = 0;
    unsigned char encoded[45]{};
    const int result = mbedtls_base64_encode(encoded, sizeof(encoded), &length, bytes, 32);
    if (result != 0 || length != 44) return false;
    for (size_t i = 0; i < 43; ++i) out[i] = encoded[i] == '+' ? '-' : encoded[i] == '/' ? '_' : encoded[i];
    out[43] = 0;
    mbedtls_platform_zeroize(encoded, sizeof(encoded));
    return true;
}
bool random_url43(char *out) {
    uint8_t bytes[32]{}; esp_fill_random(bytes, sizeof(bytes));
    const bool result = base64url32(bytes, out);
    mbedtls_platform_zeroize(bytes, sizeof(bytes)); return result;
}
esp_err_t oauth_handler(httpd_req_t *request) {
    if (!authorized(request)) return httpd_resp_send_err(request, HTTPD_403_FORBIDDEN, "Device ticket required");
    char owner[40]{}, instance[65]{}, step[16]{}, id[40]{};
    AiUsageLanguage language{};
    if (!get_header(request, "X-MSP-Weather-Token", owner, sizeof(owner)) || std::strlen(owner) != 32 ||
        !get_header(request, "X-MSP-AI-Instance-ID", instance, sizeof(instance)) || !valid_instance_id(instance) ||
        !get_header(request, "X-MSP-AI-OAuth-Step", step, sizeof(step)) || !read_language_header(request, language))
        return http_error(request, "400 Bad Request", "OAUTH_BAD_CALLBACK");
    if (!std::strcmp(step, "start")) {
        if (request->content_len != 0) return http_error(request, "400 Bad Request", "OAuth start accepts no body");
        LocalSecret scratch(1536);
        if (!scratch.data) return http_error(request, "503 Service Unavailable", "No PSRAM for OAuth");
        PendingLock lock;
        if (!lock.held()) return http_error(request, "503 Service Unavailable", "AI usage staging busy");
        expire_pending_locked(esp_timer_get_time());
        if (pending && pending->status == PendingStatus::AwaitingCallback && pending->claude && same_ticket(pending->owner_ticket, owner)) clear_pending_locked();
        if (pending) return http_error(request, "409 Conflict", "Another AI preview is pending");
        pending = static_cast<PendingTransaction *>(heap_caps_calloc(1, sizeof(PendingTransaction), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
        if (!pending) return http_error(request, "503 Service Unavailable", "No PSRAM for OAuth");
        pending->oauth = static_cast<OAuthMaterial *>(heap_caps_calloc(1, sizeof(OAuthMaterial), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
        uint8_t digest[32]{}; char challenge[44]{};
        if (!pending->oauth || !random_url43(pending->oauth->verifier) || !random_url43(pending->oauth->state) ||
            mbedtls_sha256(reinterpret_cast<const uint8_t *>(pending->oauth->verifier), 43, digest, 0) != 0 || !base64url32(digest, challenge)) {
            mbedtls_platform_zeroize(digest, sizeof(digest)); clear_pending_locked();
            return http_error(request, "503 Service Unavailable", "OAuth preparation failed");
        }
        mbedtls_platform_zeroize(digest, sizeof(digest));
        uint8_t random[16]{}; esp_fill_random(random, sizeof(random));
        constexpr char HEX[] = "0123456789abcdef";
        for (size_t i = 0; i < 16; ++i) { pending->pending_id[i * 2] = HEX[random[i] >> 4]; pending->pending_id[i * 2 + 1] = HEX[random[i] & 15]; }
        mbedtls_platform_zeroize(random, sizeof(random));
        pending->claude = true; pending->status = PendingStatus::AwaitingCallback;
        pending->expires_at_us = esp_timer_get_time() + 600000000LL;
        pending->language = language;
        std::strcpy(pending->owner_ticket, owner); std::strcpy(pending->instance_id, instance);
        const int n = std::snprintf(scratch.data, 1536,
            "{\"ok\":true,\"pending_id\":\"%s\",\"authorization_url\":\"https://claude.ai/oauth/authorize?response_type=code&client_id=%s&redirect_uri=http%%3A%%2F%%2Flocalhost%%3A18924%%2Fcallback&scope=user%%3Ainference%%20user%%3Aprofile&state=%s&code_challenge=%s&code_challenge_method=S256\",\"expires_in\":600}",
            pending->pending_id, CLAUDE_CLIENT_ID, pending->oauth->state, challenge);
        if (n <= 0 || n >= 1536 || component_runtime_register(pending_expiration_job, nullptr, 300000, 0) != ESP_OK) {
            clear_pending_locked(); return http_error(request, "503 Service Unavailable", "OAuth scheduler unavailable");
        }
        lock.release(); response_json(request, scratch.data); return ESP_OK;
    }
    if (std::strcmp(step, "finish") || request->content_len <= 0 || request->content_len > 2048 ||
        !get_header(request, "X-MSP-AI-Pending-ID", id, sizeof(id)) || std::strlen(id) != 32)
        return http_error(request, "400 Bad Request", "OAUTH_BAD_CALLBACK");
    LocalSecret callback(2049);
    if (!callback.data) return http_error(request, "503 Service Unavailable", "No PSRAM for callback");
    size_t received = 0;
    const int64_t deadline = esp_timer_get_time() + 15000000LL;
    while (received < static_cast<size_t>(request->content_len)) {
        if (esp_timer_get_time() >= deadline) return http_error(request, "408 Request Timeout", "OAUTH_BAD_CALLBACK");
        const int n = httpd_req_recv(request, callback.data + received, request->content_len - received);
        if (n <= 0) return http_error(request, "400 Bad Request", "OAUTH_BAD_CALLBACK");
        received += n;
    }
    PendingLock lock;
    if (!lock.held()) return http_error(request, "503 Service Unavailable", "AI usage staging busy");
    expire_pending_locked(esp_timer_get_time());
    if (!pending || !pending->claude || pending->status != PendingStatus::AwaitingCallback || !pending->oauth ||
        std::strcmp(pending->pending_id, id) || std::strcmp(pending->instance_id, instance))
        return http_error(request, "409 Conflict", "OAUTH_NOT_STARTED");
    if (!same_ticket(pending->owner_ticket, owner)) return http_error(request, "403 Forbidden", "OAuth owner changed");
    if (!claude_usage_protocol::callback_code(callback.data, pending->oauth->state, pending->oauth->code, sizeof(pending->oauth->code))) {
        mbedtls_platform_zeroize(pending->oauth->code, sizeof(pending->oauth->code));
        return http_error(request, "400 Bad Request", "OAUTH_BAD_CALLBACK");
    }
    pending->status = PendingStatus::Queued;
    pending->expires_at_us = esp_timer_get_time() + 300000000LL;
    pending->job_id = esp_random(); if (!pending->job_id) pending->job_id = 1;
    network::Job job{}; job.id = pending->job_id; job.kind = network::JobKind::CodexUsagePreview;
    job.priority = network::JobPriority::Interactive; job.maxAttempts = 1; job.requiresTimeSync = true;
    job.deadlineUs = esp_timer_get_time() + PREVIEW_DEADLINE_US;
    job.payloadLength = 33; std::memcpy(job.payload, pending->pending_id, 33);
    // Submission does not invoke callbacks inline. Keep the transaction locked
    // until accepted so cancellation cannot free the newly queued identity.
    const esp_err_t submitted = network::submit(job);
    if (submitted != ESP_OK) { clear_pending_locked(); return http_error(request, "503 Service Unavailable", "Network scheduler busy"); }
    char response[128]{};
    std::snprintf(response, sizeof(response), "{\"ok\":true,\"pending_id\":\"%s\",\"status\":\"queued\"}", pending->pending_id);
    lock.release(); response_json(request, response); return ESP_OK;
}

esp_err_t auth_upload_handler(httpd_req_t *request) {
    if (!authorized(request)) return httpd_resp_send_err(request, HTTPD_403_FORBIDDEN, "Device ticket required");
    char owner_ticket[40]{};
    if (!get_header(request, "X-MSP-Weather-Token", owner_ticket, sizeof(owner_ticket)) || std::strlen(owner_ticket) != 32)
        return httpd_resp_send_err(request, HTTPD_403_FORBIDDEN, "Device ticket required");
    char instance_id[AI_USAGE_ID_MAX_BYTES + 1]{};
    if (!get_header(request, "X-MSP-AI-Instance-ID", instance_id, sizeof(instance_id)) || !valid_instance_id(instance_id))
        return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST, "Invalid instance id");
    AiUsageLanguage language{};
    if (!read_language_header(request, language))
        return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST, "Invalid display language");
    const bool saved_refresh = std::strcmp(request->uri, "/ai-usage/refresh") == 0;
    char token_test_header[8]{};
    const bool token_refresh_test = get_header(request, "X-MSP-AI-Token-Test", token_test_header, sizeof(token_test_header));
    if (token_refresh_test && (std::strcmp(token_test_header, "1") != 0 || !saved_refresh))
        return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST, "Token refresh test requires a saved Codex account");
    if ((!saved_refresh && request->content_len <= 0) || (saved_refresh && request->content_len != 0) || static_cast<size_t>(request->content_len) > AUTH_JSON_MAX_BYTES)
        return httpd_resp_send_err(request, HTTPD_413_CONTENT_TOO_LARGE, "auth.json exceeds 8 KiB");

    char *json = static_cast<char *>(heap_caps_malloc(AUTH_JSON_MAX_BYTES + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    auto *auth = static_cast<ParsedAuth *>(heap_caps_calloc(1, sizeof(ParsedAuth), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (!json || !auth) {
        if (json) heap_caps_free(json);
        if (auth) heap_caps_free(auth);
        return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR, "No PSRAM for bounded auth staging");
    }
    size_t received = 0;
    bool complete = true;
    const int64_t receive_deadline = esp_timer_get_time() + 15000000LL;
    while (received < static_cast<size_t>(request->content_len)) {
        if (esp_timer_get_time() >= receive_deadline) { complete = false; break; }
        const int count = httpd_req_recv(request, json + received,
            static_cast<size_t>(request->content_len) - received);
        if (count <= 0) { complete = false; break; }
        received += static_cast<size_t>(count);
    }
    json[received] = '\0';
    uint32_t revision = 0;
    int64_t refresh_issued_at_utc = 0;
    bool parsed = saved_refresh ? ai_usage_component_copy_codex(instance_id, auth->refresh_token,
        sizeof(auth->refresh_token), auth->account_id, sizeof(auth->account_id), &revision, &language,
        &refresh_issued_at_utc)
        : complete && parse_auth_json(json, received, *auth);
    mbedtls_platform_zeroize(json, AUTH_JSON_MAX_BYTES + 1);
    heap_caps_free(json);
    if (parsed && !auth->account_id[0] && auth->id_token_seen)
        (void)jwt_account_id(auth->id_token, auth->account_id, sizeof(auth->account_id));
    mbedtls_platform_zeroize(auth->id_token, sizeof(auth->id_token));
    if (!parsed || !auth->refresh_token[0]) {
        mbedtls_platform_zeroize(auth, sizeof(*auth));
        heap_caps_free(auth);
        return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST, "Unsupported Codex auth.json");
    }

    char pending_id[33]{};
    static constexpr char HEX[] = "0123456789abcdef";
    uint8_t random[16]{};
    esp_fill_random(random, sizeof(random));
    for (size_t index = 0; index < sizeof(random); ++index) {
        pending_id[index * 2] = HEX[random[index] >> 4];
        pending_id[index * 2 + 1] = HEX[random[index] & 0x0f];
    }
    mbedtls_platform_zeroize(random, sizeof(random));
    uint32_t job_id = esp_random();
    if (!job_id) job_id = 1;
    PendingLock lock;
    if (!lock.held()) {
        mbedtls_platform_zeroize(auth, sizeof(*auth)); heap_caps_free(auth);
        return http_error(request, "503 Service Unavailable", "AI usage staging busy");
    }
    expire_pending_locked(esp_timer_get_time());
    if (pending && pending->status != PendingStatus::Empty) {
        mbedtls_platform_zeroize(auth, sizeof(*auth)); heap_caps_free(auth);
        return http_error(request, "409 Conflict", "Another AI credential preview is pending");
    }
    pending = static_cast<PendingTransaction *>(heap_caps_calloc(
        1, sizeof(PendingTransaction), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (!pending) {
        mbedtls_platform_zeroize(auth, sizeof(*auth)); heap_caps_free(auth);
        return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR, "No PSRAM for pending transaction");
    }
    pending->saved_instance = saved_refresh;
    pending->token_refresh_test = token_refresh_test;
    pending->revision = revision;
    pending->refresh_issued_at_utc = refresh_issued_at_utc;
    if (auth->access_token[0]) {
        pending->initial_access = static_cast<char *>(heap_caps_calloc(1, 4097, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
        if (!pending->initial_access) {
            clear_pending_locked(); mbedtls_platform_zeroize(auth, sizeof(*auth)); heap_caps_free(auth);
            return http_error(request, "503 Service Unavailable", "No PSRAM for temporary access token");
        }
        std::strcpy(pending->initial_access, auth->access_token);
    }
    pending->status = PendingStatus::Queued;
    pending->expires_at_us = esp_timer_get_time() + static_cast<int64_t>(PENDING_TTL_SECONDS) * 1000000LL;
    pending->job_id = job_id;
    std::strcpy(pending->pending_id, pending_id);
    std::memcpy(pending->owner_ticket, owner_ticket, 33);
    std::strcpy(pending->instance_id, instance_id);
    pending->language = language;
    std::strcpy(pending->refresh_token, auth->refresh_token);
    std::strcpy(pending->account_id, auth->account_id);
    mbedtls_platform_zeroize(auth, sizeof(*auth));
    heap_caps_free(auth);
    mbedtls_platform_zeroize(owner_ticket, sizeof(owner_ticket));
    const esp_err_t expiry_registered = component_runtime_register(
        pending_expiration_job, nullptr, PENDING_TTL_MS, 0);
    if (expiry_registered != ESP_OK) {
        clear_pending_locked();
        lock.release();
        mbedtls_platform_zeroize(pending_id, sizeof(pending_id));
        return http_error(request, "503 Service Unavailable", "Pending transaction scheduler busy");
    }
    lock.release();

    network::Job job{};
    job.id = job_id;
    job.kind = network::JobKind::CodexUsagePreview;
    job.priority = network::JobPriority::Interactive;
    job.maxAttempts = 1;
    job.requiresTimeSync = true;
    job.deadlineUs = esp_timer_get_time() + PREVIEW_DEADLINE_US;
    job.payloadLength = sizeof(pending_id);
    std::memcpy(job.payload, pending_id, sizeof(pending_id));
    const esp_err_t submitted = network::submit(job);
    if (submitted != ESP_OK) {
        PendingLock clear_lock;
        if (clear_lock.held() && pending && std::strcmp(pending->pending_id, pending_id) == 0) clear_pending_locked();
        mbedtls_platform_zeroize(pending_id, sizeof(pending_id));
        return http_error(request, "503 Service Unavailable", "Network scheduler busy");
    }
    char response[128]{};
    std::snprintf(response, sizeof(response), "{\"ok\":true,\"pending_id\":\"%s\",\"status\":\"queued\"}", pending_id);
    mbedtls_platform_zeroize(pending_id, sizeof(pending_id));
    response_json(request, response);
    mbedtls_platform_zeroize(response, sizeof(response));
    return ESP_OK;
}

esp_err_t pending_status_handler(httpd_req_t *request) {
    if (!authorized(request)) return httpd_resp_send_err(request, HTTPD_403_FORBIDDEN, "Device ticket required");
    char requested[40]{};
    char owner_ticket[40]{};
    if (!get_header(request, "X-MSP-AI-Pending-ID", requested, sizeof(requested)) || std::strlen(requested) != 32)
        return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST, "Invalid pending id");
    if (!get_header(request, "X-MSP-Weather-Token", owner_ticket, sizeof(owner_ticket)) || std::strlen(owner_ticket) != 32)
        return httpd_resp_send_err(request, HTTPD_403_FORBIDDEN, "Device ticket required");
    char response[512]{};
    PendingLock lock;
    if (!lock.held()) return http_error(request, "503 Service Unavailable", "AI usage staging busy");
    expire_pending_locked(esp_timer_get_time());
    if (!pending || pending->status == PendingStatus::Empty || std::strcmp(pending->pending_id, requested) != 0)
        return httpd_resp_send_err(request, HTTPD_404_NOT_FOUND, "Pending preview expired or missing");
    if (!same_ticket(pending->owner_ticket, owner_ticket))
        return httpd_resp_send_err(request, HTTPD_403_FORBIDDEN, "Pending preview belongs to another owner session");
    if (pending->status == PendingStatus::Ready) {
        if (pending->token_refresh_test && pending->token_refresh_succeeded) {
            std::snprintf(response, sizeof(response),
                "{\"ok\":true,\"pending_id\":\"%s\",\"status\":\"ready\",\"token_refresh\":true}", pending->pending_id);
            lock.release();
            response_json(request, response);
            mbedtls_platform_zeroize(requested, sizeof(requested));
            mbedtls_platform_zeroize(owner_ticket, sizeof(owner_ticket));
            mbedtls_platform_zeroize(response, sizeof(response));
            return ESP_OK;
        }
        char five[128]{}, seven[128]{};
        auto window = [&](char *out, size_t size, bool valid, float percent, uint32_t seconds, bool known) {
            if (!valid) std::snprintf(out, size, "null");
            else if (pending->claude && !known) std::snprintf(out, size, "{\"used_percent\":%.1f,\"reset_at\":null}", percent);
            else std::snprintf(out, size, "{\"used_percent\":%.1f,\"reset_at\":%lld}",
                percent, static_cast<long long>(pending->fetched_at_utc + seconds));
        };
        window(five, sizeof(five), pending->has_five_hour, pending->five_hour_used, pending->five_hour_reset_seconds, pending->five_reset_known);
        window(seven, sizeof(seven), pending->has_seven_day, pending->seven_day_used, pending->seven_day_reset_seconds, pending->seven_reset_known);
        std::snprintf(response, sizeof(response),
            "{\"ok\":true,\"pending_id\":\"%s\",\"status\":\"ready\",\"oauth_succeeded\":%s,\"usage_http_status\":%d,\"plan\":null,\"preview\":{\"fetchedAtUtc\":%lld,\"five_hour\":%s,\"seven_day\":%s}}",
            pending->pending_id, pending->oauth_succeeded ? "true" : "false", pending->usage_http_status,
            static_cast<long long>(pending->fetched_at_utc), five, seven);
    } else if (pending->status == PendingStatus::Failed) {
        std::snprintf(response, sizeof(response), "{\"ok\":false,\"pending_id\":\"%s\",\"status\":\"failed\",\"oauth_succeeded\":%s,\"usage_http_status\":%d,\"token_http_status\":%d,\"plan\":null,\"error\":\"%s\"}",
            pending->pending_id, pending->oauth_succeeded ? "true" : "false", pending->usage_http_status, pending->token_http_status, pending->error[0] ? pending->error : "preview-failed");
    } else {
        std::snprintf(response, sizeof(response), "{\"ok\":true,\"pending_id\":\"%s\",\"status\":\"%s\"}",
            pending->pending_id, pending_status_text(pending->status));
    }
    lock.release();
    response_json(request, response);
    mbedtls_platform_zeroize(requested, sizeof(requested));
    mbedtls_platform_zeroize(owner_ticket, sizeof(owner_ticket));
    mbedtls_platform_zeroize(response, sizeof(response));
    return ESP_OK;
}

esp_err_t commit_handler(httpd_req_t *request) {
    if (!authorized(request)) return httpd_resp_send_err(request, HTTPD_403_FORBIDDEN, "Device ticket required");
    return http_error(request, "410 Gone", "Use the canonical component-config transaction to save AI credentials");
}

esp_err_t remove_handler(httpd_req_t *request) {
    if (!authorized(request)) return httpd_resp_send_err(request, HTTPD_403_FORBIDDEN, "Device ticket required");
    return http_error(request, "410 Gone", "Use the canonical component-config transaction to remove AI credentials");
}

esp_err_t cancel_handler(httpd_req_t *request) {
    if (!authorized(request)) return httpd_resp_send_err(request, HTTPD_403_FORBIDDEN, "Device ticket required");
    if (request->content_len != 0)
        return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST, "Cancel accepts only the pending id header");
    char requested[40]{};
    char owner_ticket[40]{};
    if (!get_header(request, "X-MSP-AI-Pending-ID", requested, sizeof(requested)) || std::strlen(requested) != 32 ||
        !get_header(request, "X-MSP-Weather-Token", owner_ticket, sizeof(owner_ticket)) || std::strlen(owner_ticket) != 32)
        return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST, "Invalid cancel request");
    uint32_t job_id = 0;
    bool clear_without_job = false;
    PendingLock lock;
    if (!lock.held()) return http_error(request, "503 Service Unavailable", "AI usage staging busy");
    expire_pending_locked(esp_timer_get_time());
    if (!pending || pending->status == PendingStatus::Empty || std::strcmp(pending->pending_id, requested) != 0)
        return httpd_resp_send_err(request, HTTPD_404_NOT_FOUND, "Pending preview expired or missing");
    if (!same_ticket(pending->owner_ticket, owner_ticket))
        return httpd_resp_send_err(request, HTTPD_403_FORBIDDEN, "Pending preview belongs to another owner session");
    if (pending->status == PendingStatus::Committing)
        return http_error(request, "409 Conflict", "Credential save is already in progress");
    if (pending->status == PendingStatus::Cancelling) {
        job_id = pending->job_id;
    } else if (pending->status == PendingStatus::Queued || pending->status == PendingStatus::Running) {
        pending->status = PendingStatus::Cancelling;
        pending->expired_while_running = true;
        job_id = pending->job_id;
    } else {
        clear_pending_locked();
        clear_without_job = true;
    }
    lock.release();
    if (!clear_without_job && job_id) (void)network::cancel(network::JobKind::CodexUsagePreview, job_id);
    response_json(request, clear_without_job ? "{\"ok\":true,\"status\":\"cancelled\"}" :
        "{\"ok\":true,\"status\":\"cancelling\"}");
    mbedtls_platform_zeroize(requested, sizeof(requested));
    mbedtls_platform_zeroize(owner_ticket, sizeof(owner_ticket));
    return ESP_OK;
}

esp_err_t settings_handler(httpd_req_t *request) {
    if (!authorized(request)) return httpd_resp_send_err(request, HTTPD_403_FORBIDDEN, "Device ticket required");
    return http_error(request, "410 Gone", "Use the canonical component-config transaction to save AI settings");
}

esp_err_t register_route(httpd_handle_t server, const char *path, httpd_method_t method,
                         esp_err_t (*handler)(httpd_req_t *)) {
    httpd_uri_t uri{};
    uri.uri = path;
    uri.method = method;
    uri.handler = handler;
    return httpd_register_uri_handler(server, &uri);
}

esp_err_t ai_usage_http_dispatch(httpd_req_t *request) {
    if (!request) return ESP_ERR_INVALID_ARG;
    if (request->method == HTTP_OPTIONS) return options_handler(request);
    if (std::strcmp(request->uri, "/ai-usage/oauth") == 0 && request->method == HTTP_POST) return oauth_handler(request);
    if ((std::strcmp(request->uri, "/ai-usage/codex-auth") == 0 || std::strcmp(request->uri, "/ai-usage/refresh") == 0) && request->method == HTTP_POST)
        return auth_upload_handler(request);
    if (std::strcmp(request->uri, "/ai-usage/pending") == 0 && request->method == HTTP_GET)
        return pending_status_handler(request);
    if (std::strcmp(request->uri, "/ai-usage/commit") == 0 && request->method == HTTP_POST)
        return commit_handler(request);
    if (std::strcmp(request->uri, "/ai-usage/remove") == 0 && request->method == HTTP_POST)
        return remove_handler(request);
    if (std::strcmp(request->uri, "/ai-usage/cancel") == 0 && request->method == HTTP_POST)
        return cancel_handler(request);
    if (std::strcmp(request->uri, "/ai-usage/settings") == 0 && request->method == HTTP_POST) return settings_handler(request);
    return httpd_resp_send_err(request, HTTPD_405_METHOD_NOT_ALLOWED, "Unsupported AI usage method");
}
} // namespace

namespace ai_usage_service {

esp_err_t claim_pending(const char *pending_id, const char *owner_ticket,
                        PendingCredentialCommit &out) {
    mbedtls_platform_zeroize(&out, sizeof(out));
    if (!pending_id || std::strlen(pending_id) != 32 || !owner_ticket ||
        std::strlen(owner_ticket) != 32) return ESP_ERR_INVALID_ARG;
    if (!initialized || !pending_mutex) return ESP_ERR_INVALID_STATE;

    PendingLock lock(portMAX_DELAY);
    if (!lock.held()) return ESP_ERR_TIMEOUT;
    expire_pending_locked(esp_timer_get_time());
    if (!pending || pending->status != PendingStatus::Ready ||
        std::strcmp(pending->pending_id, pending_id) != 0 || pending->saved_instance ||
        (!pending->has_five_hour && !pending->has_seven_day))
        return ESP_ERR_INVALID_STATE;
    if (!same_ticket(pending->owner_ticket, owner_ticket)) return ESP_ERR_INVALID_STATE;
    if (!valid_instance_id(pending->instance_id) || !pending->refresh_token[0] ||
        (!pending->claude && !pending->account_id[0])) return ESP_ERR_INVALID_STATE;

    std::memcpy(out.pending_id, pending->pending_id, sizeof(out.pending_id));
    std::strncpy(out.instance_id, pending->instance_id, sizeof(out.instance_id) - 1);
    std::strncpy(out.refresh_token, pending->refresh_token, sizeof(out.refresh_token) - 1);
    std::strncpy(out.account_id, pending->account_id, sizeof(out.account_id) - 1);
    out.language = pending->language;
    out.claude = pending->claude;
    out.refresh_issued_at_utc = pending->refresh_issued_at_utc;
    out.data = {pending->fetched_at_utc,
        !pending->claude || pending->five_reset_known ? pending->fetched_at_utc + pending->five_hour_reset_seconds : 0,
        !pending->claude || pending->seven_reset_known ? pending->fetched_at_utc + pending->seven_day_reset_seconds : 0,
        pending->five_hour_used, pending->seven_day_used,
        pending->has_five_hour, pending->has_seven_day};
    pending->status = PendingStatus::Committing;
    return ESP_OK;
}

esp_err_t finish_pending(PendingCredentialCommit &commit, bool committed,
                         uint32_t config_revision) {
    if (!commit.pending_id[0] || std::strlen(commit.pending_id) != 32)
        return ESP_ERR_INVALID_ARG;
    if (committed && (!config_revision || !commit.instance_id[0])) return ESP_ERR_INVALID_ARG;
    if (!initialized || !pending_mutex) return ESP_ERR_INVALID_STATE;

    PendingLock lock(portMAX_DELAY);
    if (!lock.held()) return ESP_ERR_TIMEOUT;
    if (!pending || pending->status != PendingStatus::Committing ||
        std::strcmp(pending->pending_id, commit.pending_id) != 0) return ESP_ERR_INVALID_STATE;

    const bool expired = pending->expired_while_running ||
        esp_timer_get_time() >= pending->expires_at_us;
    if (committed || expired) clear_pending_locked();
    else pending->status = PendingStatus::Ready;
    lock.release();

    if (committed)
        ai_usage_component_publish(commit.instance_id, config_revision, &commit.data, nullptr);
    return ESP_OK;
}

} // namespace ai_usage_service

esp_err_t ai_usage_service_init() {
    if (initialized) return ESP_OK;
    pending_mutex = xSemaphoreCreateMutexStatic(&pending_mutex_storage);
    if (!pending_mutex) return ESP_ERR_NO_MEM;
    periodic_mutex = xSemaphoreCreateMutexStatic(&periodic_mutex_storage);
    if (!periodic_mutex) return ESP_ERR_NO_MEM;
    esp_err_t result = network::register_handler(network::JobKind::CodexUsagePreview,
        run_codex_preview, complete_codex_preview, nullptr);
    if (result != ESP_OK) return result;
    result = network::register_handler(network::JobKind::CodexUsagePoll,
        run_periodic_usage, complete_periodic_usage, nullptr);
    if (result != ESP_OK) return result;
    result = component_runtime_register(ai_usage_runtime_job, nullptr, 10000,
        COMPONENT_EVENT_CONFIG_CHANGED | COMPONENT_EVENT_NETWORK_READY | COMPONENT_EVENT_TIME_SYNCED);
    if (result != ESP_OK) return result;
    initialized = true;
    ESP_LOGI(TAG, "Codex usage ready: auth_json_max=%u poll_interval_s=%u proactive_token_refresh_days=6 worker=shared-network-scheduler",
        static_cast<unsigned>(AUTH_JSON_MAX_BYTES), static_cast<unsigned>(AI_USAGE_REFRESH_INTERVAL_MS / 1000U));
    return ESP_OK;
}

esp_err_t register_ai_usage_http_handlers(httpd_handle_t server) {
    if (!initialized || !server) return ESP_ERR_INVALID_STATE;
    struct Route { const char *path; };
    constexpr Route routes[] = {
        {"/ai-usage/codex-auth"},
        {"/ai-usage/pending"},
        {"/ai-usage/commit"},
        {"/ai-usage/remove"},
        {"/ai-usage/cancel"},
        {"/ai-usage/refresh"},
        {"/ai-usage/settings"},
        {"/ai-usage/oauth"},
    };
    static_assert(sizeof(routes) / sizeof(routes[0]) == AI_USAGE_HTTP_URI_HANDLER_COUNT);
    size_t registered = 0;
    for (const auto &route : routes) {
        constexpr auto any_method = static_cast<httpd_method_t>(HTTP_ANY);
        const esp_err_t result = register_route(server, route.path, any_method, ai_usage_http_dispatch);
        if (result != ESP_OK) {
            while (registered) {
                --registered;
                (void)httpd_unregister_uri_handler(server, routes[registered].path, any_method);
            }
            return result;
        }
        ++registered;
    }
    return ESP_OK;
}
