#include "qweather_service.hpp"
#include "ai_usage_component.hpp"
#include "network_buffer.hpp"

#include <cstdio>
#include <cstring>
#include <memory>
#include <new>
#include <algorithm>
#include <limits>
#include <ctime>

#include "cJSON.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "network_scheduler.hpp"
#include "bambu_service.hpp"
#include "clock_date_component.hpp"
#include "countdown_component.hpp"
#include "daily_quote_component.hpp"
#include "agenda_today_component.hpp"
#include "component_config_manager.hpp"
#include "dashboard_layout_schema.hpp"
#include "gmail_unread_component.hpp"
#include "lunar_almanac_data.hpp"
#include "qweather_client.hpp"
#include "time_service.hpp"
#include "weather_component.hpp"
#include "wifi_provisioning/manager.h"

namespace {
constexpr char TAG[] = "qweather-service";
constexpr size_t QUERY_BYTES = 241;
constexpr size_t MAX_CANDIDATES = qweather::GEO_MAX_RESULTS;
constexpr uint32_t GEO_TIMEOUT_TICKS = pdMS_TO_TICKS(8000);
constexpr int64_t WEATHER_JOB_TIMEOUT_US = 10LL * 60LL * 1000000LL;
constexpr int64_t HTTP_TICKET_LIFETIME_US = 10LL * 60LL * 1000000LL;
constexpr size_t HTTP_TICKET_CAPACITY = 16;
constexpr uint8_t WEATHER_JOB_MAX_ATTEMPTS = 3;
constexpr uint16_t WEATHER_RETRY_DELAY_MS = 5000;
// ESP-IDF keeps these pointers until it sends the response; values must outlive this helper.
constexpr char WEATHER_CORS_ALLOWED_HEADERS[] =
    "Content-Type, X-MSP-Weather-Token, X-MSP-Component";
constexpr char AI_USAGE_CORS_ALLOWED_HEADERS[] =
    "Content-Type, X-MSP-Weather-Token, X-MSP-Component, "
    "X-MSP-AI-Instance-ID, X-MSP-AI-Pending-ID, X-MSP-AI-Language, X-MSP-AI-Token-Test, X-MSP-AI-OAuth-Step";

enum class JobStatus : uint8_t { Idle, Queued, Running, Done, Failed };
struct GeoJobState {
    uint32_t id = 0;
    JobStatus status = JobStatus::Idle;
    bool english = false;
    char error[40]{};
    size_t count = 0;
    qweather::CityCandidate candidates[MAX_CANDIDATES]{};
};

GeoJobState job{};
SemaphoreHandle_t job_mutex = nullptr;
uint32_t next_job_id = 1;
bool initialized = false;
struct HttpTicketSlot {
    char value[33]{};
    int64_t expires_at_us = 0;
};
HttpTicketSlot http_tickets[HTTP_TICKET_CAPACITY]{};

void set_error(char *target, size_t capacity, const char *source) {
    if (!target || !capacity) return;
    std::snprintf(target, capacity, "%s", source ? source : "api-error");
}

bool http_ticket_is_active(const char *candidate) {
    if (!candidate || std::strlen(candidate) != 32 || !job_mutex ||
        xSemaphoreTake(job_mutex, GEO_TIMEOUT_TICKS) != pdTRUE) return false;
    const int64_t now = esp_timer_get_time();
    bool valid = false;
    for (auto &slot : http_tickets) {
        if (!slot.value[0]) continue;
        if (now >= slot.expires_at_us) {
            std::memset(slot.value, 0, sizeof(slot.value));
            slot.expires_at_us = 0;
            continue;
        }
        unsigned difference = 0;
        for (size_t index = 0; index < 32; ++index)
            difference |= static_cast<unsigned char>(candidate[index]) ^
                          static_cast<unsigned char>(slot.value[index]);
        valid = valid || difference == 0;
    }
    xSemaphoreGive(job_mutex);
    return valid;
}

const char *status_text(JobStatus status) {
    switch (status) {
        case JobStatus::Queued: return "queued";
        case JobStatus::Running: return "running";
        case JobStatus::Done: return "done";
        case JobStatus::Failed: return "failed";
        default: return "idle";
    }
}

void store_city_candidates(uint32_t id, const qweather::CityCandidate *candidates, size_t count) {
    if (xSemaphoreTake(job_mutex, portMAX_DELAY) != pdTRUE) return;
    if (job.id == id && job.status == JobStatus::Running) {
        job.count = count > MAX_CANDIDATES ? MAX_CANDIDATES : count;
        if (job.count && candidates)
            std::memcpy(job.candidates, candidates, sizeof(job.candidates[0]) * job.count);
    }
    xSemaphoreGive(job_mutex);
}

void complete_city_lookup(const network::Job &request, network::JobTerminal terminal,
                          const network::JobResult &result, void *) {
    const char *error = terminal == network::JobTerminal::Cancelled ? "cancelled" :
        terminal == network::JobTerminal::Succeeded ? nullptr :
        (result.error[0] ? result.error : "job-failed");
    if (xSemaphoreTake(job_mutex, portMAX_DELAY) != pdTRUE) return;
    bool completed = false;
    if (job.id == request.id && (job.status == JobStatus::Queued || job.status == JobStatus::Running)) {
        if (error) {
            set_error(job.error, sizeof(job.error), error);
            job.count = 0;
            job.status = JobStatus::Failed;
        } else {
            job.error[0] = '\0';
            job.status = JobStatus::Done;
        }
        completed = true;
    }
    const size_t candidate_count = completed && !error ? job.count : 0;
    xSemaphoreGive(job_mutex);
    if (completed) ESP_LOGI(TAG, "City lookup job %lu completed: result=%s candidates=%u",
        static_cast<unsigned long>(request.id), error ? error : "ok", static_cast<unsigned>(candidate_count));
}

network::JobResult run_city_lookup(const network::Job &request,
                                   const char *prerequisite_error, void *) {
    const uint32_t id = request.id;
    char query[QUERY_BYTES]{};
    bool english = false;
    if (xSemaphoreTake(job_mutex, GEO_TIMEOUT_TICKS) != pdTRUE) return {"busy", false};
    const bool current = job.id == id &&
        (job.status == JobStatus::Queued || job.status == JobStatus::Running);
    if (current) {
        job.status = JobStatus::Running;
        if (!prerequisite_error && request.payloadLength < sizeof(query)) {
            std::memcpy(query, request.payload, request.payloadLength);
            query[request.payloadLength] = '\0';
            english = job.english;
        }
    }
    xSemaphoreGive(job_mutex);
    if (!current) return {"job-superseded", false};
    if (prerequisite_error) return {prerequisite_error, false};
    if (request.payloadLength == 0 || request.payloadLength >= sizeof(query)) return {"invalid-query", false};

    network::Buffer<qweather::CityCandidate, MAX_CANDIDATES> candidates;
    if (!candidates) return {"no-memory", false};
    size_t count = 0;
    char error_code[40]{};
    const esp_err_t result = qweather::lookup_cities(query, english, candidates.get(),
        MAX_CANDIDATES, count, error_code, sizeof(error_code), request.deadlineUs);
    std::memset(query, 0, sizeof(query));
    const char *error = result == ESP_OK ? nullptr : (error_code[0] ? error_code : "api-error");
    const bool retryable = error && std::strcmp(error, "https-failed") == 0 &&
        request.attempt + 1 < request.maxAttempts && request.retryDelayMs > 0 &&
        request.deadlineUs - esp_timer_get_time() > static_cast<int64_t>(request.retryDelayMs) * 1000LL;
    if (!retryable && !error) store_city_candidates(id, candidates.get(), count);
    const network::JobResult outcome{error, retryable};
    std::memset(error_code, 0, sizeof(error_code));
    return outcome;
}

struct WeatherRefreshPayload {
    uint8_t slot = 0;
    uint8_t reserved[3]{};
    uint32_t revision = 0;
};
static_assert(sizeof(WeatherRefreshPayload) <= network::JOB_PAYLOAD_BYTES,
              "weather refresh scheduler payload must remain bounded");

network::JobResult run_weather_refresh(const network::Job &request,
                                       const char *prerequisite_error, void *) {
    if (request.payloadLength != sizeof(WeatherRefreshPayload)) return {"invalid-weather-job", false};
    WeatherRefreshPayload payload{};
    std::memcpy(&payload, request.payload, sizeof(payload));
    if (payload.slot >= WEATHER_MAX_INSTANCES || payload.revision == 0) return {"invalid-weather-job", false};
    if (prerequisite_error) return {prerequisite_error, false};

    WeatherConfig config{};
    if (!weather_component_get_refresh_config(payload.slot, payload.revision, config)) return {"superseded", false};

    WeatherData data{};
    char error[40]{};
    const esp_err_t result = qweather::fetch_display_weather(
        static_cast<double>(config.latitude_e7) / 10000000.0,
        static_cast<double>(config.longitude_e7) / 10000000.0,
        config.coordinate_system == WeatherCoordinateSystem::Gcj02,
        config.language == WeatherLanguage::English,
        data, error, sizeof(error), request.deadlineUs);
    const bool retryable_error = result != ESP_OK &&
        (std::strcmp(error, "https-failed") == 0 || std::strcmp(error, "http-retry") == 0);
    const bool retryable = retryable_error && request.attempt + 1 < request.maxAttempts &&
        request.retryDelayMs > 0 &&
        request.deadlineUs - esp_timer_get_time() > static_cast<int64_t>(request.retryDelayMs) * 1000LL;
    if (result == ESP_OK)
        weather_component_publish_refresh_data(payload.slot, payload.revision, request.id, data);
    return {result == ESP_OK ? nullptr : (error[0] ? error : "weather-fetch-failed"), retryable};
}

void complete_weather_refresh(const network::Job &request, network::JobTerminal terminal,
                              const network::JobResult &result, void *) {
    if (request.payloadLength != sizeof(WeatherRefreshPayload)) return;
    WeatherRefreshPayload payload{};
    std::memcpy(&payload, request.payload, sizeof(payload));
    if (payload.slot >= WEATHER_MAX_INSTANCES || payload.revision == 0) return;
    const char *error = terminal == network::JobTerminal::Succeeded ? nullptr :
        terminal == network::JobTerminal::Cancelled ? "cancelled" :
        (result.error[0] ? result.error : "job-failed");
    weather_component_refresh_finished(payload.slot, payload.revision, request.id, error);
    ESP_LOGI(TAG, "Weather refresh id=%lu completed: result=%s",
             static_cast<unsigned long>(request.id), error ? error : "ok");
}

bool add_string(cJSON *object, const char *name, const char *value) {
    return cJSON_AddStringToObject(object, name, value ? value : "") != nullptr;
}

esp_err_t make_response(cJSON *response, uint8_t **output, ssize_t *output_len) {
    if (!response || !output || !output_len) {
        cJSON_Delete(response);
        return ESP_ERR_INVALID_ARG;
    }
    char *serialized = cJSON_PrintUnformatted(response);
    cJSON_Delete(response);
    if (!serialized) return ESP_ERR_NO_MEM;
    const size_t length = std::strlen(serialized);
    if (length > 480) {
        cJSON_free(serialized);
        return ESP_ERR_INVALID_SIZE;
    }
    *output = reinterpret_cast<uint8_t *>(serialized);
    *output_len = static_cast<ssize_t>(length);
    return ESP_OK;
}

esp_err_t simple_error(const char *error, uint8_t **output, ssize_t *output_len) {
    cJSON *response = cJSON_CreateObject();
    if (!response || !cJSON_AddFalseToObject(response, "ok") || !add_string(response, "error", error)) {
        cJSON_Delete(response);
        return ESP_ERR_NO_MEM;
    }
    return make_response(response, output, output_len);
}

esp_err_t process_geo_request(const uint8_t *input, ssize_t input_len,
                              uint8_t **output, ssize_t *output_len) {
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
    cJSON *response = cJSON_CreateObject();
    if (!response) {
        cJSON_Delete(request);
        return ESP_ERR_NO_MEM;
    }
    bool ok = cJSON_AddBoolToObject(response, "ok", true) != nullptr;
    const char *operation = op->valuestring;

    if (ok && std::strcmp(operation, "lookup") == 0) {
        const cJSON *query_item = cJSON_GetObjectItemCaseSensitive(request, "query");
        const cJSON *language_item = cJSON_GetObjectItemCaseSensitive(request, "language");
        bool english = false;
        if (language_item) {
            if (!cJSON_IsString(language_item) || !language_item->valuestring ||
                (std::strcmp(language_item->valuestring, "zh") != 0 &&
                 std::strcmp(language_item->valuestring, "en") != 0)) {
                cJSON_Delete(response);
                cJSON_Delete(request);
                return simple_error("invalid-language", output, output_len);
            }
            english = std::strcmp(language_item->valuestring, "en") == 0;
        }
        const size_t query_length = cJSON_IsString(query_item) && query_item->valuestring
            ? std::strlen(query_item->valuestring) : 0;
        if (!query_length || query_length >= QUERY_BYTES) {
            cJSON_Delete(response);
            cJSON_Delete(request);
            return simple_error("invalid-query", output, output_len);
        }
        if (xSemaphoreTake(job_mutex, GEO_TIMEOUT_TICKS) != pdTRUE) {
            cJSON_Delete(response);
            cJSON_Delete(request);
            return simple_error("busy", output, output_len);
        }
        if (job.status == JobStatus::Queued || job.status == JobStatus::Running) {
            xSemaphoreGive(job_mutex);
            cJSON_Delete(response);
            cJSON_Delete(request);
            return simple_error("busy", output, output_len);
        }
        job = GeoJobState{};
        job.id = next_job_id++;
        if (next_job_id == 0) next_job_id = 1;
        job.status = JobStatus::Queued;
        job.english = english;
        const uint32_t id = job.id;
        xSemaphoreGive(job_mutex);
        network::Job network_job{};
        network_job.id = id;
        network_job.kind = network::JobKind::QWeatherCityLookup;
        network_job.priority = network::JobPriority::Interactive;
        network_job.maxAttempts = 2;
        network_job.requiresTimeSync = true;
        network_job.retryDelayMs = 1000;
        network_job.payloadLength = static_cast<uint16_t>(query_length);
        network_job.deadlineUs = esp_timer_get_time() + 30LL * 1000000LL;
        std::memcpy(network_job.payload, query_item->valuestring, query_length);
        if (network::submit(network_job) != ESP_OK) {
            if (xSemaphoreTake(job_mutex, GEO_TIMEOUT_TICKS) == pdTRUE) {
                if (job.id == id && job.status == JobStatus::Queued) job.status = JobStatus::Failed;
                set_error(job.error, sizeof(job.error), "queue-busy");
                xSemaphoreGive(job_mutex);
            }
            cJSON_Delete(response);
            cJSON_Delete(request);
            return simple_error("busy", output, output_len);
        }
        ok = cJSON_AddNumberToObject(response, "job", static_cast<double>(id)) != nullptr &&
             add_string(response, "status", "queued");
    } else if (ok && (std::strcmp(operation, "status") == 0 || std::strcmp(operation, "result") == 0)) {
        const cJSON *job_item = cJSON_GetObjectItemCaseSensitive(request, "job");
        if (!cJSON_IsNumber(job_item) || job_item->valuedouble < 1 || job_item->valuedouble > 4294967295.0) {
            cJSON_Delete(response);
            cJSON_Delete(request);
            return simple_error("invalid-job", output, output_len);
        }
        const uint32_t id = static_cast<uint32_t>(job_item->valuedouble);
        if (xSemaphoreTake(job_mutex, GEO_TIMEOUT_TICKS) != pdTRUE) {
            cJSON_Delete(response);
            cJSON_Delete(request);
            return simple_error("busy", output, output_len);
        }
        if (job.id != id || job.status == JobStatus::Idle) {
            xSemaphoreGive(job_mutex);
            cJSON_Delete(response);
            cJSON_Delete(request);
            return simple_error("job-not-found", output, output_len);
        }
        ok = cJSON_AddNumberToObject(response, "job", static_cast<double>(id)) != nullptr &&
             add_string(response, "status", status_text(job.status));
        if (job.status == JobStatus::Failed && ok) ok = add_string(response, "error", job.error);
        if (job.status == JobStatus::Done && ok && std::strcmp(operation, "status") == 0) {
            ok = cJSON_AddNumberToObject(response, "count", static_cast<double>(job.count)) != nullptr;
        }
        if (job.status == JobStatus::Done && std::strcmp(operation, "result") == 0 && ok) {
            const cJSON *index_item = cJSON_GetObjectItemCaseSensitive(request, "index");
            if (!cJSON_IsNumber(index_item) || index_item->valuedouble < 0 ||
                index_item->valuedouble >= static_cast<double>(job.count)) {
                ok = false;
            } else {
                const size_t index = static_cast<size_t>(index_item->valuedouble);
                const auto candidate = job.candidates[index];
                cJSON *item = cJSON_CreateObject();
                if (!item) ok = false;
                else {
                    ok = add_string(item, "name", candidate.name) && add_string(item, "id", candidate.id) &&
                        add_string(item, "adm2", candidate.adm2) && add_string(item, "adm1", candidate.adm1) &&
                        add_string(item, "country", candidate.country) &&
                        cJSON_AddNumberToObject(item, "lat", candidate.latitude) != nullptr &&
                        cJSON_AddNumberToObject(item, "lon", candidate.longitude) != nullptr;
                    if (ok) ok = cJSON_AddItemToObject(response, "candidate", item);
                    if (!ok) cJSON_Delete(item);
                }
            }
        }
        xSemaphoreGive(job_mutex);
        if (!ok) {
            cJSON_Delete(response);
            cJSON_Delete(request);
            return simple_error("invalid-request", output, output_len);
        }
    } else if (ok) {
        cJSON_Delete(response);
        cJSON_Delete(request);
        return simple_error("invalid-operation", output, output_len);
    }

    cJSON_Delete(request);
    if (!ok) {
        cJSON_Delete(response);
        return ESP_ERR_NO_MEM;
    }
    return make_response(response, output, output_len);
}

esp_err_t auth_handler(uint32_t, const uint8_t *input, ssize_t input_len,
                       uint8_t **output, ssize_t *output_len, void *) {
    if (!input || !output || !output_len || input_len <= 0 || input_len > 128) return ESP_ERR_INVALID_ARG;
    *output = nullptr;
    *output_len = 0;
    cJSON *request = cJSON_ParseWithLength(reinterpret_cast<const char *>(input), static_cast<size_t>(input_len));
    const cJSON *op = request && cJSON_IsObject(request) ? cJSON_GetObjectItemCaseSensitive(request, "op") : nullptr;
    if (!cJSON_IsString(op) || !op->valuestring || std::strcmp(op->valuestring, "ticket") != 0) {
        cJSON_Delete(request);
        return simple_error("invalid-operation", output, output_len);
    }
    cJSON_Delete(request);
    // The ticket now protects read-only access to the shared component snapshot
    // as well as GeoAPI. Issuing it must not depend on weather being configured.
    static constexpr char HEX[] = "0123456789abcdef";
    uint8_t random[16]{};
    esp_fill_random(random, sizeof(random));
    char next_ticket[33]{};
    for (size_t i = 0; i < sizeof(random); ++i) {
        next_ticket[i * 2] = HEX[random[i] >> 4];
        next_ticket[i * 2 + 1] = HEX[random[i] & 0x0F];
    }
    if (xSemaphoreTake(job_mutex, GEO_TIMEOUT_TICKS) != pdTRUE) {
        std::memset(next_ticket, 0, sizeof(next_ticket));
        return simple_error("busy", output, output_len);
    }
    const int64_t now = esp_timer_get_time();
    size_t target = HTTP_TICKET_CAPACITY;
    int64_t earliest_expiry = std::numeric_limits<int64_t>::max();
    for (size_t index = 0; index < HTTP_TICKET_CAPACITY; ++index) {
        auto &slot = http_tickets[index];
        if (!slot.value[0] || now >= slot.expires_at_us) {
            target = index;
            break;
        }
        if (slot.expires_at_us < earliest_expiry) {
            earliest_expiry = slot.expires_at_us;
            target = index;
        }
    }
    auto &slot = http_tickets[target];
    std::memset(slot.value, 0, sizeof(slot.value));
    std::memcpy(slot.value, next_ticket, sizeof(slot.value));
    slot.expires_at_us = now + HTTP_TICKET_LIFETIME_US;
    xSemaphoreGive(job_mutex);
    cJSON *response = cJSON_CreateObject();
    if (!response || !cJSON_AddBoolToObject(response, "ok", true) ||
        !add_string(response, "token", next_ticket) ||
        !cJSON_AddNumberToObject(response, "ttl", 600)) {
        cJSON_Delete(response);
        std::memset(next_ticket, 0, sizeof(next_ticket));
        return ESP_ERR_NO_MEM;
    }
    std::memset(next_ticket, 0, sizeof(next_ticket));
    return make_response(response, output, output_len);
}

bool valid_http_ticket(httpd_req_t *request) {
    char supplied[40]{};
    if (httpd_req_get_hdr_value_str(request, "X-MSP-Weather-Token", supplied, sizeof(supplied)) != ESP_OK ||
        std::strlen(supplied) != 32) {
        std::memset(supplied, 0, sizeof(supplied));
        return false;
    }
    const bool valid = http_ticket_is_active(supplied);
    std::memset(supplied, 0, sizeof(supplied));
    return valid;
}

void add_cors_headers(httpd_req_t *request) {
    qweather_service_add_cors_headers(request);
}

esp_err_t weather_http_options_handler(httpd_req_t *request) {
    add_cors_headers(request);
    return httpd_resp_send(request, nullptr, 0);
}

esp_err_t weather_http_handler(httpd_req_t *request) {
    add_cors_headers(request);
    if (!valid_http_ticket(request)) return httpd_resp_send_err(request, HTTPD_403_FORBIDDEN, "Weather ticket required or expired");
    if (request->content_len <= 0 || request->content_len > 512) return httpd_resp_send_err(request, HTTPD_413_CONTENT_TOO_LARGE, "Request too large");
    uint8_t input[513]{};
    size_t received = 0;
    while (received < static_cast<size_t>(request->content_len)) {
        const int count = httpd_req_recv(request, reinterpret_cast<char *>(input) + received,
            static_cast<size_t>(request->content_len) - received);
        if (count <= 0) return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST, "Incomplete request");
        received += static_cast<size_t>(count);
    }
    uint8_t *output = nullptr;
    ssize_t output_len = 0;
    const esp_err_t result = process_geo_request(input, static_cast<ssize_t>(received), &output, &output_len);
    std::memset(input, 0, sizeof(input));
    if (result != ESP_OK || !output) {
        std::free(output);
        return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST, "Invalid weather request");
    }
    httpd_resp_set_type(request, "application/json; charset=utf-8");
    const esp_err_t sent = httpd_resp_send(request, reinterpret_cast<const char *>(output), output_len);
    std::free(output);
    return sent;
}

bool add_weather_snapshot(cJSON *array, const WeatherComponentView &view) {
    cJSON *item = cJSON_CreateObject();
    cJSON *forecast = cJSON_CreateArray();
    bool ok = item && forecast &&
        add_string(item, "id", view.config.id) &&
        add_string(item, "city", view.config.city) &&
        add_string(item, "temperatureUnit", view.config.temperature_unit == WeatherTemperatureUnit::Fahrenheit ? "f" : "c") &&
        cJSON_AddBoolToObject(item, "hasData", view.hasData) &&
        cJSON_AddBoolToObject(item, "refreshing", view.refreshing) &&
        cJSON_AddBoolToObject(item, "stale", view.meta.stale) &&
        cJSON_AddNumberToObject(item, "dataRevision", view.meta.sequence) &&
        add_string(item, "lastError", view.lastError) &&
        cJSON_AddNumberToObject(item, "fetchedAtUtc", view.hasData && view.data.fetchedAtUtc > 0
            ? static_cast<double>(view.data.fetchedAtUtc) : 0.0) &&
        add_string(item, "temperature", view.data.temperature) &&
        add_string(item, "condition", view.data.condition) &&
        add_string(item, "icon", view.data.icon) &&
        add_string(item, "humidity", view.data.humidity) &&
        add_string(item, "windScale", view.data.windScale) &&
        add_string(item, "aqi", view.data.aqi) &&
        add_string(item, "aqiCategory", view.data.aqiCategory) &&
        add_string(item, "aqiStandard", view.data.aqiStandard);
    const size_t count = std::min<size_t>(view.data.forecastCount, WEATHER_DISPLAY_HOURS);
    for (size_t index = 0; ok && index < count; ++index) {
        cJSON *hour = cJSON_CreateObject();
        ok = hour && add_string(hour, "time", view.data.forecast[index].time) &&
            add_string(hour, "temperature", view.data.forecast[index].temperature) &&
            add_string(hour, "icon", view.data.forecast[index].icon) &&
            cJSON_AddItemToArray(forecast, hour);
        if (!ok && hour) cJSON_Delete(hour);
    }
    if (ok) ok = cJSON_AddItemToObject(item, "forecast", forecast);
    if (!ok) {
        if (item) cJSON_Delete(item);
        if (forecast) cJSON_Delete(forecast);
        return false;
    }
    if (!cJSON_AddItemToArray(array, item)) {
        cJSON_Delete(item);
        return false;
    }
    return true;
}

esp_err_t weather_snapshot_http_handler(httpd_req_t *request) {
    add_cors_headers(request);
    if (!valid_http_ticket(request))
        return httpd_resp_send_err(request, HTTPD_403_FORBIDDEN, "Weather ticket required or expired");

    auto *views = static_cast<WeatherComponentView *>(heap_caps_malloc(
        WEATHER_MAX_INSTANCES * sizeof(WeatherComponentView), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (!views) return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR, "Weather snapshot unavailable");
    for (size_t index = 0; index < WEATHER_MAX_INSTANCES; ++index)
        new (&views[index]) WeatherComponentView{};
    size_t count = 0;
    const esp_err_t copied = weather_component_copy_views(views, WEATHER_MAX_INSTANCES, count);
    if (copied != ESP_OK) {
        heap_caps_free(views);
        return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR, "Weather snapshot unavailable");
    }

    cJSON *response = cJSON_CreateObject();
    cJSON *weather = cJSON_CreateArray();
    bool ok = response && weather && cJSON_AddBoolToObject(response, "ok", true);
    for (size_t index = 0; ok && index < count; ++index)
        ok = add_weather_snapshot(weather, views[index]);
    heap_caps_free(views);
    if (ok) ok = cJSON_AddItemToObject(response, "weather", weather);
    if (!ok) {
        cJSON_Delete(response);
        cJSON_Delete(weather);
        return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR, "Weather snapshot unavailable");
    }

    char *serialized = cJSON_PrintUnformatted(response);
    cJSON_Delete(response);
    if (!serialized) return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR, "Weather snapshot unavailable");
    const size_t length = std::strlen(serialized);
    constexpr size_t MAX_WEATHER_SNAPSHOT_BYTES = 24576;
    if (length > MAX_WEATHER_SNAPSHOT_BYTES) {
        cJSON_free(serialized);
        return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR, "Weather snapshot too large");
    }
    httpd_resp_set_type(request, "application/json; charset=utf-8");
    const esp_err_t sent = httpd_resp_send(request, serialized, static_cast<ssize_t>(length));
    cJSON_free(serialized);
    return sent;
}

bool add_clock_snapshot(cJSON *array, const ClockDateComponentView &view) {
    cJSON *item = cJSON_CreateObject();
    const bool ok = item && add_string(item, "id", view.config.id) &&
        add_string(item, "timeZone", view.config.time_zone) &&
        cJSON_AddNumberToObject(item, "language", static_cast<int>(view.config.language)) &&
        cJSON_AddBoolToObject(item, "hasData", view.meta.valid && view.data.valid) &&
        cJSON_AddBoolToObject(item, "stale", view.meta.stale) &&
        cJSON_AddNumberToObject(item, "dataRevision", view.meta.sequence) &&
        add_string(item, "time", view.data.time) && add_string(item, "date", view.data.date) &&
        cJSON_AddNumberToObject(item, "unixSeconds", static_cast<double>(view.data.unix_seconds)) &&
        cJSON_AddBoolToObject(item, "synchronized", view.data.synchronized);
    if (!ok || !cJSON_AddItemToArray(array, item)) {
        if (item) cJSON_Delete(item);
        return false;
    }
    return true;
}

bool add_printer_snapshot(cJSON *printers, const BambuPrinterView &view) {
    const auto &status = view.status;
    const auto &meta = view.metadata;
    cJSON *item = cJSON_CreateObject();
    if (!item) return false;
    bool ok = cJSON_AddStringToObject(item, "id", view.id) &&
        cJSON_AddStringToObject(item, "name", view.name) &&
        cJSON_AddBoolToObject(item, "configured", status.configured) &&
        cJSON_AddBoolToObject(item, "connected", status.connected) &&
        cJSON_AddBoolToObject(item, "hasData", meta.valid) &&
        cJSON_AddBoolToObject(item, "stale", meta.stale) &&
        cJSON_AddNumberToObject(item, "dataRevision", meta.sequence) &&
        cJSON_AddBoolToObject(item, "stateKnown", status.state_known) &&
        cJSON_AddBoolToObject(item, "running", status.state_known && status.running) &&
        cJSON_AddBoolToObject(item, "metricsKnown", status.metrics_known) &&
        cJSON_AddBoolToObject(item, "lastTerminalEventKnown", status.last_terminal_event_known) &&
        cJSON_AddNumberToObject(item, "lastTerminalEventAgeSeconds",
            status.last_terminal_event_known ? status.last_terminal_event_age_seconds : 0);
    if (status.metrics_known) {
        ok = ok && cJSON_AddNumberToObject(item, "percent", status.percent) &&
            cJSON_AddNumberToObject(item, "currentLayer", status.current_layer) &&
            cJSON_AddNumberToObject(item, "totalLayers", status.total_layers) &&
            cJSON_AddNumberToObject(item, "remainingMinutes", status.remaining_minutes);
    } else {
        ok = ok && cJSON_AddNullToObject(item, "percent") && cJSON_AddNullToObject(item, "currentLayer") &&
            cJSON_AddNullToObject(item, "totalLayers") && cJSON_AddNullToObject(item, "remainingMinutes");
    }
    if (status.metrics_known && status.bed_temperature_known)
        ok = ok && cJSON_AddNumberToObject(item, "bedTemperatureC",
            static_cast<double>(status.bed_temperature_deci_c) / 10.0);
    else ok = ok && cJSON_AddNullToObject(item, "bedTemperatureC");
    if (ok) ok = cJSON_AddItemToArray(printers, item);
    if (!ok) {
        cJSON_Delete(item);
        return false;
    }
    return true;
}

bool add_countdown_snapshot(cJSON *array,const CountdownComponentView &view){
    const auto &config=view.config;
    const auto &data=view.data;
    cJSON *item=cJSON_CreateObject();
    if(!item)return false;
    const bool ok=add_string(item,"id",config.id)&&add_string(item,"name",config.name)&&
        add_string(item,"date",config.date)&&add_string(item,"startDate",config.start_date)&&
        cJSON_AddBoolToObject(item,"repeat",config.repeat)&&
        add_string(item,"mode",config.count_up?"up":"down")&&add_string(item,"presetId",config.preset_id)&&
        add_string(item,"icon",config.icon_id)&&cJSON_AddBoolToObject(item,"valid",view.meta.valid&&data.valid)&&
        cJSON_AddBoolToObject(item,"synchronized",data.synchronized)&&cJSON_AddBoolToObject(item,"reverse",data.reverse)&&
        cJSON_AddBoolToObject(item,"today",data.today)&&cJSON_AddBoolToObject(item,"cumulative",data.cumulative)&&
        cJSON_AddBoolToObject(item,"milestone",data.milestone)&&cJSON_AddNumberToObject(item,"days",data.days)&&
        cJSON_AddNumberToObject(item,"progressPercent",data.progress_percent)&&cJSON_AddNumberToObject(item,"years",data.years)&&
        cJSON_AddNumberToObject(item,"months",data.months)&&cJSON_AddNumberToObject(item,"daysRemainder",data.days_remainder)&&
        add_string(item,"todayDate",data.today_date)&&add_string(item,"dateLabel",data.date_label)&&
        add_string(item,"prefix",data.prefix)&&add_string(item,"number",data.number)&&add_string(item,"unit",data.unit)&&
        add_string(item,"side",data.side)&&add_string(item,"footerLeft",data.footer_left)&&add_string(item,"footerRight",data.footer_right)&&
        cJSON_AddBoolToObject(item,"stale",view.meta.stale)&&cJSON_AddNumberToObject(item,"dataRevision",view.meta.sequence);
    if(!ok||!cJSON_AddItemToArray(array,item)){cJSON_Delete(item);return false;}
    return true;
}

bool add_daily_quote_snapshot(cJSON *array, const DailyQuoteComponentView &view) {
    cJSON *item = cJSON_CreateObject();
    if (!item) return false;
    const char *mode = view.mode == DailyQuoteMode::Custom ? "custom" : "auto";
    const char *language = view.language == DailyQuoteLanguage::English ? "en" : "zh";
    const bool valid = view.meta.valid && view.data.valid;
    const bool ok = add_string(item, "id", view.id) &&
        cJSON_AddStringToObject(item, "mode", mode) &&
        cJSON_AddStringToObject(item, "language", language) &&
        cJSON_AddBoolToObject(item, "valid", valid) &&
        cJSON_AddBoolToObject(item, "synchronized", view.data.synchronized) &&
        cJSON_AddBoolToObject(item, "stale", view.meta.stale) &&
        add_string(item, "date", view.data.date) &&
        add_string(item, "text", view.data.text) &&
        add_string(item, "author", view.data.author) &&
        cJSON_AddNumberToObject(item, "catalogIndex", view.data.catalog_index) &&
        cJSON_AddNumberToObject(item, "dataRevision", view.meta.sequence);
    if (!ok || !cJSON_AddItemToArray(array, item)) {
        cJSON_Delete(item);
        return false;
    }
    return true;
}

bool add_agenda_snapshot(cJSON *array, const AgendaTodayComponentView &view) {
    const AgendaTodaySnapshot &data = view.data;
    cJSON *item = cJSON_CreateObject();
    if (!item) return false;
    bool ok = add_string(item, "id", view.id) &&
        cJSON_AddStringToObject(item, "status", view.meta.valid && data.valid ? "ready" : "waiting") &&
        cJSON_AddStringToObject(item, "source", view.settings.source == AgendaSourceMode::Todoist ? "todoist" :
            view.settings.source == AgendaSourceMode::Dida365 ? "dida365" : "manual_http") &&
        cJSON_AddBoolToObject(item, "privacy", view.settings.privacy) &&
        cJSON_AddStringToObject(item, "language", view.settings.language == AgendaLanguage::English ? "en" :
            view.settings.language == AgendaLanguage::Chinese ? "zh" : "default") &&
        cJSON_AddBoolToObject(item, "synchronized", data.synchronized) &&
        cJSON_AddBoolToObject(item, "stale", view.meta.stale || data.stale) &&
        cJSON_AddBoolToObject(item, "truncated", data.truncated) &&
        add_string(item, "lastError", view.meta.error) &&
        cJSON_AddNumberToObject(item, "dataRevision", data.revision) && add_string(item, "date", data.date) &&
        cJSON_AddNumberToObject(item, "totalCount", data.total_count) &&
        cJSON_AddNumberToObject(item, "completedCount", data.completed_count) &&
        cJSON_AddNumberToObject(item, "pendingCount", data.pending_count) &&
        cJSON_AddNumberToObject(item, "overdueCount", data.overdue_count);
    cJSON *tasks = ok ? cJSON_AddArrayToObject(item, "items") : nullptr;
    if (!tasks) ok = false;
    for (size_t index = 0; ok && index < data.item_count; ++index) {
        const AgendaSnapshotItem &task = data.items[index];
        cJSON *entry = cJSON_CreateObject();
        if (!entry) { ok = false; break; }
        ok = add_string(entry, "id", task.id) && add_string(entry, "title", task.title) &&
            add_string(entry, "dueDate", task.due_date) && add_string(entry, "dueTime", task.due_time) &&
            cJSON_AddBoolToObject(entry, "completed", task.completed != 0) &&
            cJSON_AddBoolToObject(entry, "overdue", task.overdue != 0) &&
            cJSON_AddStringToObject(entry, "priority", task.highest_priority ? "high" : "normal") &&
            cJSON_AddNumberToObject(entry, "completedAtUtc", static_cast<double>(task.completed_at_utc));
        if (!ok || !cJSON_AddItemToArray(tasks, entry)) {
            cJSON_Delete(entry);
            ok = false;
        }
    }
    if (!ok || !cJSON_AddItemToArray(array, item)) {
        cJSON_Delete(item);
        return false;
    }
    return true;
}

bool add_gmail_snapshot(cJSON *array, const GmailUnreadComponentView &view) {
    cJSON *item = cJSON_CreateObject();
    if (!item) return false;
    const bool valid = view.meta.valid;
    const bool ok = add_string(item, "id", view.id) &&
        cJSON_AddStringToObject(item, "status", valid ? "ready" : "waiting") &&
        cJSON_AddBoolToObject(item, "stale", view.meta.stale) &&
        add_string(item, "lastError", view.meta.error) &&
        cJSON_AddNumberToObject(item, "fetchedAtUtc", static_cast<double>(view.data.fetched_at_utc)) &&
        (valid ? cJSON_AddNumberToObject(item, "unreadCount", view.data.unread_count) != nullptr
               : cJSON_AddNullToObject(item, "unreadCount") != nullptr);
    if (!ok || !cJSON_AddItemToArray(array, item)) {
        cJSON_Delete(item);
        return false;
    }
    return true;
}

struct LunarAlmanacSnapshotView {
    const char *status = "clock-unsynchronized";
    bool synchronized = false;
    bool available = false;
    int64_t unix_seconds = 0;
    char solar_date[11]{};
    int lunar_month = 0;
    int lunar_day = 0;
    lunar_almanac_data::TextView year_gan_zhi{};
    lunar_almanac_data::TextView zodiac{};
    lunar_almanac_data::TextView month_gan_zhi{};
    lunar_almanac_data::TextView day_gan_zhi{};
    lunar_almanac_data::DeityView day_deity{};
    lunar_almanac_data::TokenListView festivals{};
    lunar_almanac_data::TokenListView solar_terms{};
    lunar_almanac_data::TokenListView yi{};
    lunar_almanac_data::TokenListView ji{};
    lunar_almanac_data::DeityView hours[12]{};
};

void capture_lunar_almanac_snapshot(LunarAlmanacSnapshotView &out) {
    using namespace lunar_almanac_data;
    time_t utc = 0;
    int32_t microseconds = 0;
    if (!time_service_is_synchronized() || !time_service_get_utc(utc, microseconds)) return;
    out.synchronized = true;
    out.unix_seconds = static_cast<int64_t>(utc);
    struct tm local{};
    if (time_service_to_local(utc, "Asia/Shanghai", local) != ESP_OK) {
        out.status = "clock-unavailable";
        return;
    }
    if (std::snprintf(out.solar_date, sizeof(out.solar_date), "%04d-%02d-%02d",
                      local.tm_year + 1900, local.tm_mon + 1, local.tm_mday) != 10) {
        out.status = "clock-unavailable";
        out.solar_date[0] = '\0';
        return;
    }

    DayView day{};
    const esp_err_t lookup_result = lookup(local.tm_year + 1900, local.tm_mon + 1, local.tm_mday, day);
    if (lookup_result == ESP_ERR_NOT_SUPPORTED) {
        out.status = "out-of-range";
        return;
    }
    if (lookup_result != ESP_OK || token(day.year_gan_zhi_token, out.year_gan_zhi) != ESP_OK ||
        year_zodiac(day, out.zodiac) != ESP_OK || token(day.month_gan_zhi_token, out.month_gan_zhi) != ESP_OK ||
        token(day.day_gan_zhi_token, out.day_gan_zhi) != ESP_OK || day_deity(day, out.day_deity) != ESP_OK) {
        out.status = "table-error";
        return;
    }
    for (uint8_t index = 0; index < 12; ++index) {
        if (hour_deity(day, index, out.hours[index]) != ESP_OK) {
            out.status = "table-error";
            return;
        }
    }
    out.status = "ready";
    out.available = true;
    out.lunar_month = day.lunar_month;
    out.lunar_day = day.lunar_day;
    out.festivals = day.festivals;
    out.solar_terms = day.solar_terms;
    out.yi = day.yi;
    out.ji = day.ji;
}

bool add_lunar_text(cJSON *object, const char *key, lunar_almanac_data::TextView text) {
    constexpr size_t MAX_ALMANAC_TEXT_BYTES = 64;
    if (!object || !text.data || text.size > MAX_ALMANAC_TEXT_BYTES) return false;
    char value[MAX_ALMANAC_TEXT_BYTES + 1]{};
    std::memcpy(value, text.data, text.size);
    value[text.size] = '\0';
    return cJSON_AddStringToObject(object, key, value) != nullptr;
}

bool add_lunar_text_array(cJSON *object, const char *key, const lunar_almanac_data::TokenListView &list) {
    // The bundled 2026-2050 almanac contains up to 31 Yi tokens in one day.
    constexpr uint8_t MAX_ALMANAC_LIST_ITEMS = 32;
    if (!object || list.count > MAX_ALMANAC_LIST_ITEMS) return false;
    cJSON *array = cJSON_CreateArray();
    if (!array) return false;
    bool ok = true;
    for (uint8_t index = 0; ok && index < list.count; ++index) {
        lunar_almanac_data::TextView text{};
        if (lunar_almanac_data::list_token(list, index, text) != ESP_OK || text.size > 64) {
            ok = false;
            break;
        }
        char value[65]{};
        std::memcpy(value, text.data, text.size);
        value[text.size] = '\0';
        cJSON *entry = cJSON_CreateString(value);
        ok = entry && cJSON_AddItemToArray(array, entry);
        if (!ok && entry) cJSON_Delete(entry);
    }
    if (ok && cJSON_AddItemToObject(object, key, array)) return true;
    cJSON_Delete(array);
    return false;
}

bool add_lunar_deity(cJSON *object, const char *key, const lunar_almanac_data::DeityView &deity) {
    cJSON *entry = cJSON_CreateObject();
    if (!entry) return false;
    const bool ok = add_lunar_text(entry, "name", deity.name) &&
        add_lunar_text(entry, "category", deity.category) && add_lunar_text(entry, "luck", deity.luck);
    if (ok && cJSON_AddItemToObject(object, key, entry)) return true;
    cJSON_Delete(entry);
    return false;
}

bool add_lunar_hour_array(cJSON *object, const LunarAlmanacSnapshotView &view) {
    static constexpr const char *BRANCHES[] = {"子", "丑", "寅", "卯", "辰", "巳", "午", "未", "申", "酉", "戌", "亥"};
    cJSON *hours = cJSON_CreateArray();
    if (!hours) return false;
    bool ok = true;
    for (uint8_t index = 0; ok && view.available && index < 12; ++index) {
        cJSON *hour = cJSON_CreateObject();
        ok = hour && cJSON_AddStringToObject(hour, "branch", BRANCHES[index]) &&
            add_lunar_text(hour, "deity", view.hours[index].name) &&
            add_lunar_text(hour, "category", view.hours[index].category) &&
            add_lunar_text(hour, "luck", view.hours[index].luck) && cJSON_AddItemToArray(hours, hour);
        if (!ok && hour) cJSON_Delete(hour);
    }
    if (ok && cJSON_AddItemToObject(object, "hours", hours)) return true;
    cJSON_Delete(hours);
    return false;
}

bool add_lunar_almanac_snapshot(cJSON *array, const LunarAlmanacSnapshotView &view) {
    cJSON *item = cJSON_CreateObject();
    if (!item) return false;
    bool ok = cJSON_AddStringToObject(item, "status", view.status) &&
        cJSON_AddBoolToObject(item, "synchronized", view.synchronized) &&
        cJSON_AddBoolToObject(item, "available", view.available) &&
        cJSON_AddNumberToObject(item, "unixSeconds", static_cast<double>(view.unix_seconds)) &&
        cJSON_AddStringToObject(item, "solarDate", view.solar_date) &&
        cJSON_AddNumberToObject(item, "lunarMonth", view.lunar_month) &&
        cJSON_AddNumberToObject(item, "lunarDay", view.lunar_day);
    if (ok && view.available) {
        ok = add_lunar_text(item, "yearGanZhi", view.year_gan_zhi) &&
            add_lunar_text(item, "zodiac", view.zodiac) &&
            add_lunar_text(item, "monthGanZhi", view.month_gan_zhi) &&
            add_lunar_text(item, "dayGanZhi", view.day_gan_zhi) &&
            add_lunar_deity(item, "dayDeity", view.day_deity) &&
            add_lunar_text_array(item, "festivals", view.festivals) &&
            add_lunar_text_array(item, "solarTerms", view.solar_terms) &&
            add_lunar_text_array(item, "yi", view.yi) &&
            add_lunar_text_array(item, "ji", view.ji) && add_lunar_hour_array(item, view);
    } else if (ok) {
        cJSON *empty_day_deity = cJSON_AddObjectToObject(item, "dayDeity");
        ok = cJSON_AddStringToObject(item, "yearGanZhi", "") && cJSON_AddStringToObject(item, "zodiac", "") &&
            cJSON_AddStringToObject(item, "monthGanZhi", "") && cJSON_AddStringToObject(item, "dayGanZhi", "") &&
            empty_day_deity && cJSON_AddStringToObject(empty_day_deity, "name", "") &&
            cJSON_AddStringToObject(empty_day_deity, "category", "") && cJSON_AddStringToObject(empty_day_deity, "luck", "") &&
            cJSON_AddArrayToObject(item, "festivals") &&
            cJSON_AddArrayToObject(item, "solarTerms") && cJSON_AddArrayToObject(item, "yi") &&
            cJSON_AddArrayToObject(item, "ji") && add_lunar_hour_array(item, view);
    }
    if (!ok || !cJSON_AddItemToArray(array, item)) {
        cJSON_Delete(item);
        return false;
    }
    return true;
}

constexpr size_t COMPONENT_ITEM_JSON_BYTES = 8192;
constexpr size_t COMPONENT_ITEM_JSON_OVERHEAD_BYTES = 2048;
static_assert(sizeof(WeatherComponentView) * 6 + COMPONENT_ITEM_JSON_OVERHEAD_BYTES < COMPONENT_ITEM_JSON_BYTES,
              "weather snapshot item exceeds the bounded JSON scratch");
static_assert(sizeof(ClockDateComponentView) * 6 + COMPONENT_ITEM_JSON_OVERHEAD_BYTES < COMPONENT_ITEM_JSON_BYTES,
              "clock snapshot item exceeds the bounded JSON scratch");
static_assert(sizeof(CountdownComponentView) * 6 + COMPONENT_ITEM_JSON_OVERHEAD_BYTES < COMPONENT_ITEM_JSON_BYTES,
              "countdown snapshot item exceeds the bounded JSON scratch");
static_assert(sizeof(DailyQuoteComponentView) * DAILY_QUOTE_MAX_INSTANCES +
              COMPONENT_ITEM_JSON_OVERHEAD_BYTES < COMPONENT_ITEM_JSON_BYTES,
              "daily quote snapshot item exceeds the bounded JSON scratch");
static_assert(sizeof(AgendaTodayComponentView) + COMPONENT_ITEM_JSON_OVERHEAD_BYTES < COMPONENT_ITEM_JSON_BYTES,
              "agenda snapshot item exceeds the bounded JSON scratch");
static_assert(sizeof(GmailUnreadComponentView) + COMPONENT_ITEM_JSON_OVERHEAD_BYTES < COMPONENT_ITEM_JSON_BYTES,
              "Gmail snapshot item exceeds the bounded JSON scratch");
static_assert(GMAIL_UNREAD_ID_MAX_BYTES + 155 <= 192,
              "Gmail snapshot JSON exceeded its 192-byte per-instance budget");
static_assert(sizeof(BambuPrinterView) * 6 + COMPONENT_ITEM_JSON_OVERHEAD_BYTES < COMPONENT_ITEM_JSON_BYTES,
              "printer snapshot item exceeds the bounded JSON scratch");

bool add_ai_snapshot(cJSON *array, const AiUsageView &view) {
    cJSON *item = cJSON_CreateObject();
    if (!item) return false;
    bool ok = cJSON_AddStringToObject(item, "id", view.id) &&
        cJSON_AddStringToObject(item, "provider", view.claude ? "claude" : "codex") &&
        cJSON_AddNumberToObject(item, "language", static_cast<unsigned>(view.language)) &&
        cJSON_AddBoolToObject(item, "hasData", view.has_data) &&
        cJSON_AddBoolToObject(item, "stale", view.stale) &&
        cJSON_AddStringToObject(item, "lastError", view.error) &&
        cJSON_AddNumberToObject(item, "fetchedAtUtc", static_cast<double>(view.data.fetched_at_utc));
    auto add_window = [&](const char *key, bool valid, float percent, int64_t at) {
        if (!valid) return cJSON_AddNullToObject(item, key) != nullptr;
        cJSON *window = cJSON_AddObjectToObject(item, key);
        return window && cJSON_AddNumberToObject(window, "used_percent", percent) &&
            (at > 0 ? cJSON_AddNumberToObject(window, "reset_at", static_cast<double>(at)) :
                cJSON_AddNullToObject(window, "reset_at"));
    };
    if (ok) ok = add_window("five_hour", view.data.has_five_hour, view.data.five_hour_used, view.data.five_hour_reset_at);
    if (ok) ok = add_window("seven_day", view.data.has_seven_day, view.data.seven_day_used, view.data.seven_day_reset_at);
    if (ok) ok = cJSON_AddItemToArray(array, item);
    if (!ok) cJSON_Delete(item);
    return ok;
}
static_assert(sizeof(AiUsageView) * 6 + COMPONENT_ITEM_JSON_OVERHEAD_BYTES < COMPONENT_ITEM_JSON_BYTES);

struct ComponentSnapshotScratch {
    WeatherComponentView *weather = nullptr;
    ClockDateComponentView *clock = nullptr;
    CountdownComponentView *countdown = nullptr;
    DailyQuoteComponentView *daily_quotes = nullptr;
    AgendaTodayComponentView *agenda = nullptr;
    BambuPrinterView *printers = nullptr;
    GmailUnreadComponentView *gmail = nullptr;
    AiUsageView *ai = nullptr;
    LunarAlmanacSnapshotView lunar_almanac{};
    char *json = nullptr;
    ~ComponentSnapshotScratch() {
        if (weather) heap_caps_free(weather);
        if (clock) heap_caps_free(clock);
        if (countdown) heap_caps_free(countdown);
        if (daily_quotes) heap_caps_free(daily_quotes);
        if (agenda) heap_caps_free(agenda);
        if (printers) heap_caps_free(printers);
        if (gmail) heap_caps_free(gmail);
        if (ai) heap_caps_free(ai);
        if (json) heap_caps_free(json);
    }
};

esp_err_t send_snapshot_chunk(httpd_req_t *request, const char *data, size_t length) {
    if (length == 0) return ESP_OK;
    return httpd_resp_send_chunk(request, data, static_cast<ssize_t>(length));
}

template <size_t Length>
esp_err_t send_snapshot_literal(httpd_req_t *request, const char (&literal)[Length]) {
    return send_snapshot_chunk(request, literal, Length - 1);
}

template <typename View>
View *allocate_snapshot_views(size_t count) {
    if (count == 0 || count > std::numeric_limits<size_t>::max() / sizeof(View)) return nullptr;
    auto *views = static_cast<View *>(heap_caps_malloc(
        sizeof(View) * count, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (!views) return nullptr;
    for (size_t index = 0; index < count; ++index) new (&views[index]) View{};
    return views;
}

template <typename View, bool (*AppendView)(cJSON *, const View &)>
esp_err_t send_snapshot_array_items(httpd_req_t *request, const View *views, size_t count,
                                    char *json_buffer) {
    for (size_t index = 0; index < count; ++index) {
        cJSON *single_item = cJSON_CreateArray();
        if (!single_item) return ESP_ERR_NO_MEM;
        const bool added = AppendView(single_item, views[index]);
        const bool serialized = added && cJSON_PrintPreallocated(
            single_item, json_buffer, static_cast<int>(COMPONENT_ITEM_JSON_BYTES), false);
        cJSON_Delete(single_item);
        if (!serialized) return added ? ESP_ERR_INVALID_SIZE : ESP_ERR_NO_MEM;

        const size_t length = std::strlen(json_buffer);
        if (length < 2 || json_buffer[0] != '[' || json_buffer[length - 1] != ']')
            return ESP_ERR_INVALID_RESPONSE;
        if (index != 0) {
            const esp_err_t comma_result = send_snapshot_chunk(request, ",", 1);
            if (comma_result != ESP_OK) return comma_result;
        }
        const esp_err_t item_result = send_snapshot_chunk(request, json_buffer + 1, length - 2);
        if (item_result != ESP_OK) return item_result;
    }
    return ESP_OK;
}

template <typename View, bool (*AppendView)(cJSON *, const View &)>
esp_err_t serialize_snapshot_object(const View &view, char *json_buffer, size_t &serialized_length) {
    serialized_length = 0;
    cJSON *single_item = cJSON_CreateArray();
    if (!single_item) return ESP_ERR_NO_MEM;
    const bool added = AppendView(single_item, view);
    const bool serialized = added && cJSON_PrintPreallocated(
        single_item, json_buffer, static_cast<int>(COMPONENT_ITEM_JSON_BYTES), false);
    cJSON_Delete(single_item);
    if (!serialized) return added ? ESP_ERR_INVALID_SIZE : ESP_ERR_NO_MEM;

    const size_t length = std::strlen(json_buffer);
    if (length < 2 || json_buffer[0] != '[' || json_buffer[length - 1] != ']')
        return ESP_ERR_INVALID_RESPONSE;
    serialized_length = length - 2;
    return ESP_OK;
}

template <typename View, bool (*AppendView)(cJSON *, const View &)>
esp_err_t send_snapshot_object(httpd_req_t *request, const View &view, char *json_buffer) {
    size_t serialized_length = 0;
    const esp_err_t result = serialize_snapshot_object<View, AppendView>(view, json_buffer, serialized_length);
    if (result != ESP_OK) return result;
    return send_snapshot_chunk(request, json_buffer + 1, serialized_length);
}

esp_err_t component_snapshot_http_handler(httpd_req_t *request) {
    add_cors_headers(request);
    const bool ticket_valid = valid_http_ticket(request);
    if (!ticket_valid)
        return httpd_resp_send_err(request, HTTPD_403_FORBIDDEN, "Component ticket required or expired");

    ComponentSnapshotScratch scratch{};
    size_t weather_count = 0, clock_count = 0, countdown_count = 0, printer_count = 0, gmail_count = 0;
    size_t daily_quote_count = 0, agenda_count = 0;
    bool daily_quote_error = daily_quote_component_copy_views(nullptr, 0, daily_quote_count) != ESP_OK ||
        daily_quote_count > DAILY_QUOTE_MAX_INSTANCES;
    if (daily_quote_error) daily_quote_count = 0;
    bool agenda_error = agenda_today_component_copy_views(nullptr, 0, agenda_count) != ESP_OK || agenda_count > 1;
    if (agenda_error) agenda_count = 0;
    bool gmail_error = gmail_unread_component_copy_views(nullptr, 0, gmail_count) != ESP_OK || gmail_count > 1;
    if (gmail_error) gmail_count = 0;
    esp_err_t result = weather_component_copy_views(nullptr, 0, weather_count);
    if (result == ESP_OK) {
        result = clock_date_component_copy_views(nullptr, 0, clock_count);
    }
    if (result == ESP_OK) {
        result = countdown_component_copy_views(nullptr, 0, countdown_count);
    }
    if (result == ESP_OK) {
        result = bambu_service_copy_views(nullptr, 0, printer_count);
    }
    if (result != ESP_OK || weather_count > WEATHER_MAX_INSTANCES ||
        clock_count > CLOCK_DATE_MAX_INSTANCES || countdown_count > COUNTDOWN_MAX_INSTANCES ||
        printer_count > BAMBU_MAX_PRINTERS)
        return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR, "Component snapshot unavailable");

    scratch.weather = allocate_snapshot_views<WeatherComponentView>(weather_count);
    scratch.clock = allocate_snapshot_views<ClockDateComponentView>(clock_count);
    scratch.countdown = allocate_snapshot_views<CountdownComponentView>(countdown_count);
    scratch.printers = allocate_snapshot_views<BambuPrinterView>(printer_count);
    if (gmail_count) {
        scratch.gmail = allocate_snapshot_views<GmailUnreadComponentView>(gmail_count);
        if (!scratch.gmail) { gmail_error = true; gmail_count = 0; }
    }
    if (daily_quote_count) {
        scratch.daily_quotes = allocate_snapshot_views<DailyQuoteComponentView>(daily_quote_count);
        if (!scratch.daily_quotes) {
            daily_quote_error = true;
            daily_quote_count = 0;
        }
    }
    if (agenda_count) {
        scratch.agenda = allocate_snapshot_views<AgendaTodayComponentView>(agenda_count);
        if (!scratch.agenda) {
            agenda_error = true;
            agenda_count = 0;
        }
    }
    if (gmail_count) {
        size_t copied_gmail = 0;
        const esp_err_t gmail_result = gmail_unread_component_copy_views(
            scratch.gmail, gmail_count, copied_gmail);
        if (gmail_result != ESP_OK || copied_gmail != gmail_count) {
            gmail_error = true;
            heap_caps_free(scratch.gmail);
            scratch.gmail = nullptr;
            gmail_count = 0;
        }
    }
    scratch.json = static_cast<char *>(heap_caps_malloc(
        COMPONENT_ITEM_JSON_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    const bool allocation_ok = !((weather_count && !scratch.weather) || (clock_count && !scratch.clock) ||
        (countdown_count && !scratch.countdown) || (printer_count && !scratch.printers) || !scratch.json);
    if (!allocation_ok) {
        return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR, "Component snapshot unavailable");
    }

    size_t ai_count = 0;
    bool ai_error = ai_usage_component_copy_views(nullptr, 0, ai_count) != ESP_OK || ai_count > AI_USAGE_MAX_INSTANCES;
    if (!ai_error && ai_count) {
        scratch.ai = allocate_snapshot_views<AiUsageView>(ai_count);
        size_t copied_ai = 0;
        ai_error = !scratch.ai || ai_usage_component_copy_views(scratch.ai, ai_count, copied_ai) != ESP_OK || copied_ai != ai_count;
    }
    if (ai_error) ai_count = 0; // Optional adapter failures must not hide weather or printers.
    size_t copied_count = 0;
    result = weather_component_copy_views(scratch.weather, weather_count, copied_count);
    if (result == ESP_OK && copied_count != weather_count) result = ESP_ERR_INVALID_SIZE;
    if (result == ESP_OK) {
        result = clock_date_component_copy_views(scratch.clock, clock_count, copied_count);
        if (result == ESP_OK && copied_count != clock_count) result = ESP_ERR_INVALID_SIZE;
    }
    if (result == ESP_OK) {
        result = countdown_component_copy_views(scratch.countdown, countdown_count, copied_count);
        if (result == ESP_OK && copied_count != countdown_count) result = ESP_ERR_INVALID_SIZE;
    }
    if (result == ESP_OK) {
        result = bambu_service_copy_views(scratch.printers, printer_count, copied_count);
        if (result == ESP_OK && copied_count != printer_count) result = ESP_ERR_INVALID_SIZE;
    }
    if (daily_quote_count) {
        size_t copied_quotes = 0;
        const esp_err_t quote_result = daily_quote_component_copy_views(
            scratch.daily_quotes, daily_quote_count, copied_quotes);
        if (quote_result != ESP_OK || copied_quotes != daily_quote_count) {
            daily_quote_error = true;
            heap_caps_free(scratch.daily_quotes);
            scratch.daily_quotes = nullptr;
            daily_quote_count = 0;
        }
    }
    if (agenda_count) {
        size_t copied_agenda = 0;
        const esp_err_t agenda_result = agenda_today_component_copy_views(
            scratch.agenda, agenda_count, copied_agenda);
        if (agenda_result != ESP_OK || copied_agenda != agenda_count) {
            agenda_error = true;
            heap_caps_free(scratch.agenda);
            scratch.agenda = nullptr;
            agenda_count = 0;
        }
    }
    if (result != ESP_OK)
        return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR, "Component snapshot unavailable");

    bool lunar_almanac_configured = false;
    auto *configured_layout = static_cast<dashboard_layout::Snapshot *>(heap_caps_malloc(
        sizeof(dashboard_layout::Snapshot), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (configured_layout) {
        uint32_t layout_revision = 0;
        if (component_config::copy_layout(*configured_layout, layout_revision) == ESP_OK) {
            for (size_t index = 0; index < configured_layout->count; ++index) {
                const auto &entry = configured_layout->items[index];
                if (std::strcmp(entry.kind, "lunar_almanac") == 0) {
                    lunar_almanac_configured = true;
                    break;
                }
            }
        }
        std::memset(configured_layout, 0, sizeof(*configured_layout));
        heap_caps_free(configured_layout);
    }
    if (lunar_almanac_configured) capture_lunar_almanac_snapshot(scratch.lunar_almanac);

    httpd_resp_set_type(request, "application/json; charset=utf-8");
    result = send_snapshot_literal(request, "{\"ok\":true,\"weather\":[");
    if (result != ESP_OK) return result;
    result = send_snapshot_array_items<WeatherComponentView, add_weather_snapshot>(
        request, scratch.weather, weather_count, scratch.json);
    if (result != ESP_OK) return result;
    result = send_snapshot_literal(request, "],\"clock\":[");
    if (result != ESP_OK) return result;

    result = send_snapshot_array_items<ClockDateComponentView, add_clock_snapshot>(
        request, scratch.clock, clock_count, scratch.json);
    if (result != ESP_OK) return result;
    result = send_snapshot_literal(request, "],\"countdown\":[");
    if (result != ESP_OK) return result;

    result = send_snapshot_array_items<CountdownComponentView, add_countdown_snapshot>(
        request, scratch.countdown, countdown_count, scratch.json);
    if (result != ESP_OK) return result;
    result = send_snapshot_literal(request, "],\"printers\":[");
    if (result != ESP_OK) return result;

    result = send_snapshot_array_items<BambuPrinterView, add_printer_snapshot>(
        request, scratch.printers, printer_count, scratch.json);
    if (result != ESP_OK) return result;
    result = send_snapshot_literal(request, "],\"printer\":");
    if (result != ESP_OK) return result;

    // Keep the old single-printer key for already deployed 0.5.46 pages.
    BambuPrinterView empty_printer{};
    std::strcpy(empty_printer.id, "none");
    const BambuPrinterView &legacy_printer = printer_count ? scratch.printers[0] : empty_printer;
    result = send_snapshot_object<BambuPrinterView, add_printer_snapshot>(
        request, legacy_printer, scratch.json);
    if (result != ESP_OK) return result;
    result = send_snapshot_literal(request, ",\"aiUsage\":[");
    if (result != ESP_OK) return result;
    result = send_snapshot_array_items<AiUsageView, add_ai_snapshot>(request, scratch.ai, ai_count, scratch.json);
    if (result != ESP_OK) return result;
    result = ai_error ? send_snapshot_literal(request, "],\"aiUsageError\":true") : send_snapshot_literal(request, "]");
    if (result != ESP_OK) return result;
    result = send_snapshot_literal(request, ",\"dailyQuotes\":[");
    if (result != ESP_OK) return result;
    result = send_snapshot_array_items<DailyQuoteComponentView, add_daily_quote_snapshot>(
        request, scratch.daily_quotes, daily_quote_count, scratch.json);
    if (result != ESP_OK) return result;
    result = daily_quote_error
        ? send_snapshot_literal(request, "],\"dailyQuoteError\":true")
        : send_snapshot_literal(request, "]");
    if (result != ESP_OK) return result;
    result = send_snapshot_literal(request, ",\"agenda\":[");
    if (result != ESP_OK) return result;
    result = send_snapshot_array_items<AgendaTodayComponentView, add_agenda_snapshot>(
        request, scratch.agenda, agenda_count, scratch.json);
    if (result != ESP_OK) return result;
    result = agenda_error ? send_snapshot_literal(request, "],\"agendaError\":true")
                          : send_snapshot_literal(request, "]");
    if (result != ESP_OK) return result;
    result = send_snapshot_literal(request, ",\"gmail\":[");
    if (result != ESP_OK) return result;
    result = send_snapshot_array_items<GmailUnreadComponentView, add_gmail_snapshot>(
        request, scratch.gmail, gmail_count, scratch.json);
    if (result != ESP_OK) return result;
    result = gmail_error ? send_snapshot_literal(request, "],\"gmailError\":true")
                         : send_snapshot_literal(request, "]");
    if (result != ESP_OK) return result;
    if (lunar_almanac_configured) {
        size_t lunar_json_length = 0;
        result = serialize_snapshot_object<LunarAlmanacSnapshotView, add_lunar_almanac_snapshot>(
            scratch.lunar_almanac, scratch.json, lunar_json_length);
        if (result == ESP_OK) {
            result = send_snapshot_literal(request, ",\"lunarAlmanac\":");
            if (result == ESP_OK)
                result = send_snapshot_chunk(request, scratch.json + 1, lunar_json_length);
            if (result != ESP_OK) return result;
        } else {
            ESP_LOGW(TAG, "Component snapshot omitted lunar almanac after serialization failure: %s",
                     esp_err_to_name(result));
            result = send_snapshot_literal(request, ",\"lunarAlmanacError\":true");
            if (result != ESP_OK) return result;
        }
    }
    result = send_snapshot_literal(request, "}");
    if (result != ESP_OK) return result;
    result = httpd_resp_send_chunk(request, nullptr, 0);
    return result;
}
}  // namespace

bool qweather_service_validate_http_ticket(httpd_req_t *request) {
    return request && valid_http_ticket(request);
}

bool qweather_service_http_ticket_is_active(const char *ticket) {
    return http_ticket_is_active(ticket);
}

void qweather_service_add_cors_headers(httpd_req_t *request, bool include_ai_usage_headers) {
    if (!request) return;
    httpd_resp_set_hdr(request, "Access-Control-Allow-Origin", "*");
    httpd_resp_set_hdr(request, "Access-Control-Allow-Methods", "GET, POST, OPTIONS");
    httpd_resp_set_hdr(request, "Access-Control-Allow-Headers",
        include_ai_usage_headers ? AI_USAGE_CORS_ALLOWED_HEADERS : WEATHER_CORS_ALLOWED_HEADERS);
    httpd_resp_set_hdr(request, "Access-Control-Allow-Private-Network", "true");
    httpd_resp_set_hdr(request, "Cache-Control", "no-store");
}

void qweather_service_add_component_config_cors_headers(httpd_req_t *request) {
    if (!request) return;
    qweather_service_add_cors_headers(request);
    httpd_resp_set_hdr(request, "Access-Control-Allow-Headers",
        "Content-Type, X-MSP-Weather-Token, X-MSP-Component-Config, "
        "X-MSP-Config-Operation, X-MSP-Device-IP, X-MSP-Device-ID");
}

esp_err_t qweather_service_init() {
    if (initialized) return ESP_OK;
    job_mutex = xSemaphoreCreateMutex();
    if (!job_mutex) return ESP_ERR_NO_MEM;
    const esp_err_t result = network::register_handler(network::JobKind::QWeatherCityLookup,
                                                        run_city_lookup, complete_city_lookup, nullptr);
    if (result != ESP_OK) return result;
    const esp_err_t weather_result = network::register_handler(network::JobKind::QWeatherWeatherRefresh,
                                                                 run_weather_refresh, complete_weather_refresh, nullptr);
    if (weather_result != ESP_OK) return weather_result;
    initialized = true;
    ESP_LOGI(TAG, "QWeather city lookup and weather refresh registered with the shared network scheduler");
    return ESP_OK;
}

esp_err_t qweather_service_submit_weather_refresh(uint8_t slot, uint32_t revision,
                                                  uint32_t job_id) {
    if (!initialized || slot >= WEATHER_MAX_INSTANCES || revision == 0 || job_id == 0)
        return ESP_ERR_INVALID_ARG;
    network::Job job{};
    job.id = job_id;
    job.kind = network::JobKind::QWeatherWeatherRefresh;
    job.priority = network::JobPriority::Background;
    job.maxAttempts = WEATHER_JOB_MAX_ATTEMPTS;
    job.requiresTimeSync = true;
    job.retryDelayMs = WEATHER_RETRY_DELAY_MS;
    job.deadlineUs = esp_timer_get_time() + WEATHER_JOB_TIMEOUT_US;
    const WeatherRefreshPayload payload{slot, {}, revision};
    job.payloadLength = static_cast<uint16_t>(sizeof(payload));
    std::memcpy(job.payload, &payload, sizeof(payload));
    return network::submit(job);
}

esp_err_t register_weather_auth_endpoint() {
    if (!initialized) return ESP_ERR_INVALID_STATE;
    return wifi_prov_mgr_endpoint_register("weather-auth", auth_handler, nullptr);
}

esp_err_t register_weather_http_handlers(httpd_handle_t server) {
    if (!initialized || !server) return ESP_ERR_INVALID_STATE;
    httpd_uri_t uri{};
    uri.uri = "/weather-geo";
    uri.method = HTTP_OPTIONS;
    uri.handler = weather_http_options_handler;
    esp_err_t result = httpd_register_uri_handler(server, &uri);
    if (result != ESP_OK) return result;
    uri = {};
    uri.uri = "/weather-geo";
    uri.method = HTTP_POST;
    uri.handler = weather_http_handler;
    result = httpd_register_uri_handler(server, &uri);
    if (result != ESP_OK) return result;
    uri = {};
    uri.uri = "/weather-data";
    uri.method = HTTP_OPTIONS;
    uri.handler = weather_http_options_handler;
    result = httpd_register_uri_handler(server, &uri);
    if (result != ESP_OK) return result;
    uri = {};
    uri.uri = "/weather-data";
    uri.method = HTTP_GET;
    uri.handler = weather_snapshot_http_handler;
    result = httpd_register_uri_handler(server, &uri);
    if (result != ESP_OK) return result;
    uri = {};
    uri.uri = "/component-data";
    uri.method = HTTP_OPTIONS;
    uri.handler = weather_http_options_handler;
    result = httpd_register_uri_handler(server, &uri);
    if (result != ESP_OK) return result;
    uri = {};
    uri.uri = "/component-data";
    uri.method = HTTP_GET;
    uri.handler = component_snapshot_http_handler;
    return httpd_register_uri_handler(server, &uri);
}

void qweather_service_revoke_http_ticket() {
    if (!job_mutex || xSemaphoreTake(job_mutex, GEO_TIMEOUT_TICKS) != pdTRUE) return;
    std::memset(http_tickets, 0, sizeof(http_tickets));
    xSemaphoreGive(job_mutex);
}
