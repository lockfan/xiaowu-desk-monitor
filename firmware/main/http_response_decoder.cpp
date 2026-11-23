#include "http_response_decoder.hpp"

#include <cstring>
#include <strings.h>
#include "esp_heap_caps.h"
#include "miniz.h"

namespace network {
namespace {
struct DecompressorBuffer {
    tinfl_decompressor *value = nullptr;
    ~DecompressorBuffer() { heap_caps_free(value); }
};

uint32_t little32(const uint8_t *p) {
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
        (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}
}

esp_err_t decode_http_body(const uint8_t *input, size_t length, const char *encoding,
                           char *output, size_t capacity, size_t &output_length) {
    output_length = 0;
    if (!input || !output || capacity < 2) return ESP_ERR_INVALID_ARG;
    output[0] = '\0';
    const bool gzip_header = length >= 2 && input[0] == 0x1f && input[1] == 0x8b;
    const bool declared_gzip = encoding && strcasecmp(encoding, "gzip") == 0;
    if (encoding && *encoding && !declared_gzip && strcasecmp(encoding, "identity") != 0)
        return ESP_ERR_NOT_SUPPORTED;
    if (!gzip_header && !declared_gzip) {
        if (length >= capacity) return ESP_ERR_INVALID_SIZE;
        std::memcpy(output, input, length);
        output[length] = '\0';
        output_length = length;
        return ESP_OK;
    }
    // RFC 1952: validate one gzip member, optional header fields and its trailer.
    if (length < 18 || !gzip_header || input[2] != 8 || (input[3] & 0xe0))
        return ESP_ERR_INVALID_RESPONSE;
    const uint8_t flags = input[3];
    const size_t trailer = length - 8;
    size_t offset = 10;
    if (flags & 4) {
        if (offset + 2 > trailer) return ESP_ERR_INVALID_RESPONSE;
        const size_t extra = input[offset] | (static_cast<size_t>(input[offset + 1]) << 8);
        offset += 2;
        if (extra > trailer - offset) return ESP_ERR_INVALID_RESPONSE;
        offset += extra;
    }
    const uint8_t text_flags[] = {8, 16};
    for (const uint8_t flag : text_flags) {
        if (!(flags & flag)) continue;
        while (offset < trailer && input[offset]) ++offset;
        if (offset >= trailer) return ESP_ERR_INVALID_RESPONSE;
        ++offset;
    }
    if (flags & 2) {
        if (offset + 2 > trailer) return ESP_ERR_INVALID_RESPONSE;
        const uint16_t expected = input[offset] | (static_cast<uint16_t>(input[offset + 1]) << 8);
        if ((mz_crc32(0, input, offset) & 0xffff) != expected) return ESP_ERR_INVALID_CRC;
        offset += 2;
    }
    if (offset >= trailer) return ESP_ERR_INVALID_RESPONSE;
    const uint32_t expected_length = little32(input + trailer + 4);
    if (expected_length >= capacity) return ESP_ERR_INVALID_SIZE;
    // TLS keeps the internal heap fragmented; place the large state in byte-addressable PSRAM.
    DecompressorBuffer state{static_cast<tinfl_decompressor *>(
        heap_caps_calloc(1, sizeof(tinfl_decompressor), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT))};
    if (!state.value) return ESP_ERR_NO_MEM;
    tinfl_init(state.value);
    size_t input_used = trailer - offset;
    size_t output_used = capacity - 1;
    auto *bytes = reinterpret_cast<uint8_t *>(output);
    const tinfl_status result = tinfl_decompress(state.value, input + offset, &input_used,
        bytes, bytes, &output_used, TINFL_FLAG_USING_NON_WRAPPING_OUTPUT_BUF);
    if (result == TINFL_STATUS_HAS_MORE_OUTPUT) return ESP_ERR_INVALID_SIZE;
    if (result != TINFL_STATUS_DONE || input_used != trailer - offset || output_used != expected_length)
        return ESP_ERR_INVALID_RESPONSE;
    if (mz_crc32(0, bytes, output_used) != little32(input + trailer)) return ESP_ERR_INVALID_CRC;
    output[output_used] = '\0';
    output_length = output_used;
    return ESP_OK;
}
}
