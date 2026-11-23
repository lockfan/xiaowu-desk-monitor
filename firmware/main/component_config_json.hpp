#pragma once

#include <cstddef>
#include <cstdint>

#include "cJSON.h"
#include "esp_err.h"

namespace component_config_json {

constexpr size_t HARD_MAX_DEPTH = 8;

// One caller-owned arena owns every node, object key, and decoded string.
// No cJSON allocator hooks or ordinary heap allocations are used. Parsed DOMs
// are read-only; never pass them to cJSON_Delete(). release() zeroes the full
// PSRAM block before returning it.
class Arena {
public:
    Arena() = default;
    ~Arena() = default; // Explicit release is required so lifetime is visible.
    Arena(const Arena &) = delete;
    Arena &operator=(const Arena &) = delete;

    esp_err_t init(size_t capacity_bytes);
    // Clears all arena-owned bytes and reuses the same PSRAM allocation.
    void reset();
    void release();

    // Parses exactly one JSON value and rejects trailing non-whitespace bytes.
    // max_tokens counts values and object keys. max_depth must be 1..8.
    // All parse and DOM allocations use this arena; repeated calls may retain
    // multiple trees until release().
    cJSON *parse(const uint8_t *input, size_t input_bytes,
                 size_t max_tokens, size_t max_depth, esp_err_t &error);

    // Serializes one read-only cJSON tree into a caller-owned bounded buffer.
    // No heap allocation is used; strings are escaped and non-finite numbers
    // are rejected. `output_bytes` excludes a trailing NUL (none is written).
    esp_err_t serialize(const cJSON *root, uint8_t *output, size_t capacity,
                        size_t &output_bytes, size_t max_depth = HARD_MAX_DEPTH) const;

    // Bounded DOM builders for manager snapshots/candidates. The returned
    // nodes and strings share this arena and follow the same lifetime rules.
    cJSON *make_object();
    cJSON *make_array();
    cJSON *make_string(const char *value, size_t bytes);
    cJSON *make_number(double value);
    cJSON *make_bool(bool value);
    cJSON *make_null();
    bool append(cJSON *parent, cJSON *child,
                const char *object_key = nullptr, size_t key_bytes = 0);

    size_t capacity() const { return capacity_bytes_; }
    size_t used() const { return used_bytes_; }

private:
    void *allocate(size_t bytes, size_t alignment);
    bool owns_node(const cJSON *node) const;
    char *copy_string(const char *value, size_t bytes);
    cJSON *make_node(int type);
    bool append_owned(cJSON *parent, cJSON *child, char *owned_key);

    uint8_t *memory_ = nullptr;
    size_t capacity_bytes_ = 0;
    size_t used_bytes_ = 0;
};

} // namespace component_config_json
