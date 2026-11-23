#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include "ai_usage_component.hpp"

namespace ai_usage_protocol {
constexpr size_t JWT_MAX_BYTES = 4096;
struct ParsedAuth {
    char access_token[4097]{};
    bool access_seen = false;
    char refresh_token[AI_USAGE_REFRESH_TOKEN_MAX_BYTES + 1]{};
    char account_id[AI_USAGE_ACCOUNT_ID_MAX_BYTES + 1]{};
    char id_token[JWT_MAX_BYTES + 5]{};
    bool refresh_seen = false;
    bool account_seen = false;
    bool id_token_seen = false;
};

struct ParsedProviderTokens {
    char access_token[4097]{};
    char refresh_token[AI_USAGE_REFRESH_TOKEN_MAX_BYTES + 1]{};
    bool access_seen = false;
    bool refresh_seen = false;
    uint32_t expires_in_seconds = 3600;
};

struct JsonParser {
    const char *cursor = nullptr;
    const char *end = nullptr;
    size_t nodes = 0;
    ParsedAuth *auth = nullptr;
    ParsedProviderTokens *provider = nullptr;
    char *claim_account = nullptr;
    size_t claim_capacity = 0;
    bool claim_seen = false;
};

inline void skip_ws(JsonParser &parser) {
    while (parser.cursor < parser.end && (*parser.cursor == ' ' || *parser.cursor == '\t' ||
           *parser.cursor == '\r' || *parser.cursor == '\n')) ++parser.cursor;
}

inline bool append_utf8(char *output, size_t capacity, size_t &used, uint32_t codepoint) {
    if (!output) return true;
    unsigned char bytes[4]{};
    size_t count = 0;
    if (codepoint <= 0x7f) bytes[count++] = static_cast<unsigned char>(codepoint);
    else if (codepoint <= 0x7ff) {
        bytes[count++] = static_cast<unsigned char>(0xc0 | (codepoint >> 6));
        bytes[count++] = static_cast<unsigned char>(0x80 | (codepoint & 0x3f));
    } else if (codepoint <= 0xffff) {
        bytes[count++] = static_cast<unsigned char>(0xe0 | (codepoint >> 12));
        bytes[count++] = static_cast<unsigned char>(0x80 | ((codepoint >> 6) & 0x3f));
        bytes[count++] = static_cast<unsigned char>(0x80 | (codepoint & 0x3f));
    } else if (codepoint <= 0x10ffff) {
        bytes[count++] = static_cast<unsigned char>(0xf0 | (codepoint >> 18));
        bytes[count++] = static_cast<unsigned char>(0x80 | ((codepoint >> 12) & 0x3f));
        bytes[count++] = static_cast<unsigned char>(0x80 | ((codepoint >> 6) & 0x3f));
        bytes[count++] = static_cast<unsigned char>(0x80 | (codepoint & 0x3f));
    } else return false;
    if (used + count >= capacity) return false;
    std::memcpy(output + used, bytes, count);
    used += count;
    return true;
}

inline int hex_value(char ch) {
    if (ch >= '0' && ch <= '9') return ch - '0';
    if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
    if (ch >= 'A' && ch <= 'F') return ch - 'A' + 10;
    return -1;
}

inline bool parse_hex4(JsonParser &parser, uint32_t &value) {
    if (parser.end - parser.cursor < 4) return false;
    value = 0;
    for (int index = 0; index < 4; ++index) {
        const int digit = hex_value(*parser.cursor++);
        if (digit < 0) return false;
        value = (value << 4) | static_cast<uint32_t>(digit);
    }
    return true;
}

inline bool parse_string(JsonParser &parser, char *output, size_t capacity, size_t &length) {
    if (parser.cursor >= parser.end || *parser.cursor++ != '"') return false;
    length = 0;
    if (output && capacity) output[0] = '\0';
    while (parser.cursor < parser.end) {
        const unsigned char ch = static_cast<unsigned char>(*parser.cursor++);
        if (ch == '"') {
            if (output && capacity) output[length] = '\0';
            return true;
        }
        uint32_t codepoint = ch;
        if (ch == '\\') {
            if (parser.cursor >= parser.end) return false;
            const char escaped = *parser.cursor++;
            switch (escaped) {
                case '"': codepoint = '"'; break;
                case '\\': codepoint = '\\'; break;
                case '/': codepoint = '/'; break;
                case 'b': codepoint = '\b'; break;
                case 'f': codepoint = '\f'; break;
                case 'n': codepoint = '\n'; break;
                case 'r': codepoint = '\r'; break;
                case 't': codepoint = '\t'; break;
                case 'u': {
                    if (!parse_hex4(parser, codepoint)) return false;
                    if (codepoint >= 0xd800 && codepoint <= 0xdbff) {
                        if (parser.end - parser.cursor < 6 || parser.cursor[0] != '\\' || parser.cursor[1] != 'u') return false;
                        parser.cursor += 2;
                        uint32_t low = 0;
                        if (!parse_hex4(parser, low) || low < 0xdc00 || low > 0xdfff) return false;
                        codepoint = 0x10000 + ((codepoint - 0xd800) << 10) + (low - 0xdc00);
                    } else if (codepoint >= 0xdc00 && codepoint <= 0xdfff) return false;
                    break;
                }
                default: return false;
            }
        } else if (ch < 0x20) return false;
        if (output) {
            if (!capacity || !append_utf8(output, capacity, length, codepoint)) return false;
        }
    }
    return false;
}

inline bool parse_value(JsonParser &parser, unsigned depth, bool root, bool tokens, bool claims);

inline bool parse_object(JsonParser &parser, unsigned depth, bool root, bool tokens, bool claims) {
    if (depth > 8 || parser.cursor >= parser.end || *parser.cursor++ != '{') return false;
    skip_ws(parser);
    if (parser.cursor < parser.end && *parser.cursor == '}') { ++parser.cursor; return true; }
    for (;;) {
        if (++parser.nodes > 512) return false;
        char key[64]{};
        size_t key_length = 0;
        if (!parse_string(parser, key, sizeof(key), key_length)) return false;
        skip_ws(parser);
        if (parser.cursor >= parser.end || *parser.cursor++ != ':') return false;
        skip_ws(parser);
        const bool root_tokens = root && std::strcmp(key, "tokens") == 0;
        if (root_tokens) {
            if (parser.cursor >= parser.end || *parser.cursor != '{' || !parse_object(parser, depth + 1, false, true, false)) return false;
        } else if (root && parser.provider && std::strcmp(key, "expires_in") == 0) {
            if (parser.cursor >= parser.end || *parser.cursor < '0' || *parser.cursor > '9') return false;
            uint32_t value = 0;
            while (parser.cursor < parser.end && *parser.cursor >= '0' && *parser.cursor <= '9') {
                const uint32_t digit = static_cast<uint32_t>(*parser.cursor++ - '0');
                if (value > (UINT32_MAX - digit) / 10U) return false;
                value = value * 10U + digit;
            }
            if (value == 0) return false;
            parser.provider->expires_in_seconds = value;
        } else if (root && parser.provider &&
                   (std::strcmp(key, "access_token") == 0 || std::strcmp(key, "refresh_token") == 0)) {
            const bool is_access = std::strcmp(key, "access_token") == 0;
            bool &seen = is_access ? parser.provider->access_seen : parser.provider->refresh_seen;
            char *destination = is_access ? parser.provider->access_token : parser.provider->refresh_token;
            const size_t capacity = is_access ? sizeof(parser.provider->access_token) : sizeof(parser.provider->refresh_token);
            if (seen || parser.cursor >= parser.end || *parser.cursor != '"') return false;
            seen = true;
            size_t value_length = 0;
            if (!parse_string(parser, destination, capacity, value_length)) return false;
        } else if ((root || tokens) &&
                   (std::strcmp(key, "refresh_token") == 0 || std::strcmp(key, "account_id") == 0 ||
                    std::strcmp(key, "id_token") == 0 || std::strcmp(key, "access_token") == 0) && parser.auth) {
            if (parser.cursor >= parser.end || *parser.cursor != '"') return false;
            char *destination = nullptr;
            size_t capacity = 0;
            bool *seen = nullptr;
            if (std::strcmp(key, "access_token") == 0) {
                destination = parser.auth->access_token; capacity = sizeof(parser.auth->access_token); seen = &parser.auth->access_seen;
            } else if (std::strcmp(key, "refresh_token") == 0) {
                destination = parser.auth->refresh_token; capacity = sizeof(parser.auth->refresh_token); seen = &parser.auth->refresh_seen;
            } else if (std::strcmp(key, "account_id") == 0) {
                destination = parser.auth->account_id; capacity = sizeof(parser.auth->account_id); seen = &parser.auth->account_seen;
            } else {
                destination = parser.auth->id_token; capacity = sizeof(parser.auth->id_token); seen = &parser.auth->id_token_seen;
            }
            if (*seen) return false;
            *seen = true;
            size_t value_length = 0;
            if (!parse_string(parser, destination, capacity, value_length)) return false;
        } else if (claims && (std::strcmp(key, "chatgpt_account_id") == 0 || std::strcmp(key, "account_id") == 0)) {
            if (!parser.claim_account || parser.claim_seen || parser.cursor >= parser.end || *parser.cursor != '"') return false;
            parser.claim_seen = true;
            size_t value_length = 0;
            if (!parse_string(parser, parser.claim_account, parser.claim_capacity, value_length)) return false;
        } else if (!parse_value(parser, depth + 1, false, false, claims)) return false;
        skip_ws(parser);
        if (parser.cursor >= parser.end) return false;
        const char delimiter = *parser.cursor++;
        if (delimiter == '}') return true;
        if (delimiter != ',') return false;
        skip_ws(parser);
    }
}

inline bool parse_value(JsonParser &parser, unsigned depth, bool root, bool tokens, bool claims) {
    if (++parser.nodes > 512 || depth > 8 || parser.cursor >= parser.end) return false;
    const char value = *parser.cursor;
    if (value == '{') return parse_object(parser, depth, root, tokens, claims);
    if (value == '[') {
        ++parser.cursor;
        skip_ws(parser);
        if (parser.cursor < parser.end && *parser.cursor == ']') { ++parser.cursor; return true; }
        for (;;) {
            if (!parse_value(parser, depth + 1, false, false, claims)) return false;
            skip_ws(parser);
            if (parser.cursor >= parser.end) return false;
            const char delimiter = *parser.cursor++;
            if (delimiter == ']') return true;
            if (delimiter != ',') return false;
            skip_ws(parser);
        }
    }
    if (value == '"') { size_t ignored = 0; return parse_string(parser, nullptr, 0, ignored); }
    if (value == 't' && parser.end - parser.cursor >= 4 && std::memcmp(parser.cursor, "true", 4) == 0) { parser.cursor += 4; return true; }
    if (value == 'f' && parser.end - parser.cursor >= 5 && std::memcmp(parser.cursor, "false", 5) == 0) { parser.cursor += 5; return true; }
    if (value == 'n' && parser.end - parser.cursor >= 4 && std::memcmp(parser.cursor, "null", 4) == 0) { parser.cursor += 4; return true; }
    if (value == '-' || (value >= '0' && value <= '9')) {
        if (value == '-') ++parser.cursor;
        if (parser.cursor >= parser.end) return false;
        if (*parser.cursor == '0') ++parser.cursor;
        else {
            if (*parser.cursor < '1' || *parser.cursor > '9') return false;
            while (parser.cursor < parser.end && *parser.cursor >= '0' && *parser.cursor <= '9') ++parser.cursor;
        }
        if (parser.cursor < parser.end && *parser.cursor == '.') {
            ++parser.cursor;
            if (parser.cursor >= parser.end || *parser.cursor < '0' || *parser.cursor > '9') return false;
            while (parser.cursor < parser.end && *parser.cursor >= '0' && *parser.cursor <= '9') ++parser.cursor;
        }
        if (parser.cursor < parser.end && (*parser.cursor == 'e' || *parser.cursor == 'E')) {
            ++parser.cursor;
            if (parser.cursor < parser.end && (*parser.cursor == '+' || *parser.cursor == '-')) ++parser.cursor;
            if (parser.cursor >= parser.end || *parser.cursor < '0' || *parser.cursor > '9') return false;
            while (parser.cursor < parser.end && *parser.cursor >= '0' && *parser.cursor <= '9') ++parser.cursor;
        }
        return true;
    }
    return false;
}

inline bool parse_auth_json(const char *data, size_t length, ParsedAuth &auth) {
    if (!data || !length || length > 8192) return false;
    JsonParser parser{data, data + length, 0, &auth, nullptr, nullptr, 0, false};
    skip_ws(parser);
    if (!parse_object(parser, 0, true, false, false)) return false;
    skip_ws(parser);
    if (parser.cursor != parser.end || !auth.refresh_seen || auth.refresh_token[0] == '\0') return false;
    for (const unsigned char *ch = reinterpret_cast<const unsigned char *>(auth.access_token); *ch; ++ch)
        if (*ch < 0x21 || *ch >= 0x7f) return false;
    for (const unsigned char *ch = reinterpret_cast<const unsigned char *>(auth.refresh_token); *ch; ++ch)
        if (*ch < 0x21 || *ch >= 0x7f) return false;
    for (const unsigned char *ch = reinterpret_cast<const unsigned char *>(auth.account_id); *ch; ++ch)
        if (*ch < 0x21 || *ch >= 0x7f) return false;
    return std::strlen(auth.refresh_token) <= AI_USAGE_REFRESH_TOKEN_MAX_BYTES &&
        std::strlen(auth.account_id) <= AI_USAGE_ACCOUNT_ID_MAX_BYTES &&
        std::strlen(auth.id_token) <= JWT_MAX_BYTES;
}

inline bool parse_provider_tokens(const char *data, size_t length, ParsedProviderTokens &tokens, uint32_t default_expiry = 3600) {
    if (!data || !length || length > 8192) return false;
    tokens.expires_in_seconds = default_expiry;
    JsonParser parser{data, data + length, 0, nullptr, &tokens, nullptr, 0, false};
    skip_ws(parser);
    if (!parse_object(parser, 0, true, false, false)) return false;
    skip_ws(parser);
    if (parser.cursor != parser.end || !tokens.access_seen || !tokens.access_token[0]) return false;
    for (const unsigned char *ch = reinterpret_cast<const unsigned char *>(tokens.access_token); *ch; ++ch)
        if (*ch < 0x21 || *ch >= 0x7f) return false;
    for (const unsigned char *ch = reinterpret_cast<const unsigned char *>(tokens.refresh_token); *ch; ++ch)
        if (*ch < 0x21 || *ch >= 0x7f) return false;
    return true;
}

struct WindowUsage {
    bool valid = false;
    uint32_t duration_seconds = 0;
    float used_percent = 0;
    uint32_t reset_seconds = 0;
};

struct UsagePreview {
    bool has_five_hour = false;
    bool has_seven_day = false;
    float five_hour_used = 0;
    float seven_day_used = 0;
    uint32_t five_hour_reset_seconds = 0;
    uint32_t seven_day_reset_seconds = 0;
};

struct JsonSpan { const char *begin = nullptr; const char *end = nullptr; };
inline bool member(JsonSpan object, const char *name, JsonSpan &value) {
    if (!object.begin) return false;
    JsonParser parser{object.begin, object.end};
    skip_ws(parser);
    if (parser.cursor == parser.end || *parser.cursor++ != '{') return false;
    skip_ws(parser);
    if (parser.cursor < parser.end && *parser.cursor == '}') { ++parser.cursor; skip_ws(parser); return parser.cursor == parser.end; }
    for (;;) {
        char key[64]{}; size_t length = 0;
        if (++parser.nodes > 512 || !parse_string(parser, key, sizeof(key), length)) return false;
        skip_ws(parser);
        if (parser.cursor == parser.end || *parser.cursor++ != ':') return false;
        skip_ws(parser);
        const char *start = parser.cursor;
        if (!parse_value(parser, 1, false, false, false)) return false;
        if (std::strcmp(key, name) == 0) {
            if (value.begin) return false;
            value = {start, parser.cursor};
        }
        skip_ws(parser);
        if (parser.cursor == parser.end) return false;
        const char delimiter = *parser.cursor++;
        if (delimiter == '}') { skip_ws(parser); return parser.cursor == parser.end; }
        if (delimiter != ',') return false;
        skip_ws(parser);
    }
}
inline bool null_span(JsonSpan value) {
    return !value.begin || (value.end - value.begin == 4 && std::memcmp(value.begin, "null", 4) == 0);
}
inline bool number(JsonSpan value, double &out) {
    if (!value.begin || value.end <= value.begin || value.end - value.begin >= 64) return false;
    char text[64]{}; std::memcpy(text, value.begin, static_cast<size_t>(value.end - value.begin));
    char *end = nullptr; out = std::strtod(text, &end);
    return end == text + (value.end - value.begin) && std::isfinite(out);
}
inline bool numeric_member(JsonSpan object, const char *key, double &out) {
    JsonSpan value{}; return member(object, key, value) && number(value, out);
}
inline bool parse_window(JsonSpan object, WindowUsage &window, int64_t now) {
    if (null_span(object)) return true;
    double duration = 0, used = 0, reset = 0;
    if (!numeric_member(object, "limit_window_seconds", duration) || duration <= 0 || duration > 604800 || std::floor(duration) != duration ||
        !numeric_member(object, "used_percent", used) || used < 0 || used > 100) return false;
    JsonSpan relative{};
    if (!member(object, "reset_after_seconds", relative)) return false;
    if (relative.begin) {
        if (!number(relative, reset) || reset < 0 || reset > 604800 || std::floor(reset) != reset) return false;
    } else {
        double at = 0;
        if (!numeric_member(object, "reset_at", at) || at < 0 || at > now + 604800LL || std::floor(at) != at) return false;
        reset = std::max<double>(0, at - now);
    }
    window = {true, static_cast<uint32_t>(duration), static_cast<float>(used), static_cast<uint32_t>(reset)};
    return true;
}
inline bool read_usage_preview(const char *json, UsagePreview &result, int64_t now = static_cast<int64_t>(std::time(nullptr))) {
    if (!json || std::strlen(json) > 8192) return false;
    const JsonSpan root{json, json + std::strlen(json)};
    JsonSpan rate{}, primary{}, secondary{};
    WindowUsage first{}, second{};
    if (!member(root, "rate_limit", rate) || !rate.begin ||
        !member(rate, "primary_window", primary) || !member(rate, "secondary_window", secondary) ||
        !parse_window(primary, first, now) || !parse_window(secondary, second, now)) return false;
    const WindowUsage *five = nullptr, *seven = nullptr;
    for (const WindowUsage *window : {&first, &second}) {
        if (window->duration_seconds == 18000) { if (five) return false; five = window; }
        if (window->duration_seconds == 604800) { if (seven) return false; seven = window; }
    }
    if (!five && !seven) return false;
    result.has_five_hour = five != nullptr; result.has_seven_day = seven != nullptr;
    if (five) { result.five_hour_used = five->used_percent; result.five_hour_reset_seconds = five->reset_seconds; }
    if (seven) { result.seven_day_used = seven->used_percent; result.seven_day_reset_seconds = seven->reset_seconds; }
    return true;
}

} // namespace ai_usage_protocol
