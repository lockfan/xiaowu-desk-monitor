#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace bambu_json {

constexpr size_t key_length(const char *key) {
    if (!key) return 0;
    size_t length = 0;
    while (key[length] != '\0') ++length;
    return length;
}

constexpr size_t find_key(std::string_view json, const char *key, size_t start) {
    const size_t length = key_length(key);
    if (length == 0 || length > json.size() || start > json.size()) return std::string_view::npos;
    for (size_t index = start; index <= json.size(); ++index) {
        if (json.size() - index < length + 2 || json[index] != '"') continue;
        bool matches = true;
        for (size_t offset = 0; offset < length; ++offset) {
            if (json[index + offset + 1] != key[offset]) { matches = false; break; }
        }
        if (matches && json[index + length + 1] == '"') return index;
    }
    return std::string_view::npos;
}

constexpr bool is_space(char value) {
    return value == ' ' || value == '\t' || value == '\r' || value == '\n';
}

constexpr size_t skip_space(std::string_view json, size_t index) {
    while (index < json.size() && is_space(json[index])) ++index;
    return index;
}

template <size_t Capacity>
constexpr bool parse_string_field(std::string_view json, const char *key, char (&output)[Capacity]) {
    if (Capacity == 0 || key_length(key) == 0) return false;
    const size_t length = key_length(key);
    size_t search_from = 0;
    size_t match = std::string_view::npos;
    while ((match = find_key(json, key, search_from)) != std::string_view::npos) {
        search_from = match + 1;
        size_t field = skip_space(json, match + length + 2);
        if (field >= json.size() || json[field++] != ':') continue;
        field = skip_space(json, field);
        if (field >= json.size() || json[field++] != '"') continue;

        size_t output_length = 0;
        bool valid = true;
        while (field < json.size() && json[field] != '"') {
            if (json[field] == '\\' || output_length + 1 >= Capacity) { valid = false; break; }
            output[output_length++] = json[field++];
        }
        if (!valid || field >= json.size() || json[field] != '"') continue;
        if (output_length == 0) return false;
        output[output_length] = '\0';
        return true;
    }
    return false;
}

constexpr bool is_value_delimiter(char value) {
    return value == ',' || value == '}' || value == ']' || is_space(value);
}

constexpr bool parse_uint_field(std::string_view json, const char *key, uint16_t maximum, uint16_t &output) {
    if (key_length(key) == 0) return false;
    const size_t length = key_length(key);
    size_t search_from = 0;
    size_t match = std::string_view::npos;
    while ((match = find_key(json, key, search_from)) != std::string_view::npos) {
        search_from = match + 1;
        size_t field = skip_space(json, match + length + 2);
        if (field >= json.size() || json[field++] != ':') continue;
        field = skip_space(json, field);
        if (field >= json.size() || json[field] < '0' || json[field] > '9') continue;

        uint32_t parsed = 0;
        bool in_range = true;
        while (field < json.size() && json[field] >= '0' && json[field] <= '9') {
            const uint32_t digit = static_cast<uint32_t>(json[field++] - '0');
            if (parsed > maximum / 10U || (parsed == maximum / 10U && digit > maximum % 10U)) {
                in_range = false;
            } else {
                parsed = parsed * 10U + digit;
            }
        }
        // A number ending at the current fragment boundary remains incomplete.
        if (!in_range || field >= json.size() || !is_value_delimiter(json[field])) continue;
        output = static_cast<uint16_t>(parsed);
        return true;
    }
    return false;
}

constexpr bool parse_temperature_tenths_field(std::string_view json, const char *key, uint16_t &output) {
    if (key_length(key) == 0) return false;
    const size_t length = key_length(key);
    size_t search_from = 0;
    size_t match = std::string_view::npos;
    while ((match = find_key(json, key, search_from)) != std::string_view::npos) {
        search_from = match + 1;
        size_t field = skip_space(json, match + length + 2);
        if (field >= json.size() || json[field++] != ':') continue;
        field = skip_space(json, field);
        if (field >= json.size() || json[field] < '0' || json[field] > '9') continue;

        uint32_t whole = 0;
        while (field < json.size() && json[field] >= '0' && json[field] <= '9') {
            const uint32_t digit = static_cast<uint32_t>(json[field++] - '0');
            if (whole > 15U || (whole == 15U && digit > 0U)) {
                whole = 151U;
                while (field < json.size() && json[field] >= '0' && json[field] <= '9') ++field;
                break;
            }
            whole = whole * 10U + digit;
        }
        if (whole > 150U) continue;

        uint32_t tenth = 0;
        uint32_t round_digit = 0;
        if (field < json.size() && json[field] == '.') {
            ++field;
            if (field >= json.size() || json[field] < '0' || json[field] > '9') continue;
            tenth = static_cast<uint32_t>(json[field++] - '0');
            if (field < json.size() && json[field] >= '0' && json[field] <= '9') {
                round_digit = static_cast<uint32_t>(json[field++] - '0');
            }
            while (field < json.size() && json[field] >= '0' && json[field] <= '9') ++field;
        }
        if (field >= json.size() || !is_value_delimiter(json[field])) continue;
        const uint32_t tenths = whole * 10U + tenth + (round_digit >= 5U ? 1U : 0U);
        if (tenths > 1500U) continue;
        output = static_cast<uint16_t>(tenths);
        return true;
    }
    return false;
}

} // namespace bambu_json
