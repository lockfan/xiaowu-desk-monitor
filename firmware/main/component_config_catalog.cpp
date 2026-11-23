#include "component_config_catalog.hpp"

#include <cmath>
#include <cstddef>
#include <cstring>
#include <limits>

namespace component_config {
namespace {

// Registry evidence and boundaries (review this list when H5 or a typed store changes):
// - Schema numbers and settings/credential field shapes mirror
//   h5/src/component-config-validation.ts. Max UTF-8 byte lengths and ASCII
//   credential limits also mirror that validator; credentials are ASCII there,
//   so JS character count equals byte count.
// - Per-kind instance ceilings mirror current typed-store capacities: weather,
//   clock and countdown_anniversary 18; bambu 9; daily_quote, agenda_today and
//   gmail_unread 1; ai_usage 9. Calendar/lunar have no typed-store ceiling, so
//   each uses the active-set ceiling 18; the manager separately enforces total<=18.
// - weather.locationMode is an H5 editing hint and is not part of the legacy
//   runtime record. Migration materializes the existing H5 absence fallback
//   (`city`) in the device-owned canonical schema.
// - H5 only checks date strings against YYYY-MM-DD. This validator intentionally
//   checks the same wire shape, not Gregorian calendar validity.
// - calendar and lunar_almanac have no typed stores or dedicated runtime tasks.
//   Their settings are manager-owned layout language projection only; calendar
//   accepts H5's optional zh/en language and lunar requires an empty object.
//   `note` and `forecast` are H5 layout-only kinds and are absent from this registry.
// - The settings and credentials limits below are public protocol limits, not a
//   claim that every runtime typed field has the same capacity. The concrete
//   adapter must verify conversion against its typed-store bounds before commit.
constexpr Descriptor DESCRIPTORS[] = {
    {"clock", 1, 18, true},
    {"weather", 1, 18, true},
    {"bambu", 3, 9, true},
    {"countdown_anniversary", 1, 18, true},
    {"daily_quote", 1, 1, true},
    {"agenda_today", 1, 1, true},
    {"gmail_unread", 2, 1, true},
    {"ai_usage", 2, 9, true},
    {"calendar", 1, 18, true},
    {"lunar_almanac", 1, 18, true},
};

void set_reason(const char **reason, const char *value) {
    if (reason) *reason = value;
}

bool object_has_unique_keys(const cJSON *object) {
    if (!cJSON_IsObject(object)) return false;
    for (const cJSON *left = object->child; left; left = left->next) {
        if (!left->string) return false;
        for (const cJSON *right = left->next; right; right = right->next)
            if (!right->string || std::strcmp(left->string, right->string) == 0) return false;
    }
    return true;
}

bool has_only_keys(const cJSON *object, const char *const *allowed, size_t count) {
    if (!object_has_unique_keys(object)) return false;
    for (const cJSON *item = object->child; item; item = item->next) {
        bool found = false;
        for (size_t i = 0; i < count; ++i) {
            if (std::strcmp(item->string, allowed[i]) == 0) { found = true; break; }
        }
        if (!found) return false;
    }
    return true;
}

bool valid_utf8(const unsigned char *s, size_t size) {
    size_t i = 0;
    while (i < size) {
        const unsigned char a = s[i++];
        if (a < 0x80) continue;
        uint32_t codepoint = 0;
        size_t tail = 0;
        if (a >= 0xC2 && a <= 0xDF) { codepoint = a & 0x1FU; tail = 1; }
        else if (a >= 0xE0 && a <= 0xEF) { codepoint = a & 0x0FU; tail = 2; }
        else if (a >= 0xF0 && a <= 0xF4) { codepoint = a & 0x07U; tail = 3; }
        else return false;
        if (tail > size - i) return false;
        for (size_t j = 0; j < tail; ++j) {
            const unsigned char b = s[i++];
            if ((b & 0xC0U) != 0x80U) return false;
            codepoint = (codepoint << 6U) | (b & 0x3FU);
        }
        if ((tail == 1 && codepoint < 0x80U) ||
            (tail == 2 && codepoint < 0x800U) ||
            (tail == 3 && codepoint < 0x10000U) ||
            codepoint > 0x10FFFFU || (codepoint >= 0xD800U && codepoint <= 0xDFFFU) ||
            codepoint < 0x20U || (codepoint >= 0x7FU && codepoint <= 0x9FU)) return false;
    }
    return true;
}

bool string_value(const cJSON *value, size_t max_bytes, bool nonempty = false) {
    if (!cJSON_IsString(value) || !value->valuestring) return false;
    const auto *bytes = reinterpret_cast<const unsigned char *>(value->valuestring);
    const size_t length = std::strlen(value->valuestring);
    if (length > max_bytes || (nonempty && length == 0) || !valid_utf8(bytes, length)) return false;
    for (size_t i = 0; i < length; ++i)
        if (bytes[i] < 0x20 || bytes[i] == 0x7F) return false;
    return true;
}

bool equals(const cJSON *value, const char *expected) {
    return cJSON_IsString(value) && value->valuestring && std::strcmp(value->valuestring, expected) == 0;
}

bool one_of(const cJSON *value, const char *const *values, size_t count) {
    for (size_t i = 0; i < count; ++i) if (equals(value, values[i])) return true;
    return false;
}

bool bool_value(const cJSON *value) { return cJSON_IsBool(value); }

bool finite_number(const cJSON *value, double minimum, double maximum) {
    return cJSON_IsNumber(value) && std::isfinite(value->valuedouble) &&
        value->valuedouble >= minimum && value->valuedouble <= maximum;
}

bool safe_nonnegative_integer(const cJSON *value) {
    constexpr double max_safe = 9007199254740991.0;
    return finite_number(value, 0.0, max_safe) && std::floor(value->valuedouble) == value->valuedouble;
}

bool date_text(const cJSON *value, bool allow_empty = false) {
    if (allow_empty && cJSON_IsString(value) && value->valuestring && value->valuestring[0] == '\0') return true;
    if (!string_value(value, 10) || std::strlen(value->valuestring) != 10) return false;
    const char *s = value->valuestring;
    for (size_t i = 0; i < 10; ++i) {
        if (i == 4 || i == 7) { if (s[i] != '-') return false; }
        else if (s[i] < '0' || s[i] > '9') return false;
    }
    return true; // H5 schema enforces the wire shape; calendar validity remains adapter-specific.
}

bool ipv4_text(const cJSON *value) {
    if (!string_value(value, 15, true)) return false;
    const char *s = value->valuestring;
    unsigned parts = 0;
    size_t i = 0;
    while (s[i]) {
        if (parts >= 4 || s[i] < '0' || s[i] > '9') return false;
        unsigned number = 0, digits = 0;
        while (s[i] >= '0' && s[i] <= '9') {
            number = number * 10 + static_cast<unsigned>(s[i++] - '0');
            if (++digits > 3 || number > 255) return false;
        }
        if (digits == 0) return false;
        ++parts;
        if (!s[i]) break;
        if (s[i++] != '.') return false;
    }
    return parts == 4;
}

bool settings_valid(const char *kind, const cJSON *settings) {
    static constexpr const char *LANGUAGES[] = {"default", "zh", "en"};
    static constexpr const char *QUOTE_LANGUAGES[] = {"zh", "en"};
    if (!object_has_unique_keys(settings)) return false;
    if (std::strcmp(kind, "clock") == 0) {
        static constexpr const char *KEYS[] = {"timeZone", "language"};
        return has_only_keys(settings, KEYS, 2) &&
            string_value(cJSON_GetObjectItemCaseSensitive(settings, "timeZone"), 80, true) &&
            one_of(cJSON_GetObjectItemCaseSensitive(settings, "language"), LANGUAGES, 3);
    }
    if (std::strcmp(kind, "weather") == 0) {
        static constexpr const char *KEYS[] = {"city", "latitude", "longitude", "coordinateSystem", "locationMode", "temperatureUnit", "language"};
        static constexpr const char *COORDS[] = {"WGS84", "GCJ02"};
        static constexpr const char *MODES[] = {"geo", "city"};
        static constexpr const char *UNITS[] = {"c", "f"};
        const cJSON *latitude = cJSON_GetObjectItemCaseSensitive(settings, "latitude");
        const cJSON *longitude = cJSON_GetObjectItemCaseSensitive(settings, "longitude");
        return has_only_keys(settings, KEYS, 7) &&
            string_value(cJSON_GetObjectItemCaseSensitive(settings, "city"), 80, true) &&
            finite_number(latitude, -90.0, 90.0) && finite_number(longitude, -180.0, 180.0) &&
            one_of(cJSON_GetObjectItemCaseSensitive(settings, "coordinateSystem"), COORDS, 2) &&
            one_of(cJSON_GetObjectItemCaseSensitive(settings, "locationMode"), MODES, 2) &&
            one_of(cJSON_GetObjectItemCaseSensitive(settings, "temperatureUnit"), UNITS, 2) &&
            one_of(cJSON_GetObjectItemCaseSensitive(settings, "language"), LANGUAGES, 3);
    }
    if (std::strcmp(kind, "bambu") == 0) {
        static constexpr const char *KEYS[] = {"name", "printerIp", "language"};
        static constexpr const char *LANG[] = {"zh", "en"};
        const cJSON *language = cJSON_GetObjectItemCaseSensitive(settings, "language");
        return has_only_keys(settings, KEYS, 3) &&
            string_value(cJSON_GetObjectItemCaseSensitive(settings, "name"), 32, true) &&
            ipv4_text(cJSON_GetObjectItemCaseSensitive(settings, "printerIp")) &&
            (!language || one_of(language, LANG, 2));
    }
    if (std::strcmp(kind, "countdown_anniversary") == 0) {
        static constexpr const char *KEYS[] = {"name", "date", "startDate", "repeat", "mode", "presetId", "icon", "language"};
        static constexpr const char *MODES[] = {"down", "up"};
        const cJSON *language = cJSON_GetObjectItemCaseSensitive(settings, "language");
        return has_only_keys(settings, KEYS, 8) &&
            string_value(cJSON_GetObjectItemCaseSensitive(settings, "name"), 48, true) &&
            date_text(cJSON_GetObjectItemCaseSensitive(settings, "date")) &&
            date_text(cJSON_GetObjectItemCaseSensitive(settings, "startDate")) &&
            bool_value(cJSON_GetObjectItemCaseSensitive(settings, "repeat")) &&
            one_of(cJSON_GetObjectItemCaseSensitive(settings, "mode"), MODES, 2) &&
            string_value(cJSON_GetObjectItemCaseSensitive(settings, "presetId"), 23) &&
            string_value(cJSON_GetObjectItemCaseSensitive(settings, "icon"), 15) &&
            (!language || one_of(language, LANGUAGES, 3));
    }
    if (std::strcmp(kind, "daily_quote") == 0) {
        static constexpr const char *KEYS[] = {"mode", "language", "custom"};
        static constexpr const char *MODES[] = {"auto", "custom"};
        const cJSON *custom = cJSON_GetObjectItemCaseSensitive(settings, "custom");
        if (!has_only_keys(settings, KEYS, 3) ||
            !one_of(cJSON_GetObjectItemCaseSensitive(settings, "mode"), MODES, 2) ||
            !one_of(cJSON_GetObjectItemCaseSensitive(settings, "language"), QUOTE_LANGUAGES, 2) ||
            !cJSON_IsArray(custom) || cJSON_GetArraySize(custom) > 5) return false;
        for (const cJSON *item = custom->child; item; item = item->next)
            if (!string_value(item, 80)) return false;
        return true;
    }
    if (std::strcmp(kind, "agenda_today") == 0) {
        static constexpr const char *KEYS[] = {"source", "privacy", "language", "items"};
        static constexpr const char *SOURCES[] = {"manual_http", "todoist", "dida365"};
        static constexpr const char *PRIORITIES[] = {"normal", "high"};
        const cJSON *items = cJSON_GetObjectItemCaseSensitive(settings, "items");
        if (!has_only_keys(settings, KEYS, 4) ||
            !one_of(cJSON_GetObjectItemCaseSensitive(settings, "source"), SOURCES, 3) ||
            !bool_value(cJSON_GetObjectItemCaseSensitive(settings, "privacy")) ||
            !one_of(cJSON_GetObjectItemCaseSensitive(settings, "language"), LANGUAGES, 3) ||
            !cJSON_IsArray(items) || cJSON_GetArraySize(items) > 20) return false;
        for (const cJSON *item = items->child; item; item = item->next) {
            static constexpr const char *ITEM_KEYS[] = {"id", "title", "dueDate", "dueTime", "priority", "completed", "completedAtUtc", "completedDate"};
            if (!has_only_keys(item, ITEM_KEYS, 8) ||
                !string_value(cJSON_GetObjectItemCaseSensitive(item, "id"), 32, true) ||
                !string_value(cJSON_GetObjectItemCaseSensitive(item, "title"), 48, true) ||
                !date_text(cJSON_GetObjectItemCaseSensitive(item, "dueDate")) ||
                !string_value(cJSON_GetObjectItemCaseSensitive(item, "dueTime"), 8) ||
                !one_of(cJSON_GetObjectItemCaseSensitive(item, "priority"), PRIORITIES, 2) ||
                !bool_value(cJSON_GetObjectItemCaseSensitive(item, "completed")) ||
                !safe_nonnegative_integer(cJSON_GetObjectItemCaseSensitive(item, "completedAtUtc")) ||
                !date_text(cJSON_GetObjectItemCaseSensitive(item, "completedDate"), true)) return false;
        }
        return true;
    }
    if (std::strcmp(kind, "gmail_unread") == 0 || std::strcmp(kind, "lunar_almanac") == 0)
        return cJSON_IsObject(settings) && settings->child == nullptr;
    if (std::strcmp(kind, "calendar") == 0) {
        static constexpr const char *KEYS[] = {"language"};
        static constexpr const char *CALENDAR_LANGUAGES[] = {"zh", "en"};
        const cJSON *language = cJSON_GetObjectItemCaseSensitive(settings, "language");
        return has_only_keys(settings, KEYS, 1) && (!language || one_of(language, CALENDAR_LANGUAGES, 2));
    }
    if (std::strcmp(kind, "ai_usage") == 0) {
        static constexpr const char *KEYS[] = {"provider", "language"};
        static constexpr const char *PROVIDERS[] = {"claude", "codex"};
        return has_only_keys(settings, KEYS, 2) &&
            one_of(cJSON_GetObjectItemCaseSensitive(settings, "provider"), PROVIDERS, 2) &&
            one_of(cJSON_GetObjectItemCaseSensitive(settings, "language"), LANGUAGES, 3);
    }
    return false;
}

bool ascii_token(const cJSON *value, size_t max_bytes, bool exact_eight = false) {
    if (!cJSON_IsString(value) || !value->valuestring) return false;
    const size_t length = std::strlen(value->valuestring);
    if (length == 0 || length > max_bytes || (exact_eight && length != 8)) return false;
    for (size_t i = 0; i < length; ++i) {
        const unsigned char c = static_cast<unsigned char>(value->valuestring[i]);
        if (c < 0x21 || c > 0x7E) return false;
        if (exact_eight && !((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'))) return false;
    }
    return true;
}

bool credential_operation(const cJSON *operation, size_t max_bytes, bool exact_eight = false,
                          bool allow_pending = false) {
    if (!object_has_unique_keys(operation)) return false;
    const cJSON *op = cJSON_GetObjectItemCaseSensitive(operation, "op");
    if (equals(op, "remove")) {
        static constexpr const char *KEYS[] = {"op"};
        return has_only_keys(operation, KEYS, 1);
    }
    if (equals(op, "set")) {
        static constexpr const char *KEYS[] = {"op", "value"};
        return has_only_keys(operation, KEYS, 2) && ascii_token(cJSON_GetObjectItemCaseSensitive(operation, "value"), max_bytes, exact_eight);
    }
    if (allow_pending && equals(op, "consume-pending")) {
        static constexpr const char *KEYS[] = {"op", "pendingId"};
        const cJSON *pending = cJSON_GetObjectItemCaseSensitive(operation, "pendingId");
        if (!has_only_keys(operation, KEYS, 2) || !string_value(pending, 64, true)) return false;
        const char *id = pending->valuestring;
        for (size_t i = 0; id[i]; ++i) {
            const char c = id[i];
            if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                  (c >= '0' && c <= '9') || c == '_' || c == '-')) return false;
        }
        return true;
    }
    return false;
}

} // namespace

const Descriptor *descriptor_for_kind(const char *kind) {
    if (!kind) return nullptr;
    for (const auto &descriptor : DESCRIPTORS)
        if (std::strcmp(kind, descriptor.kind) == 0) return &descriptor;
    return nullptr;
}

esp_err_t validate_settings(const char *kind, uint16_t schema,
                            const cJSON *settings, const char **reason) {
    set_reason(reason, nullptr);
    const Descriptor *descriptor = descriptor_for_kind(kind);
    if (!descriptor) { set_reason(reason, "kind-unsupported"); return ESP_ERR_NOT_SUPPORTED; }
    if (!descriptor->supported) { set_reason(reason, "kind-not-persisted-by-firmware"); return ESP_ERR_NOT_SUPPORTED; }
    if (schema != descriptor->schema) { set_reason(reason, "schema-unsupported"); return ESP_ERR_NOT_SUPPORTED; }
    if (!settings_valid(kind, settings)) { set_reason(reason, "settings-invalid"); return ESP_ERR_INVALID_ARG; }
    return ESP_OK;
}

esp_err_t validate_credentials(const char *kind, const cJSON *credentials,
                               const char **reason) {
    set_reason(reason, nullptr);
    if (!kind) { set_reason(reason, "kind-unsupported"); return ESP_ERR_NOT_SUPPORTED; }
    const Descriptor *descriptor = descriptor_for_kind(kind);
    if (!descriptor || !descriptor->supported) {
        set_reason(reason, descriptor ? "kind-not-persisted-by-firmware" : "kind-unsupported");
        return ESP_ERR_NOT_SUPPORTED;
    }
    if (!credentials) return ESP_OK;
    if (!object_has_unique_keys(credentials)) { set_reason(reason, "credentials-invalid"); return ESP_ERR_INVALID_ARG; }
    const size_t count = static_cast<size_t>(cJSON_GetArraySize(credentials));
    if (count > 4) { set_reason(reason, "credential-count-limit"); return ESP_ERR_INVALID_SIZE; }
    for (const cJSON *entry = credentials->child; entry; entry = entry->next) {
        if (!entry->string) { set_reason(reason, "credentials-invalid"); return ESP_ERR_INVALID_ARG; }
        bool valid = false;
        if (std::strcmp(kind, "bambu") == 0 && std::strcmp(entry->string, "accessCode") == 0)
            valid = credential_operation(entry, 8, true);
        else if (std::strcmp(kind, "gmail_unread") == 0 && std::strcmp(entry->string, "refreshToken") == 0)
            valid = credential_operation(entry, 512);
        else if (std::strcmp(kind, "agenda_today") == 0 && std::strcmp(entry->string, "todoistClientId") == 0)
            valid = credential_operation(entry, 96);
        else if (std::strcmp(kind, "agenda_today") == 0 && std::strcmp(entry->string, "todoistRefreshToken") == 0)
            valid = credential_operation(entry, 256);
        else if (std::strcmp(kind, "agenda_today") == 0 && std::strcmp(entry->string, "didaApiToken") == 0)
            valid = credential_operation(entry, 256);
        else if (std::strcmp(kind, "ai_usage") == 0 && std::strcmp(entry->string, "authJson") == 0)
            valid = credential_operation(entry, 0, false, true);
        if (!valid) { set_reason(reason, "credential-operation-invalid"); return ESP_ERR_INVALID_ARG; }
    }
    return ESP_OK;
}

} // namespace component_config
