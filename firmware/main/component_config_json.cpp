#include "component_config_json.hpp"

#include "esp_heap_caps.h"

#include <cerrno>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <cstdio>

namespace component_config_json {
namespace {

constexpr size_t NUMBER_TOKEN_MAX_BYTES = 64;

struct Frame {
    cJSON *container;
    char *pending_key;
    size_t pending_key_bytes;
    uint8_t kind;
    uint8_t state;
};

enum : uint8_t { FRAME_ARRAY = 1, FRAME_OBJECT = 2 };
enum : uint8_t {
    ARRAY_VALUE_OR_END = 1,
    ARRAY_VALUE,
    ARRAY_AFTER_VALUE,
    OBJECT_KEY_OR_END,
    OBJECT_KEY,
    OBJECT_COLON,
    OBJECT_VALUE,
    OBJECT_AFTER_VALUE,
};

bool json_whitespace(uint8_t value) {
    return value == ' ' || value == '\t' || value == '\n' || value == '\r';
}

struct JsonWriter {
    uint8_t *output;
    size_t capacity;
    size_t used = 0;

    bool put(uint8_t value) {
        if (used >= capacity) return false;
        output[used++] = value;
        return true;
    }
    bool bytes(const char *value, size_t length) {
        if (length > capacity - used) return false;
        if (length) std::memcpy(output + used, value, length);
        used += length;
        return true;
    }
    bool string(const char *value) {
        if (!value || !put('"')) return false;
        const auto *input = reinterpret_cast<const uint8_t *>(value);
        for (size_t i = 0; input[i]; ++i) {
            const uint8_t ch = input[i];
            if (ch == '"' || ch == '\\') {
                if (!put('\\') || !put(ch)) return false;
            } else if (ch < 0x20U) {
                static constexpr char HEX[] = "0123456789abcdef";
                const char escaped[] = {'\\', 'u', '0', '0', HEX[ch >> 4], HEX[ch & 0x0F]};
                if (!bytes(escaped, sizeof(escaped))) return false;
            } else if (!put(ch)) return false;
        }
        return put('"');
    }
    bool value(const cJSON *node, size_t depth, size_t max_depth) {
        if (!node || depth > max_depth) return false;
        const int type = node->type & 0xFF;
        if (type == cJSON_Object || type == cJSON_Array) {
            const bool object = type == cJSON_Object;
            if (!put(object ? '{' : '[')) return false;
            bool first = true;
            for (const cJSON *child = node->child; child; child = child->next) {
                if (!first && !put(',')) return false;
                first = false;
                if (object && (!child->string || !string(child->string) || !put(':'))) return false;
                if (!value(child, depth + 1, max_depth)) return false;
            }
            return put(object ? '}' : ']');
        }
        if (type == cJSON_String) return string(node->valuestring);
        if (type == cJSON_True) return bytes("true", 4);
        if (type == cJSON_False) return bytes("false", 5);
        if (type == cJSON_NULL) return bytes("null", 4);
        if (type == cJSON_Number) {
            if (!std::isfinite(node->valuedouble)) return false;
            char number[32];
            const int length = std::snprintf(number, sizeof(number), "%.17g", node->valuedouble);
            return length > 0 && static_cast<size_t>(length) < sizeof(number) &&
                   bytes(number, static_cast<size_t>(length));
        }
        return false;
    }
};

bool utf8_sequence(const uint8_t *input, size_t remaining, size_t &length,
                   uint32_t &codepoint) {
    if (remaining == 0) return false;
    const uint8_t first = input[0];
    if (first < 0x80) { length = 1; codepoint = first; return true; }
    if (first >= 0xC2 && first <= 0xDF) { length = 2; codepoint = first & 0x1F; }
    else if (first >= 0xE0 && first <= 0xEF) { length = 3; codepoint = first & 0x0F; }
    else if (first >= 0xF0 && first <= 0xF4) { length = 4; codepoint = first & 0x07; }
    else return false;
    if (length > remaining) return false;
    for (size_t i = 1; i < length; ++i) {
        const uint8_t continuation = input[i];
        if ((continuation & 0xC0U) != 0x80U) return false;
        codepoint = (codepoint << 6U) | (continuation & 0x3FU);
    }
    if ((length == 2 && codepoint < 0x80U) ||
        (length == 3 && codepoint < 0x800U) ||
        (length == 4 && codepoint < 0x10000U) || codepoint > 0x10FFFFU ||
        (codepoint >= 0xD800U && codepoint <= 0xDFFFU)) return false;
    return true;
}

size_t encode_utf8(uint32_t codepoint, char *output) {
    if (codepoint <= 0x7FU) {
        output[0] = static_cast<char>(codepoint);
        return 1;
    }
    if (codepoint <= 0x7FFU) {
        output[0] = static_cast<char>(0xC0U | (codepoint >> 6U));
        output[1] = static_cast<char>(0x80U | (codepoint & 0x3FU));
        return 2;
    }
    if (codepoint <= 0xFFFFU) {
        output[0] = static_cast<char>(0xE0U | (codepoint >> 12U));
        output[1] = static_cast<char>(0x80U | ((codepoint >> 6U) & 0x3FU));
        output[2] = static_cast<char>(0x80U | (codepoint & 0x3FU));
        return 3;
    }
    output[0] = static_cast<char>(0xF0U | (codepoint >> 18U));
    output[1] = static_cast<char>(0x80U | ((codepoint >> 12U) & 0x3FU));
    output[2] = static_cast<char>(0x80U | ((codepoint >> 6U) & 0x3FU));
    output[3] = static_cast<char>(0x80U | (codepoint & 0x3FU));
    return 4;
}

int hex_value(uint8_t ch) {
    if (ch >= '0' && ch <= '9') return ch - '0';
    if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
    if (ch >= 'A' && ch <= 'F') return ch - 'A' + 10;
    return -1;
}

bool read_u16(const uint8_t *input, size_t length, size_t &position, uint16_t &value) {
    if (length - position < 4) return false;
    uint16_t result = 0;
    for (size_t i = 0; i < 4; ++i) {
        const int digit = hex_value(input[position++]);
        if (digit < 0) return false;
        result = static_cast<uint16_t>((result << 4U) | static_cast<uint16_t>(digit));
    }
    value = result;
    return true;
}

bool decode_string(const uint8_t *input, size_t input_bytes, size_t &position,
                   char *output, size_t output_capacity, size_t &output_bytes) {
    if (position >= input_bytes || input[position] != '"') return false;
    ++position;
    size_t written = 0;
    while (position < input_bytes) {
        const uint8_t ch = input[position++];
        if (ch == '"') {
            if (written > output_capacity) return false;
            output[written] = '\0';
            output_bytes = written;
            return true;
        }
        if (ch < 0x20U) return false;
        if (ch == '\\') {
            if (position >= input_bytes) return false;
            const uint8_t escape = input[position++];
            char simple = 0;
            switch (escape) {
                case '"': simple = '"'; break;
                case '\\': simple = '\\'; break;
                case '/': simple = '/'; break;
                case 'b': simple = '\b'; break;
                case 'f': simple = '\f'; break;
                case 'n': simple = '\n'; break;
                case 'r': simple = '\r'; break;
                case 't': simple = '\t'; break;
                case 'u': {
                    uint16_t first = 0;
                    if (!read_u16(input, input_bytes, position, first)) return false;
                    uint32_t codepoint = first;
                    if (first >= 0xD800U && first <= 0xDBFFU) {
                        if (input_bytes - position < 6 || input[position] != '\\' || input[position + 1] != 'u') return false;
                        position += 2;
                        uint16_t second = 0;
                        if (!read_u16(input, input_bytes, position, second) || second < 0xDC00U || second > 0xDFFFU) return false;
                        codepoint = 0x10000U + ((static_cast<uint32_t>(first) - 0xD800U) << 10U) +
                                    (static_cast<uint32_t>(second) - 0xDC00U);
                    } else if (first >= 0xDC00U && first <= 0xDFFFU) {
                        return false;
                    }
                    // cJSON's public strings are NUL-terminated and validators
                    // use strlen; embedded NUL therefore cannot be represented.
                    if (codepoint == 0 || codepoint > 0x10FFFFU) return false;
                    char encoded[4];
                    const size_t count = encode_utf8(codepoint, encoded);
                    if (count > output_capacity - written) return false;
                    std::memcpy(output + written, encoded, count);
                    written += count;
                    continue;
                }
                default: return false;
            }
            if (written >= output_capacity) return false;
            output[written++] = simple;
            continue;
        }
        if (ch < 0x80U) {
            if (written >= output_capacity) return false;
            output[written++] = static_cast<char>(ch);
            continue;
        }
        --position;
        size_t sequence_length = 0;
        uint32_t codepoint = 0;
        if (!utf8_sequence(input + position, input_bytes - position, sequence_length, codepoint) ||
            codepoint < 0x80U || sequence_length > output_capacity - written) return false;
        std::memcpy(output + written, input + position, sequence_length);
        written += sequence_length;
        position += sequence_length;
    }
    return false;
}

bool scan_string(const uint8_t *input, size_t input_bytes, size_t &position,
                 size_t &decoded_capacity) {
    if (position >= input_bytes || input[position] != '"') return false;
    ++position;
    decoded_capacity = 0;
    while (position < input_bytes) {
        const uint8_t ch = input[position++];
        if (ch == '"') return true;
        if (ch < 0x20U) return false;
        if (ch == '\\') {
            if (position >= input_bytes) return false;
            const uint8_t escape = input[position++];
            if (escape == 'u') {
                uint16_t first = 0;
                if (!read_u16(input, input_bytes, position, first)) return false;
                uint32_t codepoint = first;
                if (first >= 0xD800U && first <= 0xDBFFU) {
                    if (input_bytes - position < 6 || input[position] != '\\' || input[position + 1] != 'u') return false;
                    position += 2;
                    uint16_t second = 0;
                    if (!read_u16(input, input_bytes, position, second) || second < 0xDC00U || second > 0xDFFFU) return false;
                    codepoint = 0x10000U + ((static_cast<uint32_t>(first) - 0xD800U) << 10U) +
                                (static_cast<uint32_t>(second) - 0xDC00U);
                } else if (first >= 0xDC00U && first <= 0xDFFFU) return false;
                if (codepoint == 0 || codepoint > 0x10FFFFU) return false;
                char encoded[4];
                decoded_capacity += encode_utf8(codepoint, encoded);
            } else {
                switch (escape) {
                    case '"': case '\\': case '/': case 'b': case 'f': case 'n': case 'r': case 't':
                        ++decoded_capacity; break;
                    default: return false;
                }
            }
            continue;
        }
        if (ch < 0x80U) { ++decoded_capacity; continue; }
        --position;
        size_t sequence_length = 0;
        uint32_t codepoint = 0;
        if (!utf8_sequence(input + position, input_bytes - position, sequence_length, codepoint) ||
            codepoint < 0x80U) return false;
        decoded_capacity += sequence_length;
        position += sequence_length;
    }
    return false;
}

bool parse_number(const uint8_t *input, size_t input_bytes, size_t &position,
                  double &number) {
    const size_t start = position;
    if (position < input_bytes && input[position] == '-') ++position;
    if (position >= input_bytes) return false;
    if (input[position] == '0') {
        ++position;
        if (position < input_bytes && input[position] >= '0' && input[position] <= '9') return false;
    } else {
        if (input[position] < '1' || input[position] > '9') return false;
        do { ++position; } while (position < input_bytes && input[position] >= '0' && input[position] <= '9');
    }
    if (position < input_bytes && input[position] == '.') {
        ++position;
        const size_t fractional_start = position;
        while (position < input_bytes && input[position] >= '0' && input[position] <= '9') ++position;
        if (position == fractional_start) return false;
    }
    if (position < input_bytes && (input[position] == 'e' || input[position] == 'E')) {
        ++position;
        if (position < input_bytes && (input[position] == '+' || input[position] == '-')) ++position;
        const size_t exponent_start = position;
        while (position < input_bytes && input[position] >= '0' && input[position] <= '9') ++position;
        if (position == exponent_start) return false;
    }
    const size_t count = position - start;
    if (count == 0 || count > NUMBER_TOKEN_MAX_BYTES) return false;
    char text[NUMBER_TOKEN_MAX_BYTES + 1];
    std::memcpy(text, input + start, count);
    text[count] = '\0';
    errno = 0;
    char *end = nullptr;
    const double parsed = std::strtod(text, &end);
    if (errno == ERANGE || !end || *end != '\0' || !std::isfinite(parsed)) return false;
    number = parsed;
    return true;
}

bool literal(const uint8_t *input, size_t input_bytes, size_t &position,
             const char *text) {
    const size_t length = std::strlen(text);
    if (length > input_bytes - position || std::memcmp(input + position, text, length) != 0) return false;
    position += length;
    return true;
}

bool key_exists(const cJSON *object, const char *key) {
    for (const cJSON *item = object->child; item; item = item->next)
        if (item->string && std::strcmp(item->string, key) == 0) return true;
    return false;
}

} // namespace

esp_err_t Arena::init(size_t capacity_bytes) {
    if (memory_ || capacity_bytes == 0) return ESP_ERR_INVALID_STATE;
    memory_ = static_cast<uint8_t *>(heap_caps_malloc(capacity_bytes,
        MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (!memory_) return ESP_ERR_NO_MEM;
    capacity_bytes_ = capacity_bytes;
    used_bytes_ = 0;
    std::memset(memory_, 0, capacity_bytes_);
    return ESP_OK;
}

void Arena::release() {
    if (memory_) {
        volatile uint8_t *bytes = memory_;
        for (size_t i = 0; i < capacity_bytes_; ++i) bytes[i] = 0;
        heap_caps_free(memory_);
    }
    memory_ = nullptr;
    capacity_bytes_ = 0;
    used_bytes_ = 0;
}

void Arena::reset() {
    if (memory_ && used_bytes_) {
        volatile uint8_t *bytes = memory_;
        for (size_t i = 0; i < used_bytes_; ++i) bytes[i] = 0;
    }
    used_bytes_ = 0;
}

void *Arena::allocate(size_t bytes, size_t alignment) {
    if (!memory_ || alignment == 0 || (alignment & (alignment - 1U)) != 0) return nullptr;
    const uintptr_t base = reinterpret_cast<uintptr_t>(memory_);
    const uintptr_t current = base + used_bytes_;
    const size_t padding = static_cast<size_t>((alignment - (current & (alignment - 1U))) & (alignment - 1U));
    if (padding > capacity_bytes_ - used_bytes_ || bytes > capacity_bytes_ - used_bytes_ - padding) return nullptr;
    used_bytes_ += padding;
    void *result = memory_ + used_bytes_;
    used_bytes_ += bytes;
    std::memset(result, 0, bytes);
    return result;
}

bool Arena::owns_node(const cJSON *node) const {
    if (!memory_ || !node) return false;
    const uintptr_t base = reinterpret_cast<uintptr_t>(memory_);
    const uintptr_t address = reinterpret_cast<uintptr_t>(node);
    return address >= base && address - base <= capacity_bytes_ &&
           sizeof(cJSON) <= capacity_bytes_ - static_cast<size_t>(address - base);
}

char *Arena::copy_string(const char *value, size_t bytes) {
    if (!value || bytes == std::numeric_limits<size_t>::max()) return nullptr;
    if (std::memchr(value, '\0', bytes) != nullptr) return nullptr;
    size_t offset = 0;
    while (offset < bytes) {
        size_t sequence_length = 0;
        uint32_t codepoint = 0;
        if (!utf8_sequence(reinterpret_cast<const uint8_t *>(value + offset), bytes - offset,
                           sequence_length, codepoint)) return nullptr;
        offset += sequence_length;
    }
    auto *copy = static_cast<char *>(allocate(bytes + 1, alignof(char)));
    if (!copy) return nullptr;
    if (bytes) std::memcpy(copy, value, bytes);
    copy[bytes] = '\0';
    return copy;
}

cJSON *Arena::make_node(int type) {
    auto *node = static_cast<cJSON *>(allocate(sizeof(cJSON), alignof(cJSON)));
    if (node) node->type = type;
    return node;
}

cJSON *Arena::make_object() { return make_node(cJSON_Object); }
cJSON *Arena::make_array() { return make_node(cJSON_Array); }

cJSON *Arena::make_string(const char *value, size_t bytes) {
    if (!value) return nullptr;
    const size_t start_used = used_bytes_;
    auto *node = make_node(cJSON_String);
    if (!node) return nullptr;
    node->valuestring = copy_string(value, bytes);
    if (!node->valuestring) {
        volatile uint8_t *memory = memory_ + start_used;
        for (size_t i = start_used; i < used_bytes_; ++i) memory[i - start_used] = 0;
        used_bytes_ = start_used;
        return nullptr;
    }
    return node;
}

cJSON *Arena::make_number(double value) {
    if (!std::isfinite(value)) return nullptr;
    auto *node = make_node(cJSON_Number);
    if (!node) return nullptr;
    node->valuedouble = value;
    if (value >= static_cast<double>(std::numeric_limits<int>::max())) node->valueint = std::numeric_limits<int>::max();
    else if (value <= static_cast<double>(std::numeric_limits<int>::min())) node->valueint = std::numeric_limits<int>::min();
    else node->valueint = static_cast<int>(value);
    return node;
}

cJSON *Arena::make_bool(bool value) { return make_node(value ? cJSON_True : cJSON_False); }
cJSON *Arena::make_null() { return make_node(cJSON_NULL); }

bool Arena::append_owned(cJSON *parent, cJSON *child, char *owned_key) {
    if (!parent || !child || child == parent || child->next || child->prev) return false;
    cJSON *last = nullptr;
    if (parent->type == cJSON_Object) {
        if (!owned_key || key_exists(parent, owned_key)) return false;
        if (parent->child) {
            last = parent->child->prev;
            if (!last) return false;
        }
    } else if (parent->type == cJSON_Array) {
        if (owned_key) return false;
        if (parent->child) {
            last = parent->child->prev;
            if (!last) return false;
        }
    } else return false;
    if (parent->type == cJSON_Object) child->string = owned_key;
    if (!parent->child) {
        parent->child = child;
        child->prev = child;
        return true;
    }
    last->next = child;
    child->prev = last;
    parent->child->prev = child;
    return true;
}

bool Arena::append(cJSON *parent, cJSON *child, const char *object_key, size_t key_bytes) {
    if (!owns_node(parent) || !owns_node(child)) return false;
    const size_t start_used = used_bytes_;
    char *key = nullptr;
    if (parent->type == cJSON_Object) {
        if (!object_key) return false;
        key = copy_string(object_key, key_bytes);
        if (!key) return false;
    } else if (object_key) return false;
    if (append_owned(parent, child, key)) return true;
    if (used_bytes_ > start_used) {
        volatile uint8_t *memory = memory_ + start_used;
        for (size_t i = start_used; i < used_bytes_; ++i) memory[i - start_used] = 0;
        used_bytes_ = start_used;
    }
    return false;
}

cJSON *Arena::parse(const uint8_t *input, size_t input_bytes,
                    size_t max_tokens, size_t max_depth, esp_err_t &error) {
    error = ESP_ERR_INVALID_ARG;
    if (!memory_ || !input || input_bytes == 0 || max_tokens == 0 || max_depth == 0 ||
        max_depth > HARD_MAX_DEPTH) return nullptr;
    const size_t start_used = used_bytes_;
    size_t position = 0;
    size_t tokens = 0;
    size_t depth = 0;
    bool token_limit_hit = false;
    bool arena_limit_hit = false;
    cJSON *root = nullptr;
    Frame frames[HARD_MAX_DEPTH]{};

    const auto fail = [&](esp_err_t reason) -> cJSON * {
        volatile uint8_t *bytes = memory_ + start_used;
        for (size_t i = start_used; i < used_bytes_; ++i) bytes[i - start_used] = 0;
        used_bytes_ = start_used;
        error = reason;
        return nullptr;
    };
    const auto skip_space = [&]() {
        while (position < input_bytes && json_whitespace(input[position])) ++position;
    };
    const auto count_token = [&]() {
        if (tokens >= max_tokens) { token_limit_hit = true; return false; }
        ++tokens;
        return true;
    };
    const auto decode_to_arena = [&](char *&text, size_t &decoded_length) {
        size_t scan_position = position;
        size_t capacity = 0;
        if (!scan_string(input, input_bytes, scan_position, capacity)) return false;
        text = static_cast<char *>(allocate(capacity + 1, alignof(char)));
        if (!text) { arena_limit_hit = true; return false; }
        size_t write_position = 0;
        size_t decode_position = position;
        if (!decode_string(input, input_bytes, decode_position, text, capacity, write_position)) return false;
        position = decode_position;
        decoded_length = write_position;
        return true;
    };
    const auto add_value = [&](cJSON *&node, bool &is_container) -> bool {
        skip_space();
        if (position >= input_bytes || !count_token()) return false;
        const uint8_t ch = input[position];
        is_container = false;
        if (ch == '{' || ch == '[') {
            ++position;
            node = make_node(ch == '{' ? cJSON_Object : cJSON_Array);
            if (!node) { arena_limit_hit = true; return false; }
            is_container = true;
            return true;
        }
        if (ch == '"') {
            char *text = nullptr;
            size_t bytes = 0;
            if (!decode_to_arena(text, bytes)) return false;
            node = make_node(cJSON_String);
            if (!node) { arena_limit_hit = true; return false; }
            node->valuestring = text;
            return true;
        }
        if (ch == 't') {
            if (!literal(input, input_bytes, position, "true")) return false;
            node = make_node(cJSON_True);
            if (!node) arena_limit_hit = true;
            return node != nullptr;
        }
        if (ch == 'f') {
            if (!literal(input, input_bytes, position, "false")) return false;
            node = make_node(cJSON_False);
            if (!node) arena_limit_hit = true;
            return node != nullptr;
        }
        if (ch == 'n') {
            if (!literal(input, input_bytes, position, "null")) return false;
            node = make_node(cJSON_NULL);
            if (!node) arena_limit_hit = true;
            return node != nullptr;
        }
        if (ch == '-' || (ch >= '0' && ch <= '9')) {
            double number = 0;
            if (!parse_number(input, input_bytes, position, number)) return false;
            node = make_number(number);
            if (!node) arena_limit_hit = true;
            return node != nullptr;
        }
        return false;
    };

    while (true) {
        if (depth == 0 && root) {
            skip_space();
            if (position != input_bytes) return fail(ESP_ERR_INVALID_ARG);
            error = ESP_OK;
            return root;
        }
        if (depth == 0) {
            bool container = false;
            if (!add_value(root, container)) return fail(token_limit_hit ? ESP_ERR_INVALID_SIZE :
                arena_limit_hit ? ESP_ERR_NO_MEM : ESP_ERR_INVALID_ARG);
            if (!container) continue;
            if (max_depth < 1) return fail(ESP_ERR_INVALID_SIZE);
            frames[depth++] = {root, nullptr, 0,
                root->type == cJSON_Object ? FRAME_OBJECT : FRAME_ARRAY,
                root->type == cJSON_Object ? OBJECT_KEY_OR_END : ARRAY_VALUE_OR_END};
            continue;
        }

        Frame &frame = frames[depth - 1];
        skip_space();
        if (frame.kind == FRAME_OBJECT) {
            if (frame.state == OBJECT_KEY_OR_END || frame.state == OBJECT_KEY) {
                if (position >= input_bytes) return fail(ESP_ERR_INVALID_ARG);
                if (input[position] == '}' && frame.state == OBJECT_KEY_OR_END) {
                    ++position;
                    --depth;
                    continue;
                }
                if (input[position] != '"' || !count_token()) return fail(tokens >= max_tokens ? ESP_ERR_INVALID_SIZE : ESP_ERR_INVALID_ARG);
                char *key = nullptr;
                size_t key_bytes = 0;
                if (!decode_to_arena(key, key_bytes)) return fail(arena_limit_hit ? ESP_ERR_NO_MEM : ESP_ERR_INVALID_ARG);
                if (key_exists(frame.container, key)) return fail(ESP_ERR_INVALID_ARG);
                frame.pending_key = key;
                frame.pending_key_bytes = key_bytes;
                frame.state = OBJECT_COLON;
                continue;
            }
            if (frame.state == OBJECT_COLON) {
                if (position >= input_bytes || input[position++] != ':') return fail(ESP_ERR_INVALID_ARG);
                frame.state = OBJECT_VALUE;
                continue;
            }
            if (frame.state == OBJECT_VALUE) {
                cJSON *node = nullptr;
                bool container = false;
                if (!add_value(node, container)) return fail(token_limit_hit ? ESP_ERR_INVALID_SIZE :
                    arena_limit_hit ? ESP_ERR_NO_MEM : ESP_ERR_INVALID_ARG);
                node->string = frame.pending_key;
                if (!append_owned(frame.container, node, frame.pending_key)) return fail(ESP_ERR_INVALID_ARG);
                frame.pending_key = nullptr;
                frame.state = OBJECT_AFTER_VALUE;
                if (container) {
                    if (depth >= max_depth) return fail(ESP_ERR_INVALID_SIZE);
                    frames[depth++] = {node, nullptr, 0,
                        node->type == cJSON_Object ? FRAME_OBJECT : FRAME_ARRAY,
                        node->type == cJSON_Object ? OBJECT_KEY_OR_END : ARRAY_VALUE_OR_END};
                }
                continue;
            }
            if (frame.state == OBJECT_AFTER_VALUE) {
                if (position >= input_bytes) return fail(ESP_ERR_INVALID_ARG);
                if (input[position] == ',') { ++position; frame.state = OBJECT_KEY; continue; }
                if (input[position] == '}') { ++position; --depth; continue; }
                return fail(ESP_ERR_INVALID_ARG);
            }
            return fail(ESP_ERR_INVALID_ARG);
        }

        if (frame.state == ARRAY_VALUE_OR_END || frame.state == ARRAY_VALUE) {
            if (position >= input_bytes) return fail(ESP_ERR_INVALID_ARG);
            if (input[position] == ']' && frame.state == ARRAY_VALUE_OR_END) {
                ++position;
                --depth;
                continue;
            }
            cJSON *node = nullptr;
            bool container = false;
            if (!add_value(node, container)) return fail(token_limit_hit ? ESP_ERR_INVALID_SIZE :
                arena_limit_hit ? ESP_ERR_NO_MEM : ESP_ERR_INVALID_ARG);
            if (!append_owned(frame.container, node, nullptr)) return fail(ESP_ERR_INVALID_ARG);
            frame.state = ARRAY_AFTER_VALUE;
            if (container) {
                if (depth >= max_depth) return fail(ESP_ERR_INVALID_SIZE);
                frames[depth++] = {node, nullptr, 0,
                    node->type == cJSON_Object ? FRAME_OBJECT : FRAME_ARRAY,
                    node->type == cJSON_Object ? OBJECT_KEY_OR_END : ARRAY_VALUE_OR_END};
            }
            continue;
        }
        if (frame.state == ARRAY_AFTER_VALUE) {
            if (position >= input_bytes) return fail(ESP_ERR_INVALID_ARG);
            if (input[position] == ',') { ++position; frame.state = ARRAY_VALUE; continue; }
            if (input[position] == ']') { ++position; --depth; continue; }
            return fail(ESP_ERR_INVALID_ARG);
        }
        return fail(ESP_ERR_INVALID_ARG);
    }
}

esp_err_t Arena::serialize(const cJSON *root, uint8_t *output, size_t capacity,
                           size_t &output_bytes, size_t max_depth) const {
    output_bytes = 0;
    if (!root || !output || capacity == 0 || max_depth == 0 ||
        max_depth > HARD_MAX_DEPTH) return ESP_ERR_INVALID_ARG;
    JsonWriter writer{output, capacity};
    if (!writer.value(root, 1, max_depth)) {
        volatile uint8_t *bytes = output;
        for (size_t i = 0; i < capacity; ++i) bytes[i] = 0;
        return ESP_ERR_INVALID_SIZE;
    }
    output_bytes = writer.used;
    return ESP_OK;
}

} // namespace component_config_json
