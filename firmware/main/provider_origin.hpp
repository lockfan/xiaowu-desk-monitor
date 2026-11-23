#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace provider_origin {

constexpr size_t max_origin_bytes = 272;

inline bool ascii_alpha(char value) {
    return (value >= 'A' && value <= 'Z') || (value >= 'a' && value <= 'z');
}

inline bool valid_port(const char *text, size_t length) {
    if (!length || length > 5) return false;
    uint32_t port = 0;
    for (size_t i = 0; i < length; ++i) {
        if (text[i] < '0' || text[i] > '9') return false;
        port = port * 10U + uint32_t(text[i] - '0');
    }
    return port > 0 && port <= 65535;
}

inline bool valid_origin(const char *origin, size_t length) {
    if (!origin || length < sizeof("http://x") - 1 || length > max_origin_bytes) return false;
    size_t authority_start = 0;
    if (length >= 7 && std::memcmp(origin, "http://", 7) == 0) authority_start = 7;
    else if (length >= 8 && std::memcmp(origin, "https://", 8) == 0) authority_start = 8;
    else return false;

    const size_t authority_length = length - authority_start;
    if (!authority_length) return false;
    for (size_t i = authority_start; i < length; ++i) {
        const unsigned char c = static_cast<unsigned char>(origin[i]);
        if (c <= 0x20 || c >= 0x7f || c == '/' || c == '?' || c == '#' || c == '@' || c == '\\') return false;
    }

    const char *authority = origin + authority_start;
    if (authority[0] == '[') {
        size_t close = 1;
        while (close < authority_length && authority[close] != ']') {
            const char c = authority[close];
            if (!((c >= '0' && c <= '9') || ascii_alpha(c) || c == ':' || c == '.')) return false;
            ++close;
        }
        if (close == 1 || close >= authority_length || authority[close] != ']') return false;
        bool has_colon = false;
        for (size_t i = 1; i < close; ++i) has_colon = has_colon || authority[i] == ':';
        if (!has_colon) return false;
        const size_t suffix = close + 1;
        if (suffix == authority_length) return true;
        return authority[suffix] == ':' &&
            valid_port(authority + suffix + 1, authority_length - suffix - 1);
    }

    size_t host_length = authority_length;
    size_t colon = authority_length;
    for (size_t i = 0; i < authority_length; ++i) {
        if (authority[i] == ':') {
            if (colon != authority_length) return false;
            colon = i;
        }
    }
    if (colon != authority_length) {
        host_length = colon;
        if (!valid_port(authority + colon + 1, authority_length - colon - 1)) return false;
    }
    if (!host_length || host_length > 253 || authority[0] == '.' || authority[host_length - 1] == '.') return false;
    size_t label_length = 0;
    for (size_t i = 0; i < host_length; ++i) {
        const char c = authority[i];
        if (c == '.') {
            if (!label_length || label_length > 63 || authority[i - 1] == '-') return false;
            label_length = 0;
        } else {
            if (!((c >= '0' && c <= '9') || ascii_alpha(c) || c == '-') || (!label_length && c == '-')) return false;
            ++label_length;
        }
    }
    return label_length > 0 && label_length <= 63 && authority[host_length - 1] != '-';
}

inline bool is_https(const char *origin, size_t length) {
    return origin && length >= 8 && std::memcmp(origin, "https://", 8) == 0;
}

} // namespace provider_origin


#include "esp_err.h"
namespace provider_origin {
esp_err_t set_service_origin(const char *, size_t);
esp_err_t read_service_origin(char *, size_t, size_t &);
}
