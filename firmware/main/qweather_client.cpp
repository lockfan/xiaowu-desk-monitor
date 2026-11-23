#include "qweather_client.hpp"

#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <memory>
#include <new>
#include <strings.h>

#include "cJSON.h"
#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "http_response_decoder.hpp"
#include "network_buffer.hpp"
#include "network_scheduler.hpp"
#include "network_scheduler_policy.hpp"

#include "provider_origin.hpp"
namespace qweather {
namespace {
constexpr char TAG[] = "qweather-client";
constexpr size_t MAX_QUERY_BYTES = 240;
constexpr size_t RESPONSE_BYTES = 8192;
constexpr size_t WIRE_BYTES = 8192;
constexpr uint32_t TLS_LEASE_TIMEOUT_MS = 10000;
constexpr uint32_t HTTP_IO_TIMEOUT_MS = 8000;

struct ResponseHeaders {
    char encoding[32]{};
};

esp_err_t capture_response_header(esp_http_client_event_t *event) {
    if (event->event_id == HTTP_EVENT_ON_HEADER && event->user_data &&
        event->header_key && event->header_value && strcasecmp(event->header_key, "Content-Encoding") == 0) {
        auto *headers = static_cast<ResponseHeaders *>(event->user_data);
        std::snprintf(headers->encoding, sizeof(headers->encoding), "%s", event->header_value);
    }
    return ESP_OK;
}

esp_err_t arm_http_timeout(esp_http_client_handle_t client, int64_t deadline_us) {
    const uint32_t timeout_ms = network::policy::remaining_timeout_ms(
        deadline_us, esp_timer_get_time(), HTTP_IO_TIMEOUT_MS);
    if (!timeout_ms) return ESP_ERR_TIMEOUT;
    return esp_http_client_set_timeout_ms(client, static_cast<int>(timeout_ms));
}

bool valid_query_string(const char *query) {
    if (!query) return false;
    for (const unsigned char *p = reinterpret_cast<const unsigned char *>(query); *p; ++p) {
        const unsigned char ch = *p;
        if (!((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
              (ch >= '0' && ch <= '9') || ch == '%' || ch == '&' || ch == '=' ||
              ch == ',' || ch == '.' || ch == '-' || ch == '_' || ch == '~')) return false;
    }
    return true;
}

bool valid_path(const char *path) {
    if (!path || path[0] != '/' || std::strchr(path, '?')) return false;
    for (const unsigned char *p = reinterpret_cast<const unsigned char *>(path); *p; ++p) {
        const unsigned char ch = *p;
        if (!((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
              (ch >= '0' && ch <= '9') || ch == '/' || ch == '-' || ch == '_' || ch == '.')) return false;
        if (ch == '.' && (p == reinterpret_cast<const unsigned char *>(path + 1) || p[-1] == '/') &&
            (p[1] == '/' || p[1] == '\0' ||
             (p[1] == '.' && (p[2] == '/' || p[2] == '\0')))) return false;
    }
    return true;
}

bool safe_copy_utf8(char *target, size_t capacity, const char *source) {
    if (!target || capacity == 0 || !source) return false;
    const size_t source_length = std::strlen(source);
    size_t copy_length = source_length < capacity - 1 ? source_length : capacity - 1;
    // If a field must be truncated, stop before a UTF-8 continuation byte.
    while (copy_length > 0 && (static_cast<unsigned char>(source[copy_length]) & 0xC0) == 0x80) --copy_length;
    std::memcpy(target, source, copy_length);
    target[copy_length] = '\0';
    return source_length == copy_length;
}

bool json_text(const cJSON *value, char *target, size_t capacity) {
    if (!value || !target || capacity == 0) return false;
    if (cJSON_IsString(value) && value->valuestring) return safe_copy_utf8(target, capacity, value->valuestring);
    if (cJSON_IsNumber(value)) {
        const int written = std::snprintf(target, capacity, "%.0f", value->valuedouble);
        return written > 0 && static_cast<size_t>(written) < capacity;
    }
    return false;
}

bool json_number(const cJSON *value, double &number) {
    if (!value) return false;
    if (cJSON_IsNumber(value)) number = value->valuedouble;
    else if (cJSON_IsString(value) && value->valuestring) {
        errno = 0;
        char *end = nullptr;
        number = std::strtod(value->valuestring, &end);
        if (errno || end == value->valuestring || !end || *end != '\0') return false;
    } else return false;
    return std::isfinite(number);
}

void set_error(char *target, size_t capacity, const char *value) {
    if (!target || capacity == 0) return;
    std::snprintf(target, capacity, "%s", value ? value : "api-error");
}

bool url_encode(const char *source, char *target, size_t capacity) {
    static constexpr char HEX[] = "0123456789ABCDEF";
    size_t used = 0;
    for (const unsigned char *p = reinterpret_cast<const unsigned char *>(source); *p; ++p) {
        const unsigned char ch = *p;
        const bool unreserved = (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
            (ch >= '0' && ch <= '9') || ch == '-' || ch == '_' || ch == '.' || ch == '~';
        const size_t needed = unreserved ? 1 : 3;
        if (used + needed + 1 > capacity) return false;
        if (unreserved) target[used++] = static_cast<char>(ch);
        else {
            target[used++] = '%';
            target[used++] = HEX[ch >> 4];
            target[used++] = HEX[ch & 0x0F];
        }
    }
    target[used] = '\0';
    return true;
}
}  // namespace

bool configured() {
    char origin[provider_origin::max_origin_bytes + 1]{};
    size_t length = 0;
    const esp_err_t result = provider_origin::read_service_origin(origin, sizeof(origin), length);
    std::memset(origin, 0, sizeof(origin));
    return result == ESP_OK && length > 0;
}

esp_err_t get_json(const char *path, const char *query, char *body,
                   size_t body_capacity, size_t &body_length, int &http_status,
                   int64_t deadline_us) {
    body_length = 0;
    http_status = 0;
    if (!body || body_capacity < 2 || !valid_path(path) || !valid_query_string(query)) return ESP_ERR_INVALID_ARG;
    body[0] = '\0';
    if (!configured()) return ESP_ERR_NOT_SUPPORTED;
    if (deadline_us <= esp_timer_get_time()) return ESP_ERR_TIMEOUT;

    constexpr size_t URL_BYTES = provider_origin::max_origin_bytes + 128;
    network::Buffer<char, URL_BYTES> url;
    network::Buffer<uint8_t, WIRE_BYTES> wire;
    if (!url || !wire) return ESP_ERR_NO_MEM;
    char origin[provider_origin::max_origin_bytes + 1]{};
    size_t origin_length = 0;
    esp_err_t result = provider_origin::read_service_origin(origin, sizeof(origin), origin_length);
    if (result != ESP_OK) return result;
    const int url_length = std::snprintf(url.get(), URL_BYTES, "%s/api/v1/provider/weather", origin);
    std::memset(origin, 0, sizeof(origin));
    if (url_length <= 0 || static_cast<size_t>(url_length) >= URL_BYTES) return ESP_ERR_INVALID_SIZE;

    const bool use_tls = std::strncmp(url.get(), "https://", 8) == 0;
    const uint32_t lease_timeout_ms = network::policy::remaining_timeout_ms(
        deadline_us, esp_timer_get_time(), TLS_LEASE_TIMEOUT_MS);
    if (!lease_timeout_ms) return ESP_ERR_TIMEOUT;
    network::ScopedTlsSessionLease tls_lease;
    if (use_tls) {
        const esp_err_t lease_result = tls_lease.acquire(lease_timeout_ms);
        if (lease_result != ESP_OK) return lease_result;
    }
    if (deadline_us <= esp_timer_get_time()) return ESP_ERR_TIMEOUT;

    ResponseHeaders headers{};
    char request[1024]{};
    const int request_length = std::snprintf(request, sizeof(request), "{\"path\":\"%s\",\"query\":\"%s\"}", path, query);
    if (request_length <= 0 || static_cast<size_t>(request_length) >= sizeof(request)) return ESP_ERR_INVALID_SIZE;
    esp_http_client_config_t config{};
    config.url = url.get();
    config.method = HTTP_METHOD_POST;
    config.timeout_ms = HTTP_IO_TIMEOUT_MS;
    config.buffer_size = 1024;
    config.buffer_size_tx = 512;
    config.keep_alive_enable = false;
    config.disable_auto_redirect = true;
    config.crt_bundle_attach = esp_crt_bundle_attach;
    config.event_handler = capture_response_header;
    config.user_data = &headers;
    esp_http_client_handle_t client = esp_http_client_init(&config);
    if (!client) return ESP_ERR_NO_MEM;

    result = esp_http_client_set_header(client, "Content-Type", "application/json");
    if (result == ESP_OK) result = esp_http_client_set_header(client, "Accept", "application/json");
    if (result == ESP_OK) result = esp_http_client_set_post_field(client, request, request_length);
    bool opened = false;
    size_t wire_length = 0;
    if (result == ESP_OK) {
        result = arm_http_timeout(client, deadline_us);
        if (result == ESP_OK) {
            result = esp_http_client_open(client, request_length);
            opened = result == ESP_OK;
            if (result == ESP_OK && esp_timer_get_time() >= deadline_us) result = ESP_ERR_TIMEOUT;
        }
    }
    if (result == ESP_OK) {
        size_t sent = 0;
        while (sent < static_cast<size_t>(request_length)) {
            result = arm_http_timeout(client, deadline_us);
            if (result != ESP_OK) break;
            const int written = esp_http_client_write(client, request + sent,
                static_cast<int>(static_cast<size_t>(request_length) - sent));
            if (written <= 0) { result = ESP_FAIL; break; }
            sent += static_cast<size_t>(written);
        }
    }
    int64_t content_length = -1;
    if (result == ESP_OK) {
        result = arm_http_timeout(client, deadline_us);
        if (result == ESP_OK) {
            content_length = esp_http_client_fetch_headers(client);
            if (esp_timer_get_time() >= deadline_us) result = ESP_ERR_TIMEOUT;
        }
    }
    if (result == ESP_OK) {
        http_status = esp_http_client_get_status_code(client);
        if (content_length < 0) {
            result = ESP_FAIL;
        } else if (static_cast<uint64_t>(content_length) > WIRE_BYTES) {
            result = ESP_ERR_INVALID_SIZE;
        } else {
            while (result == ESP_OK) {
                if (wire_length >= WIRE_BYTES) {
                    char extra = 0;
                    result = arm_http_timeout(client, deadline_us);
                    if (result == ESP_OK) {
                        const int read = esp_http_client_read(client, &extra, 1);
                        if (esp_timer_get_time() >= deadline_us) result = ESP_ERR_TIMEOUT;
                        else if (read > 0) result = ESP_ERR_INVALID_SIZE;
                        else if (read < 0) result = ESP_FAIL;
                    }
                    break;
                }
                const size_t available = WIRE_BYTES - wire_length;
                result = arm_http_timeout(client, deadline_us);
                if (result != ESP_OK) break;
                const int read = esp_http_client_read(client, reinterpret_cast<char *>(wire.get() + wire_length),
                    static_cast<int>(available > 512 ? 512 : available));
                if (esp_timer_get_time() >= deadline_us) result = ESP_ERR_TIMEOUT;
                else if (read < 0) result = ESP_FAIL;
                else if (read == 0) break;
                else wire_length += static_cast<size_t>(read);
            }
            if (result == ESP_OK && !esp_http_client_is_complete_data_received(client)) result = ESP_FAIL;
        }
    }
    if (opened) esp_http_client_close(client);
    esp_http_client_cleanup(client);
    std::memset(request, 0, sizeof(request));
    if (use_tls) tls_lease.release();
    if (result == ESP_OK) {
        result = network::decode_http_body(wire.get(), wire_length, headers.encoding,
            body, body_capacity, body_length);
        if (result == ESP_OK && esp_timer_get_time() >= deadline_us) result = ESP_ERR_TIMEOUT;
    }
    const bool gzip = strcasecmp(headers.encoding, "gzip") == 0 ||
        (wire_length >= 2 && wire[0] == 0x1f && wire[1] == 0x8b);
    ESP_LOGI(TAG, "HTTP response: status=%d encoding=%s wire_bytes=%u json_bytes=%u result=%s",
        http_status, gzip ? "gzip" : (headers.encoding[0] ? "identity-or-unsupported" : "identity"),
        static_cast<unsigned>(wire_length), static_cast<unsigned>(body_length), esp_err_to_name(result));
    if (result == ESP_OK) body[body_length] = '\0';
    else ESP_LOGW(TAG, "Bounded QWeather HTTPS request failed: %s", esp_err_to_name(result));
    return result;
}

esp_err_t lookup_cities(const char *query, bool english, CityCandidate *results,
                        size_t result_capacity, size_t &result_count,
                        char *error_code, size_t error_capacity,
                        int64_t deadline_us) {
    result_count = 0;
    if (error_code && error_capacity) error_code[0] = '\0';
    if (!query || !results || result_capacity == 0 || !error_code || error_capacity == 0) return ESP_ERR_INVALID_ARG;
    const size_t query_length = std::strlen(query);
    if (!query_length || query_length > MAX_QUERY_BYTES) return ESP_ERR_INVALID_ARG;
    if (deadline_us <= esp_timer_get_time()) {
        set_error(error_code, error_capacity, "job-deadline-exceeded");
        return ESP_ERR_TIMEOUT;
    }
    for (const unsigned char *p = reinterpret_cast<const unsigned char *>(query); *p; ++p) {
        if (*p < 0x20 || *p == 0x7f) return ESP_ERR_INVALID_ARG;
    }
    if (!configured()) {
        set_error(error_code, error_capacity, "weather-provider-unconfigured");
        return ESP_ERR_NOT_SUPPORTED;
    }

    struct LookupScratch {
        char encoded[MAX_QUERY_BYTES * 3 + 1]{};
        char params[MAX_QUERY_BYTES * 3 + 32]{};
        char body[RESPONSE_BYTES]{};
    };
    network::Buffer<LookupScratch> scratch;
    if (!scratch) {
        set_error(error_code, error_capacity, "no-memory");
        return ESP_ERR_NO_MEM;
    }
    if (!url_encode(query, scratch->encoded, sizeof(scratch->encoded))) return ESP_ERR_INVALID_SIZE;
    const int params_length = std::snprintf(scratch->params, sizeof(scratch->params), "location=%s&lang=%s&number=%u",
                                             scratch->encoded, english ? "en" : "zh",
                                             static_cast<unsigned>(GEO_MAX_RESULTS));
    if (params_length <= 0 || static_cast<size_t>(params_length) >= sizeof(scratch->params)) return ESP_ERR_INVALID_SIZE;
    size_t body_length = 0;
    int status = 0;
    const esp_err_t request_result = get_json("/geo/v2/city/lookup", scratch->params, scratch->body,
                                               sizeof(scratch->body), body_length, status, deadline_us);
    if (request_result != ESP_OK) {
        const char *error = esp_timer_get_time() >= deadline_us ? "job-deadline-exceeded" :
            request_result == ESP_ERR_INVALID_SIZE ? "response-too-large" :
            request_result == ESP_ERR_NO_MEM ? "no-memory" :
            request_result == ESP_ERR_NOT_SUPPORTED ? "unsupported-encoding" :
            (request_result == ESP_ERR_INVALID_RESPONSE || request_result == ESP_ERR_INVALID_CRC)
                ? "invalid-compressed-response" : "https-failed";
        set_error(error_code, error_capacity, error);
        return request_result;
    }
    if (esp_timer_get_time() >= deadline_us) {
        set_error(error_code, error_capacity, "job-deadline-exceeded");
        return ESP_ERR_TIMEOUT;
    }
    if (status == 401) { set_error(error_code, error_capacity, "http-401"); return ESP_ERR_INVALID_RESPONSE; }
    if (status == 403) { set_error(error_code, error_capacity, "http-403"); return ESP_ERR_INVALID_RESPONSE; }
    if (status == 400) {
        cJSON *error_root = cJSON_ParseWithLength(scratch->body, body_length);
        const cJSON *provider_error = error_root && cJSON_IsObject(error_root)
            ? cJSON_GetObjectItemCaseSensitive(error_root, "error") : nullptr;
        const cJSON *type_item = cJSON_IsObject(provider_error)
            ? cJSON_GetObjectItemCaseSensitive(provider_error, "type") : nullptr;
        const char *type = cJSON_IsString(type_item) ? type_item->valuestring : nullptr;
        constexpr char NO_SUCH_LOCATION_SUFFIX[] = "#no-such-location";
        const size_t type_length = type ? std::strlen(type) : 0;
        const bool no_such_location = type_length >= sizeof(NO_SUCH_LOCATION_SUFFIX) - 1 &&
            std::strcmp(type + type_length - (sizeof(NO_SUCH_LOCATION_SUFFIX) - 1),
                        NO_SUCH_LOCATION_SUFFIX) == 0;
        cJSON_Delete(error_root);
        if (no_such_location) {
            ESP_LOGI(TAG, "GeoAPI city lookup returned no matching location");
            return ESP_OK;
        }
    }
    if (status != 200) { set_error(error_code, error_capacity, "http-error"); return ESP_ERR_INVALID_RESPONSE; }

    cJSON *root = cJSON_ParseWithLength(scratch->body, body_length);
    if (!root || !cJSON_IsObject(root)) {
        cJSON_Delete(root);
        set_error(error_code, error_capacity, "invalid-json");
        return ESP_ERR_INVALID_RESPONSE;
    }
    const cJSON *api_code = cJSON_GetObjectItemCaseSensitive(root, "code");
    const char *code = cJSON_IsString(api_code) ? api_code->valuestring : nullptr;
    if (code && std::strcmp(code, "404") == 0) {
        cJSON_Delete(root);
        return ESP_OK;
    }
    if (!code || std::strcmp(code, "200") != 0) {
        set_error(error_code, error_capacity, code ? "api-error" : "invalid-json");
        cJSON_Delete(root);
        return ESP_ERR_INVALID_RESPONSE;
    }
    const cJSON *locations = cJSON_GetObjectItemCaseSensitive(root, "location");
    if (cJSON_IsArray(locations)) {
        const size_t limit = result_capacity < GEO_MAX_RESULTS ? result_capacity : GEO_MAX_RESULTS;
        for (const cJSON *item = locations->child; item && result_count < limit; item = item->next) {
            if (!cJSON_IsObject(item)) continue;
            CityCandidate candidate{};
            const bool valid_name = json_text(cJSON_GetObjectItemCaseSensitive(item, "name"), candidate.name, sizeof(candidate.name));
            const bool valid_id = json_text(cJSON_GetObjectItemCaseSensitive(item, "id"), candidate.id, sizeof(candidate.id));
            const bool valid_lat = json_number(cJSON_GetObjectItemCaseSensitive(item, "lat"), candidate.latitude);
            const bool valid_lon = json_number(cJSON_GetObjectItemCaseSensitive(item, "lon"), candidate.longitude);
            if (!valid_name || !valid_id || !valid_lat || !valid_lon ||
                candidate.latitude < -90 || candidate.latitude > 90 ||
                candidate.longitude < -180 || candidate.longitude > 180) continue;
            json_text(cJSON_GetObjectItemCaseSensitive(item, "adm2"), candidate.adm2, sizeof(candidate.adm2));
            json_text(cJSON_GetObjectItemCaseSensitive(item, "adm1"), candidate.adm1, sizeof(candidate.adm1));
            json_text(cJSON_GetObjectItemCaseSensitive(item, "country"), candidate.country, sizeof(candidate.country));
            results[result_count++] = candidate;
        }
    }
    cJSON_Delete(root);
    if (esp_timer_get_time() >= deadline_us) {
        result_count = 0;
        set_error(error_code, error_capacity, "job-deadline-exceeded");
        return ESP_ERR_TIMEOUT;
    }
    return ESP_OK;
}

namespace {
constexpr size_t WEATHER_QUERY_BYTES = 80;

struct WeatherFetchScratch {
    char path[128]{};
    char query[WEATHER_QUERY_BYTES]{};
    char body[RESPONSE_BYTES]{};
};

bool parse_forecast_time(const cJSON *item, char output[6]) {
    char timestamp[48]{};
    if (!json_text(item, timestamp, sizeof(timestamp))) return false;
    const char *time = std::strchr(timestamp, 'T');
    if (!time || std::strlen(time + 1) < 5) return false;
    time++;
    if (time[0] < '0' || time[0] > '9' || time[1] < '0' || time[1] > '9' ||
        time[2] != ':' || time[3] < '0' || time[3] > '9' || time[4] < '0' || time[4] > '9') return false;
    std::memcpy(output, time, 5);
    output[5] = '\0';
    return true;
}

bool parse_temperature(const cJSON *item, char output[8]) {
    if (cJSON_IsObject(item)) item = cJSON_GetObjectItemCaseSensitive(item, "value");
    return json_text(item, output, 8);
}

bool parse_humidity_percent(const cJSON *item, char output[8]) {
    if (!cJSON_IsNumber(item) || !std::isfinite(item->valuedouble) ||
        item->valuedouble < 0.0 || item->valuedouble > 1.0) return false;
    const int written = std::snprintf(output, 8, "%.0f", item->valuedouble * 100.0);
    return written > 0 && written < 8;
}

bool parse_weather_condition(const cJSON *item, char *text, size_t text_capacity,
                             char code[4]) {
    if (!cJSON_IsObject(item)) return false;
    return json_text(cJSON_GetObjectItemCaseSensitive(item, "text"), text, text_capacity) &&
        json_text(cJSON_GetObjectItemCaseSensitive(item, "code"), code, 4);
}

bool parse_wind_scale(const cJSON *item, char output[8]) {
    if (!cJSON_IsObject(item)) return false;
    return json_text(cJSON_GetObjectItemCaseSensitive(item, "scale"), output, 8);
}

const cJSON *select_aqi_index(const cJSON *indexes, bool mainland) {
    if (!cJSON_IsArray(indexes)) return nullptr;
    const cJSON *universal = nullptr;
    const cJSON *china_hourly = nullptr;
    for (const cJSON *item = indexes->child; item; item = item->next) {
        if (!cJSON_IsObject(item)) continue;
        const cJSON *code_item = cJSON_GetObjectItemCaseSensitive(item, "code");
        const char *code = cJSON_IsString(code_item) ? code_item->valuestring : nullptr;
        if (!code) continue;
        if (mainland) {
            if (std::strcmp(code, "cn-mee") == 0) return item;
            if (std::strcmp(code, "cn-mee-1h") == 0) china_hourly = item;
        } else if (std::strcmp(code, "qaqi") == 0) {
            universal = item;
        } else {
            return item;
        }
    }
    return mainland ? china_hourly : universal;
}

esp_err_t get_weather_json(const char *path, const char *query, int64_t deadline_us,
                           WeatherFetchScratch &scratch,
                           cJSON **root, int &status, char *error, size_t error_capacity) {
    size_t length = 0;
    status = 0;
    const esp_err_t result = get_json(path, query, scratch.body, sizeof(scratch.body), length,
                                      status, deadline_us);
    if (result != ESP_OK) {
        set_error(error, error_capacity, esp_timer_get_time() >= deadline_us ? "job-deadline-exceeded" :
            result == ESP_ERR_INVALID_SIZE ? "response-too-large" :
            result == ESP_ERR_NOT_SUPPORTED ? "weather-provider-unconfigured" :
            result == ESP_ERR_INVALID_RESPONSE || result == ESP_ERR_INVALID_CRC
                ? "invalid-compressed-response" : "https-failed");
        return result;
    }
    if (status == 429 || status >= 500) {
        set_error(error, error_capacity, "http-retry");
        return ESP_ERR_INVALID_RESPONSE;
    }
    if (status != 200) {
        set_error(error, error_capacity, status == 401 ? "http-401" :
            status == 403 ? "http-403" : "http-error");
        return ESP_ERR_INVALID_RESPONSE;
    }
    *root = cJSON_ParseWithLength(scratch.body, length);
    if (!*root || !cJSON_IsObject(*root)) {
        cJSON_Delete(*root);
        *root = nullptr;
        set_error(error, error_capacity, "invalid-json");
        return ESP_ERR_INVALID_RESPONSE;
    }
    return ESP_OK;
}
}  // namespace

esp_err_t fetch_display_weather(double latitude, double longitude,
                                bool mainland, bool english,
                                WeatherData &data,
                                char *error_code, size_t error_capacity,
                                int64_t deadline_us) {
    data = WeatherData{};
    if (error_code && error_capacity) error_code[0] = '\0';
    if (!error_code || error_capacity == 0 || !std::isfinite(latitude) || !std::isfinite(longitude) ||
        latitude < -90.0 || latitude > 90.0 || longitude < -180.0 || longitude > 180.0) return ESP_ERR_INVALID_ARG;
    if (deadline_us <= esp_timer_get_time()) {
        set_error(error_code, error_capacity, "job-deadline-exceeded");
        return ESP_ERR_TIMEOUT;
    }
    if (!configured()) {
        set_error(error_code, error_capacity, "weather-provider-unconfigured");
        return ESP_ERR_NOT_SUPPORTED;
    }
    network::Buffer<WeatherFetchScratch> scratch;
    if (!scratch) {
        set_error(error_code, error_capacity, "no-memory");
        return ESP_ERR_NO_MEM;
    }
    const int query_length = std::snprintf(scratch->query, sizeof(scratch->query),
        "lang=%s", english ? "en" : "zh");
    if (query_length <= 0 || static_cast<size_t>(query_length) >= sizeof(scratch->query)) {
        set_error(error_code, error_capacity, "invalid-query");
        return ESP_ERR_INVALID_SIZE;
    }

    WeatherData candidate{};
    int status = 0;
    cJSON *root = nullptr;
    int path_length = std::snprintf(scratch->path, sizeof(scratch->path),
        "/weather/v1/current/%.2f/%.2f", latitude, longitude);
    if (path_length <= 0 || static_cast<size_t>(path_length) >= sizeof(scratch->path)) {
        set_error(error_code, error_capacity, "invalid-location");
        return ESP_ERR_INVALID_SIZE;
    }
    esp_err_t result = get_weather_json(scratch->path, scratch->query, deadline_us, *scratch,
        &root, status, error_code, error_capacity);
    if (result != ESP_OK) return result;
    const cJSON *condition = cJSON_GetObjectItemCaseSensitive(root, "condition");
    const cJSON *wind = cJSON_GetObjectItemCaseSensitive(root, "wind");
    const bool current_ok =
        parse_temperature(cJSON_GetObjectItemCaseSensitive(root, "temperature"), candidate.temperature) &&
        parse_weather_condition(condition, candidate.condition, sizeof(candidate.condition), candidate.icon) &&
        parse_humidity_percent(cJSON_GetObjectItemCaseSensitive(root, "humidity"), candidate.humidity) &&
        parse_wind_scale(wind, candidate.windScale);
    cJSON_Delete(root);
    root = nullptr;
    if (!current_ok) {
        set_error(error_code, error_capacity, "invalid-current-weather");
        return ESP_ERR_INVALID_RESPONSE;
    }

    std::snprintf(scratch->query, sizeof(scratch->query), "hours=6&localTime=true&lang=%s",
                  english ? "en" : "zh");
    path_length = std::snprintf(scratch->path, sizeof(scratch->path),
        "/weather/v1/hourly/%.2f/%.2f", latitude, longitude);
    if (path_length <= 0 || static_cast<size_t>(path_length) >= sizeof(scratch->path)) {
        set_error(error_code, error_capacity, "invalid-location");
        return ESP_ERR_INVALID_SIZE;
    }
    result = get_weather_json(scratch->path, scratch->query, deadline_us, *scratch,
        &root, status, error_code, error_capacity);
    if (result != ESP_OK) return result;
    const cJSON *hours = cJSON_GetObjectItemCaseSensitive(root, "hours");
    if (cJSON_IsArray(hours)) {
        for (const cJSON *item = hours->child; item && candidate.forecastCount < WEATHER_DISPLAY_HOURS; item = item->next) {
            if (!cJSON_IsObject(item)) continue;
            WeatherForecastHour forecast{};
            const cJSON *time_item = cJSON_GetObjectItemCaseSensitive(item, "forecastTime");
            if (!time_item) time_item = cJSON_GetObjectItemCaseSensitive(item, "forecastStartTime");
            if (!time_item) time_item = cJSON_GetObjectItemCaseSensitive(item, "fxTime");
            const cJSON *condition_item = cJSON_GetObjectItemCaseSensitive(item, "condition");
            if (!parse_forecast_time(time_item, forecast.time) ||
                !parse_temperature(cJSON_GetObjectItemCaseSensitive(item, "temperature"), forecast.temperature) ||
                !cJSON_IsObject(condition_item) ||
                !json_text(cJSON_GetObjectItemCaseSensitive(condition_item, "code"), forecast.icon, sizeof(forecast.icon))) continue;
            candidate.forecast[candidate.forecastCount++] = forecast;
        }
    }
    cJSON_Delete(root);
    root = nullptr;
    if (candidate.forecastCount == 0) {
        set_error(error_code, error_capacity, "invalid-hourly-weather");
        return ESP_ERR_INVALID_RESPONSE;
    }

    std::snprintf(scratch->query, sizeof(scratch->query), "lang=%s", english ? "en" : "zh");
    path_length = std::snprintf(scratch->path, sizeof(scratch->path),
        "/airquality/v1/current/%.2f/%.2f", latitude, longitude);
    if (path_length <= 0 || static_cast<size_t>(path_length) >= sizeof(scratch->path)) {
        set_error(error_code, error_capacity, "invalid-location");
        return ESP_ERR_INVALID_SIZE;
    }
    result = get_weather_json(scratch->path, scratch->query, deadline_us, *scratch,
        &root, status, error_code, error_capacity);
    if (result != ESP_OK) return result;
    const cJSON *selected = select_aqi_index(cJSON_GetObjectItemCaseSensitive(root, "indexes"), mainland);
    if (selected) {
        const cJSON *code_item = cJSON_GetObjectItemCaseSensitive(selected, "code");
        const cJSON *display_item = cJSON_GetObjectItemCaseSensitive(selected, "aqiDisplay");
        const cJSON *category_item = cJSON_GetObjectItemCaseSensitive(selected, "category");
        if (!json_text(display_item, candidate.aqi, sizeof(candidate.aqi))) {
            const cJSON *aqi_item = cJSON_GetObjectItemCaseSensitive(selected, "aqi");
            if (!json_text(aqi_item, candidate.aqi, sizeof(candidate.aqi))) {
                cJSON_Delete(root);
                set_error(error_code, error_capacity, "invalid-aqi");
                return ESP_ERR_INVALID_RESPONSE;
            }
        }
        if (cJSON_IsString(code_item) && code_item->valuestring)
            safe_copy_utf8(candidate.aqiStandard, sizeof(candidate.aqiStandard), code_item->valuestring);
        if (!json_text(category_item, candidate.aqiCategory, sizeof(candidate.aqiCategory)))
            std::snprintf(candidate.aqiCategory, sizeof(candidate.aqiCategory), "-");
    } else {
        std::snprintf(candidate.aqi, sizeof(candidate.aqi), "—");
        std::snprintf(candidate.aqiCategory, sizeof(candidate.aqiCategory), "无本地数据");
    }
    cJSON_Delete(root);
    if (esp_timer_get_time() >= deadline_us) {
        set_error(error_code, error_capacity, "job-deadline-exceeded");
        return ESP_ERR_TIMEOUT;
    }
    candidate.fetchedAtUtc = static_cast<int64_t>(std::time(nullptr));
    data = candidate;
    return ESP_OK;
}
}  // namespace qweather
