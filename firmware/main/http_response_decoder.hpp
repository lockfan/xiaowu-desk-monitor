#pragma once

#include <cstddef>
#include <cstdint>
#include "esp_err.h"

namespace network {
// Decode one bounded HTTP entity. Both input and output limits are caller-owned.
esp_err_t decode_http_body(const uint8_t *input, size_t length, const char *encoding,
                           char *output, size_t capacity, size_t &output_length);
}
