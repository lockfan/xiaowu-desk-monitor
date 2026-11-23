#include "component_config_http.hpp"

#include "component_config_manager.hpp"
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "qweather_service.hpp"

#include <cstdio>

namespace {
constexpr char PATH[] = "/component-config";
StaticSemaphore_t request_mutex_storage;
SemaphoreHandle_t request_mutex = xSemaphoreCreateMutexStatic(&request_mutex_storage);

void secure_clear(void *memory, size_t size) {
    volatile uint8_t *bytes = static_cast<volatile uint8_t *>(memory);
    while (size--) *bytes++ = 0;
}

const char *http_status_for(esp_err_t result) {
    switch (result) {
        case ESP_ERR_INVALID_ARG: return "400 Bad Request";
        case ESP_ERR_INVALID_SIZE: return "413 Payload Too Large";
        case ESP_ERR_NOT_FOUND: return "404 Not Found";
        case ESP_ERR_INVALID_STATE: return "409 Conflict";
        case ESP_ERR_TIMEOUT:
        case ESP_ERR_NO_MEM: return "503 Service Unavailable";
        default: return "500 Internal Server Error";
    }
}

esp_err_t send_error(httpd_req_t *request, esp_err_t result, const char *message,
                     const char *status_override = nullptr) {
    qweather_service_add_component_config_cors_headers(request);
    httpd_resp_set_status(request, status_override ? status_override : http_status_for(result));
    httpd_resp_set_type(request, "application/json; charset=utf-8");
    char body[128]{};
    const int length = std::snprintf(body, sizeof(body), "{\"ok\":false,\"error\":\"%s\"}", message);
    if (length < 0 || static_cast<size_t>(length) >= sizeof(body))
        return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR, "component-config-error");
    return httpd_resp_send(request, body, length);
}

esp_err_t component_config_handler(httpd_req_t *request) {
    if (!request) return ESP_ERR_INVALID_ARG;
    if (request->method == HTTP_OPTIONS) {
        qweather_service_add_component_config_cors_headers(request);
        httpd_resp_set_status(request, "204 No Content");
        return httpd_resp_send(request, nullptr, 0);
    }
    if (request->method != HTTP_POST)
        return send_error(request, ESP_ERR_INVALID_ARG, "method-not-allowed", "405 Method Not Allowed");
    if (!qweather_service_validate_http_ticket(request))
        return send_error(request, ESP_ERR_INVALID_STATE, "device-ticket-required", "403 Forbidden");
    if (request->content_len == 0)
        return send_error(request, ESP_ERR_INVALID_ARG, "empty-request");
    if (request->content_len > component_config::MAX_REQUEST_BYTES)
        return send_error(request, ESP_ERR_INVALID_SIZE, "request-too-large");
    if (!request_mutex || xSemaphoreTake(request_mutex, 0) != pdTRUE)
        return send_error(request, ESP_ERR_TIMEOUT, "request-busy");

    char validated_owner_ticket[33]{};
    if (httpd_req_get_hdr_value_str(request, "X-MSP-Weather-Token",
                                    validated_owner_ticket, sizeof(validated_owner_ticket)) != ESP_OK ||
        std::strlen(validated_owner_ticket) != 32) {
        secure_clear(validated_owner_ticket, sizeof(validated_owner_ticket));
        xSemaphoreGive(request_mutex);
        return send_error(request, ESP_ERR_INVALID_STATE, "device-ticket-required", "403 Forbidden");
    }

    uint8_t *input = nullptr;
    uint8_t *output = nullptr;
    esp_err_t result = ESP_OK;
    const size_t input_bytes = request->content_len;
    size_t output_bytes = 0;
    input = static_cast<uint8_t *>(heap_caps_malloc(input_bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    output = static_cast<uint8_t *>(heap_caps_malloc(component_config::MAX_RESPONSE_BYTES,
                                                      MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (!input || !output) {
        result = ESP_ERR_NO_MEM;
    } else {
        size_t received = 0;
        while (received < input_bytes) {
            const int count = httpd_req_recv(request, reinterpret_cast<char *>(input + received),
                                             input_bytes - received);
            if (count <= 0) {
                result = count == HTTPD_SOCK_ERR_TIMEOUT ? ESP_ERR_TIMEOUT : ESP_FAIL;
                break;
            }
            received += static_cast<size_t>(count);
        }
        if (result == ESP_OK)
            result = component_config::handle_json(input, input_bytes, output,
                                                   component_config::MAX_RESPONSE_BYTES,
                                                   output_bytes, validated_owner_ticket);
        if (result == ESP_OK && (output_bytes == 0 || output_bytes > component_config::MAX_RESPONSE_BYTES))
            result = ESP_FAIL;
    }

    if (result == ESP_OK) {
        qweather_service_add_component_config_cors_headers(request);
        httpd_resp_set_type(request, "application/json; charset=utf-8");
        result = httpd_resp_send(request, reinterpret_cast<const char *>(output), output_bytes);
    } else {
        const char *message = result == ESP_ERR_INVALID_ARG ? "invalid-request" :
            result == ESP_ERR_INVALID_SIZE ? "request-too-large" :
            result == ESP_ERR_NOT_FOUND ? "request-not-found" :
            result == ESP_ERR_INVALID_STATE ? "revision-conflict-or-invalid-state" :
            result == ESP_ERR_TIMEOUT ? "request-timeout" :
            result == ESP_ERR_NO_MEM ? "capacity-unavailable" : "request-failed";
        const esp_err_t operation_result = result;
        result = send_error(request, operation_result, message);
    }

    if (input) {
        secure_clear(input, input_bytes);
        heap_caps_free(input);
    }
    if (output) {
        secure_clear(output, component_config::MAX_RESPONSE_BYTES);
        heap_caps_free(output);
    }
    secure_clear(validated_owner_ticket, sizeof(validated_owner_ticket));
    xSemaphoreGive(request_mutex);
    return result;
}
} // namespace

esp_err_t register_component_config_http_handler(httpd_handle_t server) {
    if (!server) return ESP_ERR_INVALID_ARG;
    httpd_uri_t uri{};
    uri.uri = PATH;
    uri.method = static_cast<httpd_method_t>(HTTP_ANY);
    uri.handler = component_config_handler;
    const esp_err_t result = httpd_register_uri_handler(server, &uri);
    if (result != ESP_OK) {
        (void)httpd_unregister_uri_handler(server, PATH, static_cast<httpd_method_t>(HTTP_ANY));
        return result;
    }
    return ESP_OK;
}
