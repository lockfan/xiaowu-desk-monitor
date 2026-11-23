#pragma once

#include <cstddef>
#include <cstdint>
#include "esp_err.h"

namespace socks5_proxy {

constexpr size_t HOST_BYTES = 15; // Dotted-decimal IPv4 maximum.
constexpr size_t CREDENTIAL_BYTES = 64;

esp_err_t init();
esp_err_t register_network_handler();
esp_err_t register_endpoint();

}  // namespace socks5_proxy
