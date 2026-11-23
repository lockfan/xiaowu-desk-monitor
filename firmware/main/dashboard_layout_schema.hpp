#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string_view>

namespace dashboard_layout {
constexpr size_t max_instances = 18;
constexpr size_t id_capacity = 65;
// The last byte of the former 24-byte kind array is now an explicit language
// code. Existing stored records used a zero-filled kind tail at this offset.
constexpr size_t kind_capacity = 23;
constexpr uint8_t grid_columns = 3;
constexpr uint8_t grid_rows = 6;
constexpr uint8_t schema_version = 1;
constexpr size_t max_replace_request_bytes = 512;
constexpr uint64_t fnv64_offset_basis = UINT64_C(14695981039346656037);
constexpr uint64_t fnv64_prime = UINT64_C(1099511628211);

struct Item {
    char id[id_capacity]{};
    char kind[kind_capacity]{};
    uint8_t language = 0; // 0: legacy/default Chinese, 1: Chinese, 2: English
    uint8_t column = 0; // 1-based H5 grid coordinate
    uint8_t row = 0;
    uint8_t columns = 0;
    uint8_t rows = 0;
    uint8_t enabled = 0;
};
static_assert(offsetof(Item, language) == 88 && offsetof(Item, column) == 89 && sizeof(Item) == 94,
              "layout-v1 persisted byte layout must remain compatible");

struct Snapshot {
    uint32_t revision = 0;
    uint8_t schema = 0;
    uint8_t count = 0;
    Item items[max_instances]{};
};
static_assert(sizeof(Snapshot) == 1700,
              "layout-v1 snapshot size changed; review persisted schema and resource budget");

// Language zero is the legacy layout: preserve the component's own setting.
inline bool effective_english(const Snapshot &snapshot, const char *id, bool fallback) {
    if (!id) return fallback;
    for (size_t i = 0; i < snapshot.count && i < max_instances; ++i) {
        const auto &item = snapshot.items[i];
        if (item.enabled && std::strcmp(item.id, id) == 0)
            return item.language == 0 ? fallback : item.language == 2;
    }
    return fallback;
}

inline bool valid_id(const char *value) {
    if (!value || !*value || std::strlen(value) >= id_capacity) return false;
    for (const unsigned char c : std::string_view(value))
        if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
              (c >= '0' && c <= '9') || c == '_' || c == '-')) return false;
    return true;
}

// Stable across layout order/restarts. Snapshot validation rejects a hash
// collision among IDs before a renderer can use this compact key.
inline uint64_t stable_instance_key(const char *value) {
    if (!valid_id(value)) return 0;
    uint64_t hash = fnv64_offset_basis;
    for (const unsigned char c : std::string_view(value)) {
        hash ^= c;
        hash *= fnv64_prime;
    }
    return hash ? hash : 1;
}

inline bool valid_kind(const char *value) {
    static constexpr const char *known[] = {
        "weather", "clock", "lunar_almanac", "agenda_today", "countdown_anniversary",
        "calendar", "bambu", "ai_usage", "gmail_unread", "daily_quote", "note"
    };
    if (!value || !*value || !std::memchr(value, '\0', kind_capacity)) return false;
    for (const char *kind : known) if (std::strcmp(value, kind) == 0) return true;
    return false;
}

inline bool valid_item(const Item &item) {
    if (!valid_id(item.id) || !valid_kind(item.kind) || item.column < 1 || item.row < 1 ||
        item.columns < 1 || item.rows < 1 || item.enabled > 1 || item.language > 2 ||
        unsigned(item.column) + item.columns - 1 > grid_columns ||
        unsigned(item.row) + item.rows - 1 > grid_rows) return false;
    return true;
}

inline bool valid_snapshot(const Snapshot &snapshot, bool enforce_single_clock = true) {
    if (snapshot.schema != schema_version || snapshot.count > max_instances || !snapshot.revision) return false;
    for (size_t i = 0; i < snapshot.count; ++i) {
        const Item &item = snapshot.items[i];
        if (!valid_item(item)) return false;
        for (size_t j = 0; j < i; ++j) {
            const Item &other = snapshot.items[j];
            if (enforce_single_clock && std::strcmp(item.kind, "clock") == 0 &&
                std::strcmp(other.kind, "clock") == 0) return false;
            if (item.enabled && other.enabled &&
                std::strcmp(item.kind, "agenda_today") == 0 &&
                std::strcmp(other.kind, "agenda_today") == 0) return false;
            if (std::strcmp(item.id, other.id) == 0) return false;
            if (stable_instance_key(item.id) == stable_instance_key(other.id)) return false;
            const bool overlap = item.column < unsigned(other.column) + other.columns &&
                unsigned(other.column) < unsigned(item.column) + item.columns &&
                item.row < unsigned(other.row) + other.rows &&
                unsigned(other.row) < unsigned(item.row) + item.rows;
            if (overlap) return false;
        }
    }
    return true;
}
} // namespace dashboard_layout
