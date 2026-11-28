#pragma once

#include "ai_usage_protocol.hpp"

#include <cstdio>

namespace claude_usage_protocol {
constexpr size_t CALLBACK_MAX_BYTES = 2048;
constexpr size_t CODE_MAX_BYTES = 1024;

inline bool refresh_body(char *out, size_t capacity, const char *client_id, const char *token) {
    if (!out || !capacity || !client_id || !token || !token[0]) return false;
    for (const unsigned char *p = reinterpret_cast<const unsigned char *>(token); *p; ++p)
        if (*p < 0x21 || *p > 0x7e || *p == '"' || *p == '\\') return false;
    const int count = std::snprintf(out, capacity,
        "{\"grant_type\":\"refresh_token\",\"client_id\":\"%s\",\"refresh_token\":\"%s\"}", client_id, token);
    return count > 0 && static_cast<size_t>(count) < capacity;
}

inline int hex(char c) {
    return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 :
        c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}
inline bool decode(const char *start, size_t length, char *out, size_t capacity) {
    size_t used = 0;
    for (size_t i = 0; i < length; ++i) {
        unsigned char c = start[i];
        if (c == '%') {
            if (i + 2 >= length || hex(start[i + 1]) < 0 || hex(start[i + 2]) < 0) return false;
            c = (hex(start[i + 1]) << 4) | hex(start[i + 2]); i += 2;
        } else if (c == '+') c = ' ';
        if (c < 0x21 || c >= 0x7f || c == '"' || c == '\\' || used + 1 >= capacity) return false;
        out[used++] = c;
    }
    out[used] = 0;
    return used != 0;
}
inline bool constant_equal(const char *a, const char *b) {
    const size_t n = std::strlen(a);
    if (n != std::strlen(b)) return false;
    unsigned delta = 0;
    for (size_t i = 0; i < n; ++i) delta |= static_cast<unsigned char>(a[i]) ^ static_cast<unsigned char>(b[i]);
    return delta == 0;
}
inline bool callback_code(const char *input, const char *expected_state, char *code, size_t capacity) {
    if (!input || std::strlen(input) > CALLBACK_MAX_BYTES) return false;
    bool code_seen = false, state_seen = false;
    char state[129]{};
    const char *fragment = std::strchr(input, '#');
    const char *query = std::strchr(input, '?');
    if (query && (!fragment || query < fragment)) {
        const char *end = fragment ? fragment : input + std::strlen(input);
        for (const char *part = query + 1; part < end;) {
            const char *next = part;
            while (next < end && *next != '&') ++next;
            const char *equals = part;
            while (equals < next && *equals != '=') ++equals;
            if (equals < next) {
                const size_t key_length = equals - part;
                if (key_length == 4 && std::memcmp(part, "code", 4) == 0) {
                    if (code_seen || !decode(equals + 1, next - equals - 1, code, capacity)) return false;
                    code_seen = true;
                } else if (key_length == 5 && std::memcmp(part, "state", 5) == 0) {
                    if (state_seen || !decode(equals + 1, next - equals - 1, state, sizeof(state))) return false;
                    state_seen = true;
                }
            }
            part = next < end ? next + 1 : end;
        }
    }
    if (state_seen && !constant_equal(state, expected_state)) return false;
    if (!code_seen && fragment) {
        const char *start = fragment + 1;
        // Accept the authorization page's bare code#state as well as a URL fragment.
        if (!std::strstr(input, "://")) start = input;
        const char *separator = std::strchr(start, '#');
        const char *end = input + std::strlen(input);
        if (!decode(start, (separator ? separator : end) - start, code, capacity)) return false;
        code_seen = true;
        if (separator) {
            if (!decode(separator + 1, end - separator - 1, state, sizeof(state))) return false;
            state_seen = true;
        }
    }
    if (!code_seen && !std::strstr(input, "://") && !fragment && !query)
        code_seen = decode(input, std::strlen(input), code, capacity);
    return code_seen && (!state_seen || constant_equal(state, expected_state));
}

inline bool iso_utc(const char *text, int64_t &utc) {
    const size_t length = std::strlen(text);
    if (length < 20 || text[4] != '-' || text[7] != '-' || text[10] != 'T' || text[13] != ':' || text[16] != ':') return false;
    auto digits = [&](size_t start, size_t n) {
        int value = 0;
        for (size_t i = start; i < start + n; ++i) {
            if (text[i] < '0' || text[i] > '9') return -1;
            value = value * 10 + text[i] - '0';
        }
        return value;
    };
    int year = digits(0, 4), month = digits(5, 2), day = digits(8, 2);
    const int hour = digits(11, 2), minute = digits(14, 2), second = digits(17, 2);
    if (year < 1970 || year > 2100 || month < 1 || month > 12 || day < 1 || hour < 0 || hour > 23 || minute < 0 || minute > 59 || second < 0 || second > 59) return false;
    constexpr int days[] = {31,28,31,30,31,30,31,31,30,31,30,31};
    const bool leap = year % 4 == 0 && (year % 100 != 0 || year % 400 == 0);
    if (day > days[month - 1] + (month == 2 && leap)) return false;
    size_t pos = 19;
    if (text[pos] == '.') {
        const size_t first = ++pos;
        while (pos < length && text[pos] >= '0' && text[pos] <= '9') ++pos;
        if (pos == first) return false;
    }
    int offset = 0;
    if (pos + 1 == length && text[pos] == 'Z') {}
    else if (pos + 6 == length && (text[pos] == '+' || text[pos] == '-') && text[pos + 3] == ':') {
        const int h = digits(pos + 1, 2), m = digits(pos + 4, 2);
        if (h < 0 || h > 23 || m < 0 || m > 59) return false;
        offset = (h * 60 + m) * 60 * (text[pos] == '+' ? 1 : -1);
    } else return false;
    year -= month <= 2;
    const int era = year / 400;
    const unsigned yoe = year - era * 400;
    const unsigned doy = (153 * (month + (month > 2 ? -3 : 9)) + 2) / 5 + day - 1;
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    utc = (static_cast<int64_t>(era) * 146097 + doe - 719468) * 86400 + hour * 3600 + minute * 60 + second - offset;
    return utc >= 0;
}

struct Preview {
    ai_usage_protocol::UsagePreview usage{};
    bool five_reset_known = false;
    bool seven_reset_known = false;
};
inline bool usage(const char *body, Preview &out, int64_t now) {
    using namespace ai_usage_protocol;
    const size_t length = std::strlen(body);
    if (length > 8192) return false;
    const JsonSpan root{body, body + length};
    auto window = [&](const char *key, bool &exists, float &used, uint32_t &seconds, bool &known) {
        JsonSpan value{};
        if (!member(root, key, value)) return false;
        if (null_span(value)) return true;
        JsonSpan utilization{}, reset{};
        if (!member(value, "utilization", utilization) || !member(value, "resets_at", reset)) return false;
        double percent = 0;
        if (utilization.begin && (!number(utilization, percent) || percent < 0 || percent > 100)) return false;
        if (!null_span(reset)) {
            char iso[48]{}; size_t size = 0; int64_t at = 0;
            JsonParser parser{reset.begin, reset.end};
            if (!parse_string(parser, iso, sizeof(iso), size) || parser.cursor != reset.end || !iso_utc(iso, at)) return false;
            const int64_t remaining = std::max<int64_t>(0, at - now);
            if (remaining > 8LL * 86400) return false;
            seconds = static_cast<uint32_t>(remaining); known = true;
        }
        used = static_cast<float>(percent); exists = true;
        return true;
    };
    return window("five_hour", out.usage.has_five_hour, out.usage.five_hour_used, out.usage.five_hour_reset_seconds, out.five_reset_known) &&
        window("seven_day", out.usage.has_seven_day, out.usage.seven_day_used, out.usage.seven_day_reset_seconds, out.seven_reset_known);
}
}
