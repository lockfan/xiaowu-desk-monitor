#pragma once

#include <stddef.h>

namespace agenda_json_stream {

// Bounded, allocation-free JSON validation pass. Object spans are reported only
// after that object validates; callers must discard candidate output if scan fails.
constexpr size_t kMaxDepth = 24;

struct ObjectSpan {
    size_t begin;
    size_t end;
    size_t depth;
};

enum class ValueKind : unsigned char { object, array, string, primitive };

struct ValueSpan {
    size_t begin;
    size_t end;
    size_t depth;
    size_t key_begin;
    size_t key_length;
    ValueKind kind;
};

struct Result {
    size_t objects = 0;
    size_t values = 0;
    size_t maximum_depth = 0;
};

class Scanner {
public:
    using ObjectCallback = bool (*)(void *, const ObjectSpan &);
    using ValueCallback = bool (*)(void *, const ValueSpan &);

    Scanner(const char *input, size_t length, ObjectCallback callback = nullptr, void *context = nullptr,
            ValueCallback value_callback = nullptr, void *value_context = nullptr)
        : input_(input), length_(length), callback_(callback), context_(context),
          value_callback_(value_callback), value_context_(value_context) {}

    bool scan(Result *result = nullptr) {
        if (!input_ || !length_) return false;
        skip_space();
        if (!parse_value(0, 0, 0)) return false;
        skip_space();
        if (position_ != length_) return false;
        if (result) *result = result_;
        return true;
    }

private:
    const char *input_;
    size_t length_;
    size_t position_ = 0;
    ObjectCallback callback_;
    void *context_;
    ValueCallback value_callback_;
    void *value_context_;
    Result result_{};

    char peek() const { return position_ < length_ ? input_[position_] : '\0'; }
    void skip_space() {
        while (position_ < length_ && (input_[position_] == ' ' || input_[position_] == '\t' ||
               input_[position_] == '\r' || input_[position_] == '\n')) ++position_;
    }
    bool consume(char c) {
        if (peek() != c) return false;
        ++position_;
        return true;
    }
    static bool hex(char c) {
        return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
    }
    bool parse_string() {
        if (!consume('"')) return false;
        while (position_ < length_) {
            const unsigned char c = static_cast<unsigned char>(input_[position_++]);
            if (c == '"') return true;
            if (c < 0x20) return false;
            if (c != '\\') continue;
            if (position_ >= length_) return false;
            const char escape = input_[position_++];
            if (escape == '"' || escape == '\\' || escape == '/' || escape == 'b' || escape == 'f' ||
                escape == 'n' || escape == 'r' || escape == 't') continue;
            if (escape != 'u' || length_ - position_ < 4) return false;
            for (size_t i = 0; i < 4; ++i) if (!hex(input_[position_++])) return false;
        }
        return false;
    }
    bool parse_number() {
        const size_t start = position_;
        consume('-');
        if (consume('0')) {
            if (peek() >= '0' && peek() <= '9') return false;
        } else {
            if (peek() < '1' || peek() > '9') return false;
            do { ++position_; } while (peek() >= '0' && peek() <= '9');
        }
        if (consume('.')) {
            if (peek() < '0' || peek() > '9') return false;
            do { ++position_; } while (peek() >= '0' && peek() <= '9');
        }
        if (peek() == 'e' || peek() == 'E') {
            ++position_;
            if (peek() == '+' || peek() == '-') ++position_;
            if (peek() < '0' || peek() > '9') return false;
            do { ++position_; } while (peek() >= '0' && peek() <= '9');
        }
        return position_ > start;
    }
    bool literal(const char *word) {
        for (size_t i = 0; word[i]; ++i) if (position_ >= length_ || input_[position_++] != word[i]) return false;
        return true;
    }
    bool report_value(size_t begin, size_t depth, size_t key_begin, size_t key_length, ValueKind kind) {
        if (!value_callback_) return true;
        const ValueSpan span{begin, position_, depth, key_begin, key_length, kind};
        return value_callback_(value_context_, span);
    }
    bool parse_value(size_t parent_depth, size_t key_begin, size_t key_length) {
        skip_space();
        if (position_ >= length_) return false;
        const size_t begin = position_;
        ++result_.values;
        ValueKind kind = ValueKind::primitive;
        bool valid = false;
        if (peek() == '{') { kind = ValueKind::object; valid = parse_object(parent_depth + 1); }
        else if (peek() == '[') { kind = ValueKind::array; valid = parse_array(parent_depth + 1); }
        else if (peek() == '"') { kind = ValueKind::string; valid = parse_string(); }
        else if (peek() == 't') valid = literal("true");
        else if (peek() == 'f') valid = literal("false");
        else if (peek() == 'n') valid = literal("null");
        else valid = parse_number();
        return valid && report_value(begin, parent_depth, key_begin, key_length, kind);
    }
    bool parse_object(size_t depth) {
        if (depth > kMaxDepth || !consume('{')) return false;
        if (depth > result_.maximum_depth) result_.maximum_depth = depth;
        const size_t begin = position_ - 1;
        skip_space();
        if (consume('}')) return report_object(begin, depth);
        for (;;) {
            skip_space();
            const size_t key_start = position_ + 1;
            if (!parse_string()) return false;
            const size_t key_end = position_ - 1;
            skip_space();
            if (!consume(':') || !parse_value(depth, key_start, key_end - key_start)) return false;
            skip_space();
            if (consume('}')) return report_object(begin, depth);
            if (!consume(',')) return false;
        }
    }
    bool parse_array(size_t depth) {
        if (depth > kMaxDepth || !consume('[')) return false;
        if (depth > result_.maximum_depth) result_.maximum_depth = depth;
        skip_space();
        if (consume(']')) return true;
        for (;;) {
            if (!parse_value(depth, 0, 0)) return false;
            skip_space();
            if (consume(']')) return true;
            if (!consume(',')) return false;
        }
    }
    bool report_object(size_t begin, size_t depth) {
        ++result_.objects;
        if (callback_) {
            const ObjectSpan span{begin, position_, depth};
            if (!callback_(context_, span)) return false;
        }
        return true;
    }
};

} // namespace agenda_json_stream
