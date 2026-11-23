#pragma once

#include "esp_err.h"
#include "esp_http_server.h"

constexpr size_t COMPONENT_CONFIG_HTTP_URI_HANDLER_COUNT = 1;

esp_err_t register_component_config_http_handler(httpd_handle_t server);
