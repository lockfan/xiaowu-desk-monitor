#pragma once

#include <cstddef>
#include <cstdint>
#include "esp_err.h"
#include "esp_http_server.h"

constexpr size_t QWEATHER_HTTP_URI_HANDLER_COUNT = 6;

esp_err_t qweather_service_init();
esp_err_t register_weather_auth_endpoint();
esp_err_t register_weather_http_handlers(httpd_handle_t server);
bool qweather_service_validate_http_ticket(httpd_req_t *request);
bool qweather_service_http_ticket_is_active(const char *ticket);
void qweather_service_add_cors_headers(httpd_req_t *request, bool include_ai_usage_headers = false);
void qweather_service_add_component_config_cors_headers(httpd_req_t *request);
void qweather_service_revoke_http_ticket();
esp_err_t qweather_service_submit_weather_refresh(uint8_t slot, uint32_t revision,
                                                  uint32_t job_id);
