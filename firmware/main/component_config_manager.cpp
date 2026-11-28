#include "component_config_manager.hpp"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include "component_config_catalog.hpp"
#include "component_config_json.hpp"
#include "component_config_store.hpp"
#include "component_storage.hpp"
#include "component_runtime.hpp"
#include "bambu_service.hpp"
#include "ai_usage_service.hpp"
#include "esp_heap_caps.h"
#include "esp_memory_utils.h"
#include "esp_mac.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

namespace component_config {
namespace {
constexpr size_t ARENA_BYTES = 192 * 1024;
constexpr size_t MAX_JSON_TOKENS = 2048;
constexpr size_t MAX_JSON_DEPTH = 8;
constexpr uint16_t SNAPSHOT_SCHEMA = 1;
constexpr char LOG_TAG[] = "component-config";

struct ManagerState {
    StaticSemaphore_t mutex_storage{};
    SemaphoreHandle_t mutex = xSemaphoreCreateMutexStatic(&mutex_storage);
    StaticSemaphore_t completion_storage{};
    SemaphoreHandle_t completion = xSemaphoreCreateBinaryStatic(&completion_storage);
    component_config_json::Arena arena{};
    component_config_json::Arena request_arena{};
    component_config_json::Arena validation_arena{};
    uint8_t *snapshot = nullptr;
    uint8_t *candidate = nullptr;
    uint8_t *work = nullptr;
    size_t snapshot_size = 0;
    size_t candidate_size = 0;
    uint32_t revision = 0;
    uint32_t layout_revision = 0;
    char device_id[18]{};
    char layout_state[12]{};
    bool ready = false;
    bool persisted = false;
    bool partial = false;
    esp_err_t work_result = ESP_FAIL;
    esp_err_t (*work_fn)(void *) = nullptr;
    void *work_arg = nullptr;
};
ManagerState manager;
StaticSemaphore_t mutation_storage;
SemaphoreHandle_t mutation_mutex = xSemaphoreCreateMutexStatic(&mutation_storage);

enum class WorkKind : uint8_t { Load, LoadCandidate, Commit };
struct WorkContext {
    WorkKind kind = WorkKind::Load;
    uint8_t *snapshot = nullptr;
    uint8_t *work = nullptr;
    size_t snapshot_size = 0;
    uint32_t revision = 0;
    bool found = false;
    bool candidate_buffer = false;
};
WorkContext work_context{};

void secure_clear(void *memory, size_t bytes) {
    volatile uint8_t *p = static_cast<volatile uint8_t *>(memory);
    while (bytes--) *p++ = 0;
}

bool is_string(const cJSON *value) { return cJSON_IsString(value) && value->valuestring; }
const cJSON *field(const cJSON *object, const char *name) {
    return cJSON_GetObjectItemCaseSensitive(const_cast<cJSON *>(object), name);
}
bool get_string(const cJSON *object, const char *name, char *out, size_t capacity) {
    const cJSON *value = field(object, name);
    if (!is_string(value) || !out || !capacity) return false;
    const size_t n = std::strlen(value->valuestring);
    if (n >= capacity) return false;
    std::memcpy(out, value->valuestring, n + 1);
    return true;
}
bool get_number(const cJSON *object, const char *name, double &out) {
    const cJSON *value = field(object, name);
    if (!cJSON_IsNumber(value) || !std::isfinite(value->valuedouble)) return false;
    out = value->valuedouble;
    return true;
}
bool get_bool(const cJSON *object, const char *name, bool &out) {
    const cJSON *value = field(object, name);
    if (!cJSON_IsBool(value)) return false;
    out = cJSON_IsTrue(value);
    return true;
}
bool layout_entry(const cJSON *item, dashboard_layout::Item &out);
bool only_fields(const cJSON *object, const char *const *names, size_t count);
bool unique_keys_recursive(const cJSON *node, size_t depth = 0);

uint64_t hash_bytes(uint64_t hash, const void *data, size_t bytes) {
    const auto *p = static_cast<const uint8_t *>(data);
    while (bytes--) { hash ^= *p++; hash *= UINT64_C(1099511628211); }
    return hash;
}
uint64_t hash_json(const cJSON *node, uint64_t hash = UINT64_C(14695981039346656037)) {
    if (!node) { const uint8_t zero = 0; return hash_bytes(hash, &zero, 1); }
    const int type = node->type & 0xFF;
    hash = hash_bytes(hash, &type, sizeof(type));
    if (node->string) hash = hash_bytes(hash, node->string, std::strlen(node->string) + 1);
    if (cJSON_IsString(node) && node->valuestring) hash = hash_bytes(hash, node->valuestring, std::strlen(node->valuestring) + 1);
    else if (cJSON_IsNumber(node)) hash = hash_bytes(hash, &node->valuedouble, sizeof(node->valuedouble));
    for (const cJSON *child = node->child; child; child = child->next) hash = hash_json(child, hash);
    return hash;
}
bool valid_request_id(const char *id) {
    if (!id || !*id || std::strlen(id) > 64) return false;
    for (size_t i = 0; id[i]; ++i) {
        const char c = id[i];
        if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
              (c >= '0' && c <= '9') || c == '_' || c == '-')) return false;
    }
    return true;
}
void hash_text(uint64_t hash, char out[17]) {
    std::snprintf(out, 17, "%016llX", static_cast<unsigned long long>(hash));
}

bool stored_credentials_valid(const char *kind, const cJSON *credentials) {
    if (!cJSON_IsObject(credentials) || !unique_keys_recursive(credentials)) return false;
    for (const cJSON *item = credentials->child; item; item = item->next) {
        const char *name = item->string;
        if (!name) return false;
        if (std::strcmp(kind, "bambu") == 0 && std::strcmp(name, "accessCode") == 0) {
            char value[9]{}; if (!get_string(credentials, name, value, sizeof(value)) || std::strlen(value) != 8) return false;
            for (const char c : value) { if (!c) break; if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'))) return false; }
        } else if (std::strcmp(kind, "gmail_unread") == 0 && (std::strcmp(name, "refreshToken") == 0)) {
            char value[513]{}; if (!get_string(credentials, name, value, sizeof(value))) return false;
            for (const unsigned char c : value) { if (!c) break; if (c < 0x20 || c > 0x7e) return false; }
        } else if (std::strcmp(kind, "gmail_unread") == 0 && std::strcmp(name, "generation") == 0) {
            double n = 0; if (!get_number(credentials, name, n) || n < 0 || n > UINT32_MAX || std::floor(n) != n) return false;
        } else if (std::strcmp(kind, "agenda_today") == 0 &&
            (std::strcmp(name, "todoistClientId") == 0 || std::strcmp(name, "todoistRefreshToken") == 0 || std::strcmp(name, "didaApiToken") == 0)) {
            char value[257]{}; if (!get_string(credentials, name, value, sizeof(value))) return false;
            const size_t maximum = std::strcmp(name, "todoistClientId") == 0 ? 96 : 256;
            if (std::strlen(value) > maximum) return false;
            for (const unsigned char c : value) { if (!c) break; if (c < 0x20 || c > 0x7e) return false; }
        } else if (std::strcmp(kind, "agenda_today") == 0 && std::strcmp(name, "manualStorePresent") == 0) {
            bool value = false; if (!get_bool(credentials, name, value)) return false;
        } else if (std::strcmp(kind, "agenda_today") == 0 &&
            (std::strcmp(name, "manualStoreRevision") == 0 || std::strcmp(name, "manualStoreConfigured") == 0 ||
             std::strcmp(name, "manualStoreSource") == 0 || std::strcmp(name, "manualStorePrivacy") == 0 ||
             std::strcmp(name, "manualStoreLanguage") == 0)) {
            double value = 0; if (!get_number(credentials, name, value) || value < 0 || value > UINT32_MAX || std::floor(value) != value) return false;
        } else if (std::strcmp(kind, "ai_usage") == 0 && std::strcmp(name, "refreshToken") == 0) {
            char value[AI_USAGE_REFRESH_TOKEN_MAX_BYTES + 1]{}; if (!get_string(credentials, name, value, sizeof(value))) return false;
            for (const unsigned char c : value) { if (!c) break; if (c < 0x21 || c > 0x7e) return false; }
        } else if (std::strcmp(kind, "ai_usage") == 0 && std::strcmp(name, "accountId") == 0) {
            char value[AI_USAGE_ACCOUNT_ID_MAX_BYTES + 1]{}; if (!get_string(credentials, name, value, sizeof(value))) return false;
            for (const unsigned char c : value) { if (!c) break; if (c < 0x21 || c > 0x7e) return false; }
        } else if (std::strcmp(kind, "ai_usage") == 0 && std::strcmp(name, "refreshIssuedAtUtc") == 0) {
            // The value is Unix seconds (currently about 1.8e9), not a small
            // enum. It is persisted as an integer and fits the device's
            // current uint32 timestamp contract.
            double value = 0; if (!get_number(credentials, name, value) || value < 0 ||
                value > UINT32_MAX || std::floor(value) != value) return false;
        } else return false;
    }
    return true;
}

bool add_node(component_config_json::Arena &arena, cJSON *parent, cJSON *child,
              const char *key = nullptr) {
    return child && arena.append(parent, child, key, key ? std::strlen(key) : 0);
}
bool add_string(component_config_json::Arena &arena, cJSON *parent,
                const char *key, const char *value) {
    if (!value) return false;
    return add_node(arena, parent, arena.make_string(value, std::strlen(value)), key);
}
bool add_number(component_config_json::Arena &arena, cJSON *parent,
                const char *key, double value) {
    return add_node(arena, parent, arena.make_number(value), key);
}
bool add_bool(component_config_json::Arena &arena, cJSON *parent,
              const char *key, bool value) {
    return add_node(arena, parent, arena.make_bool(value), key);
}
bool is_secret_name(const char *name) {
    static constexpr const char *names[] = {
        "accessCode", "refreshToken", "todoistClientId", "todoistRefreshToken",
        "didaApiToken", "accountId"
    };
    for (const char *candidate : names) if (std::strcmp(name, candidate) == 0) return true;
    return false;
}

bool unique_keys_recursive(const cJSON *node, size_t depth) {
    if (!node || depth > MAX_JSON_DEPTH) return false;
    if (cJSON_IsObject(node)) {
        for (const cJSON *left = node->child; left; left = left->next) {
            if (!left->string) return false;
            for (const cJSON *right = left->next; right; right = right->next)
                if (!right->string || std::strcmp(left->string, right->string) == 0) return false;
        }
    }
    for (const cJSON *child = node->child; child; child = child->next)
        if (!unique_keys_recursive(child, depth + 1)) return false;
    return true;
}

cJSON *clone_node(component_config_json::Arena &arena, const cJSON *source, size_t depth = 0) {
    if (!source || depth > MAX_JSON_DEPTH) return nullptr;
    cJSON *copy = nullptr;
    if (cJSON_IsObject(source)) copy = arena.make_object();
    else if (cJSON_IsArray(source)) copy = arena.make_array();
    else if (cJSON_IsString(source)) copy = arena.make_string(source->valuestring, std::strlen(source->valuestring));
    else if (cJSON_IsNumber(source)) copy = arena.make_number(source->valuedouble);
    else if (cJSON_IsBool(source)) copy = arena.make_bool(cJSON_IsTrue(source));
    else if (cJSON_IsNull(source)) copy = arena.make_null();
    if (!copy) return nullptr;
    for (const cJSON *child = source->child; child; child = child->next) {
        cJSON *child_copy = clone_node(arena, child, depth + 1);
        if (!child_copy || !arena.append(copy, child_copy, child->string,
                                         child->string ? std::strlen(child->string) : 0)) return nullptr;
    }
    return copy;
}

bool json_equal(const cJSON *a, const cJSON *b) {
    if (!a || !b) return a == b;
    if ((a->type & 0xFF) != (b->type & 0xFF)) return false;
    if (cJSON_IsString(a)) return a->valuestring && b->valuestring && std::strcmp(a->valuestring, b->valuestring) == 0;
    if (cJSON_IsNumber(a)) return a->valuedouble == b->valuedouble;
    if (cJSON_IsBool(a)) return cJSON_IsTrue(a) == cJSON_IsTrue(b);
    if (cJSON_IsNull(a)) return true;
    if (cJSON_IsObject(a)) {
        for (const cJSON *item = a->child; item; item = item->next)
            if (!item->string || !json_equal(item, field(b, item->string))) return false;
        for (const cJSON *item = b->child; item; item = item->next)
            if (!item->string || !field(a, item->string)) return false;
        return true;
    }
    if (cJSON_IsArray(a)) {
        const cJSON *left = a->child, *right = b->child;
        while (left && right) { if (!json_equal(left, right)) return false; left = left->next; right = right->next; }
        return !left && !right;
    }
    return false;
}

bool json_equal_except_key(const cJSON *a, const cJSON *b, const char *ignored_key) {
    if (!a || !b || !cJSON_IsObject(a) || !cJSON_IsObject(b) || !ignored_key) return false;
    for (const cJSON *item = a->child; item; item = item->next) {
        if (!item->string || std::strcmp(item->string, ignored_key) == 0) continue;
        if (!json_equal(item, field(b, item->string))) return false;
    }
    for (const cJSON *item = b->child; item; item = item->next) {
        if (!item->string || std::strcmp(item->string, ignored_key) == 0) continue;
        if (!field(a, item->string)) return false;
    }
    return true;
}

bool normalize_device_id(char out[18]) {
    uint8_t mac[6]{};
    // `device-state.deviceId` and the owner/activation identity use the
    // factory eFuse MAC. The Wi-Fi STA interface MAC may be derived with an
    // interface offset and would reject the H5's authoritative device ID.
    if (esp_efuse_mac_get_default(mac) != ESP_OK) return false;
    const int n = std::snprintf(out, 18, "%02X:%02X:%02X:%02X:%02X:%02X",
        mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    secure_clear(mac, sizeof(mac));
    return n == 17;
}
bool device_matches(const cJSON *request) {
    char id[18]{};
    bool ok = get_string(request, "deviceId", id, sizeof(id));
    if (ok) for (size_t i = 0; i < sizeof(manager.device_id); ++i) {
        char a = id[i], b = manager.device_id[i];
        if (a >= 'a' && a <= 'f') a = static_cast<char>(a - 'a' + 'A');
        if (b >= 'a' && b <= 'f') b = static_cast<char>(b - 'a' + 'A');
        if (a != b) { ok = false; break; }
        if (!b) break;
    }
    secure_clear(id, sizeof(id));
    return ok;
}

bool snapshot_valid(const uint8_t *bytes, size_t size, void *) {
    if (!manager.validation_arena.capacity() || !bytes || !size || size > store::MAX_SNAPSHOT_BYTES) return false;
    manager.validation_arena.reset();
    esp_err_t error = ESP_OK;
    cJSON *root = manager.validation_arena.parse(bytes, size, MAX_JSON_TOKENS, MAX_JSON_DEPTH, error);
    if (error != ESP_OK || !cJSON_IsObject(root) || !unique_keys_recursive(root)) return false;
    static constexpr const char *ROOT_KEYS[] = {"schema", "deviceId", "revision", "layoutRevision", "layoutState", "layout", "instances", "lastRequestId", "lastRequestHash", "lastRequestRevision"};
    if (!only_fields(root, ROOT_KEYS, sizeof(ROOT_KEYS) / sizeof(ROOT_KEYS[0]))) return false;
    double schema = 0, revision = 0, layout_revision = 0;
    char device[18]{}, state[12]{};
    const bool valid = get_number(root, "schema", schema) && schema == SNAPSHOT_SCHEMA &&
        get_number(root, "revision", revision) && revision >= 0 && revision <= UINT32_MAX && std::floor(revision) == revision &&
        get_number(root, "layoutRevision", layout_revision) && layout_revision >= 0 && layout_revision <= UINT32_MAX && std::floor(layout_revision) == layout_revision &&
        get_string(root, "deviceId", device, sizeof(device)) && std::strcmp(device, manager.device_id) == 0 &&
        get_string(root, "layoutState", state, sizeof(state)) &&
        (std::strcmp(state, "missing") == 0 || std::strcmp(state, "empty") == 0 || std::strcmp(state, "ready") == 0) &&
        cJSON_IsArray(field(root, "instances")) &&
        (cJSON_IsArray(field(root, "layout")) || cJSON_IsNull(field(root, "layout")));
    secure_clear(device, sizeof(device));
    if (!valid) return false;
    const cJSON *request_id = field(root, "lastRequestId");
    const cJSON *request_hash = field(root, "lastRequestHash");
    const cJSON *request_revision = field(root, "lastRequestRevision");
    if ((request_id || request_hash || request_revision) &&
        (!is_string(request_id) || !valid_request_id(request_id->valuestring) ||
         !is_string(request_hash) || std::strlen(request_hash->valuestring) != 16 ||
         !cJSON_IsNumber(request_revision) || request_revision->valuedouble < 0 ||
         request_revision->valuedouble > UINT32_MAX || std::floor(request_revision->valuedouble) != request_revision->valuedouble)) return false;
    if (request_id && request_revision->valuedouble > revision) return false;
    const cJSON *instances = field(root, "instances");
    if (cJSON_GetArraySize(const_cast<cJSON *>(instances)) > 18) return false;
    const cJSON *layout = field(root, "layout");
    size_t layout_count = 0;
    if (cJSON_IsArray(layout)) {
        for (const cJSON *entry = layout->child; entry; entry = entry->next) {
            dashboard_layout::Item parsed{};
            if (++layout_count > dashboard_layout::max_instances || !layout_entry(entry, parsed)) return false;
            for (const cJSON *previous = layout->child; previous != entry; previous = previous->next) {
                dashboard_layout::Item prior{};
                if (!layout_entry(previous, prior) || std::strcmp(prior.id, parsed.id) == 0) return false;
                const bool overlap = parsed.column < unsigned(prior.column) + prior.columns &&
                    prior.column < unsigned(parsed.column) + parsed.columns &&
                    parsed.row < unsigned(prior.row) + prior.rows && prior.row < unsigned(parsed.row) + parsed.rows;
                if (overlap) return false;
            }
        }
    }
    const size_t instance_total = static_cast<size_t>(cJSON_GetArraySize(const_cast<cJSON *>(instances)));
    if (cJSON_IsNull(layout)) {
        if (std::strcmp(state, "missing") != 0 || instance_total != 0) return false;
    } else if (layout_count != instance_total ||
        (layout_count == 0 && std::strcmp(state, "empty") != 0) ||
        (layout_count != 0 && std::strcmp(state, "ready") != 0)) return false;
    for (const cJSON *item = instances->child; item; item = item->next) {
        char kind[33]{}, id[65]{};
        double item_schema = 0, item_revision = 0;
        if (!cJSON_IsObject(item) || !get_string(item, "kind", kind, sizeof(kind)) ||
            !get_string(item, "id", id, sizeof(id)) || !get_number(item, "schema", item_schema) ||
            item_schema < 1 || item_schema > UINT16_MAX || std::floor(item_schema) != item_schema ||
            !get_number(item, "configRevision", item_revision) || item_revision < 1 || item_revision > UINT32_MAX ||
            std::floor(item_revision) != item_revision) {
            secure_clear(kind, sizeof(kind)); secure_clear(id, sizeof(id)); return false;
        }
        const cJSON *settings = field(item, "settings");
        const cJSON *credentials = field(item, "credentials");
        const esp_err_t settings_result = validate_settings(kind, static_cast<uint16_t>(item_schema), settings);
        const bool credentials_ok = stored_credentials_valid(kind, credentials);
        size_t same_kind = 0;
        for (const cJSON *other = instances->child; other; other = other->next) {
            char other_kind[33]{};
            if (get_string(other, "kind", other_kind, sizeof(other_kind)) && std::strcmp(other_kind, kind) == 0) ++same_kind;
        }
        const Descriptor *descriptor = descriptor_for_kind(kind);
        const bool field_valid = settings_result == ESP_OK && credentials_ok && descriptor && same_kind <= descriptor->max_instances;
        for (const cJSON *other = instances->child; other != item; other = other->next) {
            char prior_id[65]{};
            if (get_string(other, "id", prior_id, sizeof(prior_id)) && std::strcmp(prior_id, id) == 0) return false;
        }
        if (!field_valid) { secure_clear(kind, sizeof(kind)); secure_clear(id, sizeof(id)); return false; }
        if (cJSON_IsArray(layout)) {
            bool matched_layout = false;
            for (const cJSON *entry = layout->child; entry; entry = entry->next) {
                char layout_id[65]{}, layout_kind[dashboard_layout::kind_capacity]{};
                const bool valid_layout_strings = get_string(entry, "id", layout_id, sizeof(layout_id)) &&
                    get_string(entry, "kind", layout_kind, sizeof(layout_kind));
                if (valid_layout_strings && std::strcmp(layout_id, id) == 0 && std::strcmp(layout_kind, kind) == 0)
                    matched_layout = true;
                secure_clear(layout_id, sizeof(layout_id)); secure_clear(layout_kind, sizeof(layout_kind));
            }
            if (!matched_layout) return false;
        }
        secure_clear(kind, sizeof(kind)); secure_clear(id, sizeof(id));
    }
    return true;
}

esp_err_t store_work(void *opaque) {
    auto *ctx = static_cast<WorkContext *>(opaque);
    if (!ctx) return ESP_ERR_INVALID_ARG;
    if (ctx->kind == WorkKind::Load || ctx->kind == WorkKind::LoadCandidate)
        return store::load(ctx->snapshot, store::REQUIRED_BUFFER_BYTES, 1,
                           snapshot_valid, nullptr, ctx->snapshot_size, ctx->revision);
    return store::commit(ctx->snapshot, store::REQUIRED_BUFFER_BYTES,
                         ctx->work, store::REQUIRED_BUFFER_BYTES,
                         ctx->snapshot_size, snapshot_valid, nullptr, ctx->revision);
}
void store_work_complete(void *opaque, esp_err_t result) {
    auto *ctx = static_cast<WorkContext *>(opaque);
    manager.work_result = result;
    if (ctx) ctx->found = true;
    xSemaphoreGive(manager.completion);
}
esp_err_t run_store_work(WorkKind kind, size_t size = 0) {
    if (!manager.completion) return ESP_ERR_INVALID_STATE;
    (void)xSemaphoreTake(manager.completion, 0);
    work_context = {};
    work_context.kind = kind;
    work_context.snapshot = kind == WorkKind::LoadCandidate || kind == WorkKind::Commit
        ? manager.candidate : manager.snapshot;
    work_context.work = manager.work;
    work_context.snapshot_size = size;
    manager.work_result = ESP_FAIL;
    esp_err_t result = component::settings_work_submit_with_completion(
        &manager, store_work, store_work_complete, &work_context);
    if (result != ESP_OK) return result;
    if (xSemaphoreTake(manager.completion, portMAX_DELAY) != pdTRUE) return ESP_ERR_TIMEOUT;
    result = manager.work_result;
    if (result == ESP_OK) {
        if (kind == WorkKind::LoadCandidate) {
            manager.candidate_size = work_context.snapshot_size;
        } else if (kind == WorkKind::Load) {
            manager.snapshot_size = work_context.snapshot_size;
            manager.revision = work_context.revision;
        } else {
            manager.candidate_size = work_context.snapshot_size;
            manager.revision = work_context.revision;
        }
    }
    return result;
}
// Caller holds mutation_mutex and manager.mutex. Keep readers responsive while
// the settings worker commits/reads Flash; only the writer gate spans I/O.
esp_err_t persist_candidate_locked(size_t size, bool &durable_commit) {
    durable_commit = false;
    xSemaphoreGive(manager.mutex);
    esp_err_t result = run_store_work(WorkKind::Commit, size);
    durable_commit = result == ESP_OK;
    if (result == ESP_OK) result = run_store_work(WorkKind::LoadCandidate);
    if (xSemaphoreTake(manager.mutex, portMAX_DELAY) != pdTRUE) return ESP_ERR_TIMEOUT;
    return result;
}

const char *language_clock(ClockDateLanguage value) {
    switch (value) { case ClockDateLanguage::Chinese: return "zh"; case ClockDateLanguage::English: return "en"; default: return "default"; }
}
const char *language_weather(WeatherLanguage value) {
    switch (value) { case WeatherLanguage::Chinese: return "zh"; case WeatherLanguage::English: return "en"; default: return "default"; }
}
bool add_instance(component_config_json::Arena &arena, cJSON *instances,
                  const char *id, const char *kind, uint16_t schema,
                  cJSON *settings, cJSON *credentials = nullptr, uint32_t config_revision = 1) {
    cJSON *item = arena.make_object();
    if (!item || !add_string(arena, item, "id", id) || !add_string(arena, item, "kind", kind) ||
        !add_number(arena, item, "schema", schema) || !add_number(arena, item, "configRevision", config_revision) ||
        !add_node(arena, item, settings, "settings")) return false;
    if (!credentials) credentials = arena.make_object();
    return credentials && add_node(arena, item, credentials, "credentials") && add_node(arena, instances, item);
}

cJSON *make_settings(component_config_json::Arena &arena) { return arena.make_object(); }

template<class T>
T *allocate_psram(size_t count = 1) {
    if (!count || count > SIZE_MAX / sizeof(T)) return nullptr;
    return static_cast<T *>(heap_caps_calloc(count, sizeof(T), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
}

bool append_clock(component_config_json::Arena &arena, cJSON *instances,
                   const ClockDateConfig &config) {
    cJSON *settings = make_settings(arena);
    return settings && add_string(arena, settings, "timeZone", config.time_zone) &&
        add_string(arena, settings, "language", language_clock(config.language)) &&
        add_instance(arena, instances, config.id, "clock", 1, settings);
}
bool append_weather(component_config_json::Arena &arena, cJSON *instances,
                    const WeatherConfig &config) {
    cJSON *settings = make_settings(arena);
    const char *coordinates = config.coordinate_system == WeatherCoordinateSystem::Gcj02 ? "GCJ02" : "WGS84";
    const char *unit = config.temperature_unit == WeatherTemperatureUnit::Fahrenheit ? "f" : "c";
    return settings && add_string(arena, settings, "city", config.city) &&
        add_number(arena, settings, "latitude", static_cast<double>(config.latitude_e7) / 10000000.0) &&
        add_number(arena, settings, "longitude", static_cast<double>(config.longitude_e7) / 10000000.0) &&
        add_string(arena, settings, "coordinateSystem", coordinates) &&
        // locationMode was historically H5-only. The old H5 reader has always
        // used "city" when it is absent, so make that existing fallback
        // explicit in the canonical device-owned snapshot during migration.
        add_string(arena, settings, "locationMode", "city") &&
        add_string(arena, settings, "temperatureUnit", unit) &&
        add_string(arena, settings, "language", language_weather(config.language)) &&
        add_instance(arena, instances, config.id, "weather", 1, settings);
}
bool append_bambu(component_config_json::Arena &arena, cJSON *instances,
                  const BambuPrinterConfig &config) {
    cJSON *settings = make_settings(arena), *credentials = arena.make_object();
    const char *language = config.language == 1 ? "en" : "zh";
    if (config.access_code[0] && !add_string(arena, credentials, "accessCode", config.access_code)) return false;
    return settings && credentials && add_string(arena, settings, "name", config.name) &&
        add_string(arena, settings, "printerIp", config.printer_ip) &&
        add_string(arena, settings, "language", language) &&
        add_instance(arena, instances, config.id, "bambu", 3, settings, credentials);
}
bool append_countdown(component_config_json::Arena &arena, cJSON *instances,
                      const CountdownConfig &config) {
    cJSON *settings = make_settings(arena);
    const char *mode = config.count_up ? "up" : "down";
    return settings && add_string(arena, settings, "name", config.name) &&
        add_string(arena, settings, "date", config.date) &&
        add_string(arena, settings, "startDate", config.start_date) &&
        add_bool(arena, settings, "repeat", config.repeat) &&
        add_string(arena, settings, "mode", mode) &&
        add_string(arena, settings, "presetId", config.preset_id) &&
        add_string(arena, settings, "icon", config.icon_id) &&
        add_instance(arena, instances, config.id, "countdown_anniversary", 1, settings);
}
bool append_daily_quote(component_config_json::Arena &arena, cJSON *instances,
                        const DailyQuoteConfig &config) {
    cJSON *settings = make_settings(arena), *custom = arena.make_array();
    if (!settings || !custom || config.custom_count > DAILY_QUOTE_CUSTOM_MAX) return false;
    for (size_t i = 0; i < config.custom_count; ++i)
        if (!add_node(arena, custom, arena.make_string(config.custom[i], std::strlen(config.custom[i])))) return false;
    return add_string(arena, settings, "mode", config.mode == DailyQuoteMode::Custom ? "custom" : "auto") &&
        add_string(arena, settings, "language", config.language == DailyQuoteLanguage::English ? "en" : "zh") &&
        add_node(arena, settings, custom, "custom") &&
        add_instance(arena, instances, config.id, "daily_quote", 1, settings);
}

esp_err_t build_legacy_snapshot() {
    manager.arena.reset();
    cJSON *root = manager.arena.make_object();
    cJSON *instances = manager.arena.make_array();
    cJSON *layout = manager.arena.make_array();
    if (!root || !instances || !layout) return ESP_ERR_NO_MEM;
    bool partial = false;

    size_t count = 0;
    if (clock_date_component_export_legacy_configs(nullptr, 0, count) != ESP_OK || count > CLOCK_DATE_MAX_INSTANCES) return ESP_ERR_INVALID_STATE;
    if (count) {
        auto *values = allocate_psram<ClockDateConfig>(count);
        if (!values) return ESP_ERR_NO_MEM;
        esp_err_t result = clock_date_component_export_legacy_configs(values, count, count);
        for (size_t i = 0; result == ESP_OK && i < count; ++i) if (!append_clock(manager.arena, instances, values[i])) result = ESP_ERR_NO_MEM;
        secure_clear(values, sizeof(*values) * count); heap_caps_free(values);
        if (result != ESP_OK) return result;
    }
    count = 0;
    if (weather_component_export_legacy_configs(nullptr, 0, count) != ESP_OK || count > WEATHER_MAX_INSTANCES) return ESP_ERR_INVALID_STATE;
    if (count) {
        auto *values = allocate_psram<WeatherConfig>(count);
        if (!values) return ESP_ERR_NO_MEM;
        esp_err_t result = weather_component_export_legacy_configs(values, count, count);
        for (size_t i = 0; result == ESP_OK && i < count; ++i) {
            if (!append_weather(manager.arena, instances, values[i])) result = ESP_ERR_NO_MEM;
        }
        secure_clear(values, sizeof(*values) * count); heap_caps_free(values);
        if (result != ESP_OK) return result;
    }
    count = 0;
    if (bambu_component_export_legacy_configs(nullptr, 0, count) != ESP_OK || count > BAMBU_MAX_PRINTERS) return ESP_ERR_INVALID_STATE;
    if (count) {
        auto *values = allocate_psram<BambuPrinterConfig>(count);
        if (!values) return ESP_ERR_NO_MEM;
        esp_err_t result = bambu_component_export_legacy_configs(values, count, count);
        for (size_t i = 0; result == ESP_OK && i < count; ++i) if (!append_bambu(manager.arena, instances, values[i])) result = ESP_ERR_NO_MEM;
        secure_clear(values, sizeof(*values) * count); heap_caps_free(values);
        if (result != ESP_OK) return result;
    }
    count = 0;
    if (countdown_component_export_legacy_configs(nullptr, 0, count) != ESP_OK || count > COUNTDOWN_MAX_INSTANCES) return ESP_ERR_INVALID_STATE;
    if (count) {
        auto *values = allocate_psram<CountdownConfig>(count);
        if (!values) return ESP_ERR_NO_MEM;
        esp_err_t result = countdown_component_export_legacy_configs(values, count, count);
        for (size_t i = 0; result == ESP_OK && i < count; ++i) if (!append_countdown(manager.arena, instances, values[i])) result = ESP_ERR_NO_MEM;
        secure_clear(values, sizeof(*values) * count); heap_caps_free(values);
        if (result != ESP_OK) return result;
    }
    count = 0;
    if (daily_quote_component_export_legacy_configs(nullptr, 0, count) != ESP_OK || count > DAILY_QUOTE_MAX_INSTANCES) return ESP_ERR_INVALID_STATE;
    if (count) {
        auto *values = allocate_psram<DailyQuoteConfig>(count);
        if (!values) return ESP_ERR_NO_MEM;
        esp_err_t result = daily_quote_component_export_legacy_configs(values, count, count);
        for (size_t i = 0; result == ESP_OK && i < count; ++i) if (!append_daily_quote(manager.arena, instances, values[i])) result = ESP_ERR_NO_MEM;
        secure_clear(values, sizeof(*values) * count); heap_caps_free(values);
        if (result != ESP_OK) return result;
    }

    auto *agenda = allocate_psram<AgendaTodayLegacyExport>();
    if (!agenda) return ESP_ERR_NO_MEM;
    esp_err_t agenda_result = agenda_today_component_export_legacy(*agenda);
    if (agenda_result == ESP_OK || agenda_result == ESP_ERR_NOT_SUPPORTED) {
        if (agenda->config_present) {
            cJSON *settings = make_settings(manager.arena), *credentials = manager.arena.make_object();
            const char *source = agenda->settings.source == AgendaSourceMode::Todoist ? "todoist" :
                agenda->settings.source == AgendaSourceMode::Dida365 ? "dida365" : "manual_http";
            const char *language = agenda->settings.language == AgendaLanguage::Chinese ? "zh" :
                agenda->settings.language == AgendaLanguage::English ? "en" : "default";
            cJSON *items = manager.arena.make_array();
            bool ok = settings && credentials && items && add_string(manager.arena, settings, "source", source) &&
                add_bool(manager.arena, settings, "privacy", agenda->settings.privacy) &&
                add_string(manager.arena, settings, "language", language);
            for (size_t i = 0; ok && i < agenda->manual_item_count; ++i) {
                const auto &record = agenda->manual_items[i];
                cJSON *item = manager.arena.make_object();
                ok = item && add_string(manager.arena, item, "id", record.id) &&
                    add_string(manager.arena, item, "title", record.title) &&
                    add_string(manager.arena, item, "dueDate", record.due_date) &&
                    add_string(manager.arena, item, "dueTime", record.due_time) &&
                    add_string(manager.arena, item, "priority", record.highest_priority ? "high" : "normal") &&
                    add_bool(manager.arena, item, "completed", record.completed != 0) &&
                    add_number(manager.arena, item, "completedAtUtc", static_cast<double>(record.completed_at_utc)) &&
                    add_string(manager.arena, item, "completedDate", record.completed_date) &&
                    add_node(manager.arena, items, item);
            }
            ok = ok && add_node(manager.arena, settings, items, "items");
            if (agenda->credential_kind == AgendaLegacyCredentialKind::Todoist) {
                ok = ok && add_string(manager.arena, credentials, "todoistClientId", agenda->todoist_client_id);
                if (agenda->provider_token[0]) ok = ok && add_string(manager.arena, credentials, "todoistRefreshToken", agenda->provider_token);
            } else if (agenda->credential_kind == AgendaLegacyCredentialKind::Dida365) {
                if (agenda->provider_token[0]) ok = ok && add_string(manager.arena, credentials, "didaApiToken", agenda->provider_token);
            } else if (agenda->credential_kind == AgendaLegacyCredentialKind::UnsupportedUnclassified) {
                partial = true;
            }
            ok = ok && add_number(manager.arena, credentials, "manualStoreRevision", agenda->manual_store_revision) &&
                add_bool(manager.arena, credentials, "manualStorePresent", agenda->manual_store_present) &&
                add_number(manager.arena, credentials, "manualStoreConfigured", agenda->manual_store_configured) &&
                add_number(manager.arena, credentials, "manualStoreSource", agenda->manual_store_source) &&
                add_number(manager.arena, credentials, "manualStorePrivacy", agenda->manual_store_privacy) &&
                add_number(manager.arena, credentials, "manualStoreLanguage", agenda->manual_store_language);
            if (agenda->legacy_gateway_base_url[0]) partial = true;
            if (ok) ok = add_instance(manager.arena, instances, "agenda_today", "agenda_today", 1,
                                      settings, credentials, agenda->config_revision ? agenda->config_revision : 1);
            if (!ok) agenda_result = ESP_ERR_NO_MEM;
        }
    }
    secure_clear(agenda, sizeof(*agenda)); heap_caps_free(agenda);
    if (agenda_result != ESP_OK && agenda_result != ESP_ERR_NOT_SUPPORTED) return agenda_result;
    if (agenda_result == ESP_ERR_NOT_SUPPORTED) partial = true;

    auto *gmail = allocate_psram<GmailUnreadLegacyExport>();
    if (!gmail) return ESP_ERR_NO_MEM;
    esp_err_t gmail_result = gmail_unread_component_export_legacy(*gmail);
    if (gmail_result == ESP_OK && gmail->configured) {
        cJSON *settings = make_settings(manager.arena), *credentials = manager.arena.make_object();
        if (!settings || !credentials || !add_string(manager.arena, credentials, "refreshToken", gmail->refresh_token) ||
            !add_number(manager.arena, credentials, "generation", gmail->generation) ||
            !add_instance(manager.arena, instances, gmail->id, "gmail_unread", 2, settings, credentials,
                          gmail->settings_revision ? gmail->settings_revision : 1)) gmail_result = ESP_ERR_NO_MEM;
    }
    secure_clear(gmail, sizeof(*gmail)); heap_caps_free(gmail);
    if (gmail_result != ESP_OK) return gmail_result;

    auto *ai = allocate_psram<AiUsageLegacyExport>();
    if (!ai) return ESP_ERR_NO_MEM;
    esp_err_t ai_result = ai_usage_component_export_legacy(*ai);
    if (ai_result == ESP_OK && ai->count > AI_USAGE_MAX_INSTANCES) ai_result = ESP_ERR_INVALID_SIZE;
    for (size_t i = 0; ai_result == ESP_OK && i < ai->count; ++i) {
        const auto &record = ai->codex[i];
        cJSON *settings = make_settings(manager.arena), *credentials = manager.arena.make_object();
        if (!settings || !credentials || !add_string(manager.arena, settings, "provider", "codex") ||
            !add_string(manager.arena, settings, "language", record.language == AiUsageLanguage::Chinese ? "zh" :
                record.language == AiUsageLanguage::English ? "en" : "default") ||
            !add_string(manager.arena, credentials, "refreshToken", record.refresh_token) ||
            !add_string(manager.arena, credentials, "accountId", record.account_id) ||
            !add_number(manager.arena, credentials, "refreshIssuedAtUtc", static_cast<double>(record.refresh_issued_at_utc)) ||
            !add_instance(manager.arena, instances, record.id, "ai_usage", 2, settings, credentials,
                          record.revision ? record.revision : 1)) ai_result = ESP_ERR_NO_MEM;
    }
    secure_clear(ai, sizeof(*ai)); heap_caps_free(ai);
    if (ai_result != ESP_OK) return ai_result;

    auto *stored_layout = allocate_psram<dashboard_layout::Snapshot>();
    if (!stored_layout) return ESP_ERR_NO_MEM;
    esp_err_t layout_result = dashboard_layout::copy_snapshot(*stored_layout);
    if (layout_result != ESP_OK) { secure_clear(stored_layout, sizeof(*stored_layout)); heap_caps_free(stored_layout); return layout_result; }
    bool layout_missing = stored_layout->schema == 0 && stored_layout->count == 0;
    if (!layout_missing) {
        if (!dashboard_layout::valid_snapshot(*stored_layout, false)) partial = true;
        for (size_t i = 0; i < stored_layout->count && i < dashboard_layout::max_instances; ++i) {
            const auto &entry = stored_layout->items[i];
            const char *kind = entry.kind;
            const bool calendar_kind = std::strcmp(kind, "calendar") == 0;
            const bool lunar_kind = std::strcmp(kind, "lunar_almanac") == 0;
            const bool layout_only_kind = std::strcmp(kind, "note") == 0 || std::strcmp(kind, "forecast") == 0;
            if (layout_only_kind) partial = true;
            cJSON *item = manager.arena.make_object();
            const char *layout_language = entry.language == 1 ? "zh" : entry.language == 2 ? "en" : nullptr;
            bool ok = item && add_string(manager.arena, item, "id", entry.id) &&
                add_string(manager.arena, item, "kind", kind) &&
                add_number(manager.arena, item, "col", entry.column) && add_number(manager.arena, item, "row", entry.row) &&
                add_number(manager.arena, item, "w", entry.columns) && add_number(manager.arena, item, "h", entry.rows) &&
                add_bool(manager.arena, item, "enabled", entry.enabled != 0);
            if (ok && layout_language) ok = add_string(manager.arena, item, "language", layout_language);
            if (ok) ok = add_node(manager.arena, layout, item);
            // Calendar and lunar presets are currently layout-only at runtime,
            // but they still need canonical configuration records so a layout
            // round-trip and a save do not lose active instances.
            if (ok && (calendar_kind || lunar_kind)) {
                cJSON *settings = make_settings(manager.arena);
                ok = settings && add_instance(manager.arena, instances, entry.id,
                    calendar_kind ? "calendar" : "lunar_almanac", 1, settings);
            }
            if (!ok) { layout_result = ESP_ERR_NO_MEM; break; }
        }
    }
    secure_clear(stored_layout, sizeof(*stored_layout)); heap_caps_free(stored_layout);
    if (layout_result != ESP_OK) return layout_result;

    if (layout_missing && !partial && cJSON_GetArraySize(instances) == 0) {
        ClockDateConfig clock{};
        std::strcpy(clock.id, "default-clock");
        std::strcpy(clock.time_zone, "Asia/Shanghai");
        cJSON *item = manager.arena.make_object();
        if (!item || !append_clock(manager.arena, instances, clock) ||
            !add_string(manager.arena, item, "id", clock.id) ||
            !add_string(manager.arena, item, "kind", "clock") ||
            !add_number(manager.arena, item, "col", 1) ||
            !add_number(manager.arena, item, "row", 1) ||
            !add_number(manager.arena, item, "w", 1) ||
            !add_number(manager.arena, item, "h", 2) ||
            !add_bool(manager.arena, item, "enabled", true) ||
            !add_node(manager.arena, layout, item)) return ESP_ERR_NO_MEM;
        layout_missing = false;
    }
    const size_t instance_count = static_cast<size_t>(cJSON_GetArraySize(instances));
    const size_t layout_count = static_cast<size_t>(cJSON_GetArraySize(layout));
    if (instance_count > 18 || layout_count > 18) return ESP_ERR_INVALID_SIZE;
    // Layout/config identity must be complete before declaring the import ready.
    // A populated legacy store without a device layout has no safe placement
    // information. Surface it as partial/read-only instead of presenting an
    // empty authoritative layout that silently hides those records.
    if (layout_missing && instance_count != 0) partial = true;
    if (!layout_missing && instance_count != layout_count) partial = true;
    if (!layout_missing) for (const cJSON *instance = instances->child; instance; instance = instance->next) {
        char instance_id[65]{}, instance_kind[33]{};
        bool matched = false;
        if (!get_string(instance, "id", instance_id, sizeof(instance_id)) ||
            !get_string(instance, "kind", instance_kind, sizeof(instance_kind))) partial = true;
        for (const cJSON *entry = layout->child; entry; entry = entry->next) {
            char layout_id[65]{}, layout_kind[33]{};
            if (get_string(entry, "id", layout_id, sizeof(layout_id)) &&
                get_string(entry, "kind", layout_kind, sizeof(layout_kind)) &&
                std::strcmp(layout_id, instance_id) == 0 && std::strcmp(layout_kind, instance_kind) == 0) matched = true;
        }
        if (!matched) partial = true;
        secure_clear(instance_id, sizeof(instance_id)); secure_clear(instance_kind, sizeof(instance_kind));
    }
    const char *state = partial ? "partial" : layout_missing ? "missing" : layout_count ? "ready" : "empty";
    manager.layout_revision = 1;
    if (!add_number(manager.arena, root, "schema", SNAPSHOT_SCHEMA) ||
        !add_string(manager.arena, root, "deviceId", manager.device_id) ||
        !add_number(manager.arena, root, "revision", 1) ||
        !add_number(manager.arena, root, "layoutRevision", manager.layout_revision) ||
        !add_string(manager.arena, root, "layoutState", state) ||
        !((layout_missing || partial) ? add_node(manager.arena, root, manager.arena.make_null(), "layout") : add_node(manager.arena, root, layout, "layout")) ||
        !add_node(manager.arena, root, instances, "instances")) return ESP_ERR_NO_MEM;
    size_t serialized = 0;
    esp_err_t result = manager.arena.serialize(root, manager.snapshot,
        store::REQUIRED_BUFFER_BYTES, serialized, MAX_JSON_DEPTH);
    if (result != ESP_OK) return result;
    if (serialized > store::MAX_SNAPSHOT_BYTES) return ESP_ERR_INVALID_SIZE;
    manager.snapshot_size = serialized;
    manager.revision = 1;
    manager.partial = partial;
    std::strncpy(manager.layout_state, state, sizeof(manager.layout_state) - 1);
    return ESP_OK;
}

bool only_fields(const cJSON *object, const char *const *names, size_t count) {
    if (!cJSON_IsObject(object) || !unique_keys_recursive(object)) return false;
    for (const cJSON *item = object->child; item; item = item->next) {
        bool matched = false;
        for (size_t i = 0; i < count; ++i) if (std::strcmp(item->string, names[i]) == 0) matched = true;
        if (!matched) return false;
    }
    return true;
}

esp_err_t parse_snapshot_locked(cJSON *&root) {
    root = nullptr;
    if (!manager.ready || !manager.snapshot || !manager.snapshot_size) return ESP_ERR_INVALID_STATE;
    manager.arena.reset();
    esp_err_t error = ESP_OK;
    root = manager.arena.parse(manager.snapshot, manager.snapshot_size,
                               MAX_JSON_TOKENS, MAX_JSON_DEPTH, error);
    return error;
}

bool encode_clock(const cJSON *item, ClockDateConfig &out) {
    if (!get_string(item, "id", out.id, sizeof(out.id))) return false;
    const cJSON *settings = field(item, "settings");
    char language[12]{};
    if (!get_string(settings, "timeZone", out.time_zone, sizeof(out.time_zone)) ||
        !get_string(settings, "language", language, sizeof(language))) return false;
    out.language = std::strcmp(language, "zh") == 0 ? ClockDateLanguage::Chinese :
        std::strcmp(language, "en") == 0 ? ClockDateLanguage::English : ClockDateLanguage::Default;
    return true;
}
bool encode_weather(const cJSON *item, WeatherConfig &out) {
    const cJSON *settings = field(item, "settings");
    char coord[8]{}, unit[4]{}, language[12]{};
    double lat = 0, lon = 0;
    if (!get_string(item, "id", out.id, sizeof(out.id)) ||
        !get_string(settings, "city", out.city, sizeof(out.city)) ||
        !get_number(settings, "latitude", lat) || !get_number(settings, "longitude", lon) ||
        !get_string(settings, "coordinateSystem", coord, sizeof(coord)) ||
        !get_string(settings, "temperatureUnit", unit, sizeof(unit)) ||
        !get_string(settings, "language", language, sizeof(language))) return false;
    out.latitude_e7 = static_cast<int32_t>(std::llround(lat * 10000000.0));
    out.longitude_e7 = static_cast<int32_t>(std::llround(lon * 10000000.0));
    out.coordinate_system = std::strcmp(coord, "GCJ02") == 0 ? WeatherCoordinateSystem::Gcj02 : WeatherCoordinateSystem::Wgs84;
    out.temperature_unit = std::strcmp(unit, "f") == 0 ? WeatherTemperatureUnit::Fahrenheit : WeatherTemperatureUnit::Celsius;
    out.language = std::strcmp(language, "zh") == 0 ? WeatherLanguage::Chinese :
        std::strcmp(language, "en") == 0 ? WeatherLanguage::English : WeatherLanguage::Default;
    return true;
}
bool encode_bambu(const cJSON *item, BambuPrinterConfig &out) {
    const cJSON *settings = field(item, "settings"), *credentials = field(item, "credentials");
    char language[8]{};
    if (!get_string(item, "id", out.id, sizeof(out.id)) || !get_string(settings, "name", out.name, sizeof(out.name)) ||
        !get_string(settings, "printerIp", out.printer_ip, sizeof(out.printer_ip))) return false;
    if (!get_string(settings, "language", language, sizeof(language))) std::strcpy(language, "zh");
    out.language = std::strcmp(language, "en") == 0 ? 1 : 0;
    const cJSON *secret = field(credentials, "accessCode");
    if (secret && !get_string(credentials, "accessCode", out.access_code, sizeof(out.access_code))) return false;
    return true;
}
bool encode_countdown(const cJSON *item, CountdownConfig &out) {
    const cJSON *settings = field(item, "settings");
    char mode[8]{};
    bool repeat = false;
    if (!get_string(item, "id", out.id, sizeof(out.id)) || !get_string(settings, "name", out.name, sizeof(out.name)) ||
        !get_string(settings, "date", out.date, sizeof(out.date)) || !get_string(settings, "startDate", out.start_date, sizeof(out.start_date)) ||
        !get_string(settings, "presetId", out.preset_id, sizeof(out.preset_id)) || !get_string(settings, "icon", out.icon_id, sizeof(out.icon_id)) ||
        !get_string(settings, "mode", mode, sizeof(mode)) || !get_bool(settings, "repeat", repeat)) return false;
    out.repeat = repeat; out.count_up = std::strcmp(mode, "up") == 0;
    return true;
}
bool encode_daily_quote(const cJSON *item, DailyQuoteConfig &out) {
    const cJSON *settings = field(item, "settings"), *custom = field(settings, "custom");
    char mode[12]{}, language[8]{};
    if (!get_string(item, "id", out.id, sizeof(out.id)) || !get_string(settings, "mode", mode, sizeof(mode)) ||
        !get_string(settings, "language", language, sizeof(language)) || !cJSON_IsArray(custom) ||
        cJSON_GetArraySize(const_cast<cJSON *>(custom)) > DAILY_QUOTE_CUSTOM_MAX) return false;
    out.mode = std::strcmp(mode, "custom") == 0 ? DailyQuoteMode::Custom : DailyQuoteMode::Automatic;
    out.language = std::strcmp(language, "en") == 0 ? DailyQuoteLanguage::English : DailyQuoteLanguage::Chinese;
    for (const cJSON *value = custom->child; value; value = value->next) {
        if (out.custom_count >= DAILY_QUOTE_CUSTOM_MAX || !cJSON_IsString(value) || !value->valuestring ||
            std::strlen(value->valuestring) >= sizeof(out.custom[0])) return false;
        std::strcpy(out.custom[out.custom_count++], value->valuestring);
    }
    return true;
}

const cJSON *find_instance(cJSON *root, const char *kind, const char *id) {
    const cJSON *instances = field(root, "instances");
    for (const cJSON *item = instances ? instances->child : nullptr; item; item = item->next) {
        char candidate_kind[33]{}, candidate_id[65]{};
        if (get_string(item, "kind", candidate_kind, sizeof(candidate_kind)) &&
            get_string(item, "id", candidate_id, sizeof(candidate_id)) &&
            std::strcmp(kind, candidate_kind) == 0 && (!id || std::strcmp(id, candidate_id) == 0)) return item;
    }
    return nullptr;
}
const cJSON *find_instance_by_id(const cJSON *instances, const char *id) {
    for (const cJSON *item = instances ? instances->child : nullptr; item; item = item->next) {
        char candidate[65]{};
        if (get_string(item, "id", candidate, sizeof(candidate)) && std::strcmp(id, candidate) == 0) return item;
    }
    return nullptr;
}
const cJSON *find_change_by_id(const cJSON *changes, const char *id) {
    for (const cJSON *item = changes ? changes->child : nullptr; item; item = item->next) {
        char candidate[65]{};
        if (get_string(item, "id", candidate, sizeof(candidate)) && std::strcmp(id, candidate) == 0) return item;
    }
    return nullptr;
}

bool valid_layout_request(const cJSON *layout, const cJSON *instances, size_t &layout_count) {
    layout_count = 0;
    if (!cJSON_IsArray(layout) || cJSON_GetArraySize(const_cast<cJSON *>(layout)) > 18) return false;
    uint32_t occupied = 0;
    for (const cJSON *item = layout->child; item; item = item->next) {
        static constexpr const char *KEYS[] = {"id", "kind", "col", "row", "w", "h", "enabled", "language"};
        dashboard_layout::Item decoded{};
        if (!only_fields(item, KEYS, 8) || !layout_entry(item, decoded)) return false;
        const cJSON *instance = find_instance_by_id(instances, decoded.id);
        char actual_kind[33]{};
        if (!instance || !get_string(instance, "kind", actual_kind, sizeof(actual_kind)) ||
            std::strcmp(actual_kind, decoded.kind) != 0) return false;
        for (const cJSON *prior = layout->child; prior != item; prior = prior->next) {
            dashboard_layout::Item previous{};
            if (!layout_entry(prior, previous) || std::strcmp(previous.id, decoded.id) == 0) return false;
        }
        for (unsigned y = decoded.row; y < unsigned(decoded.row) + decoded.rows; ++y)
            for (unsigned x = decoded.column; x < unsigned(decoded.column) + decoded.columns; ++x) {
                const unsigned bit = (y - 1) * dashboard_layout::grid_columns + (x - 1);
                const uint32_t mask = 1u << bit;
                if (occupied & mask) return false;
                occupied |= mask;
            }
        ++layout_count;
    }
    return layout_count == static_cast<size_t>(cJSON_GetArraySize(const_cast<cJSON *>(instances)));
}

bool make_credentials(component_config_json::Arena &arena, const char *kind,
                      const cJSON *existing, const cJSON *operations,
                      const ai_usage_service::PendingCredentialCommit *pending,
                      cJSON *&out) {
    out = arena.make_object();
    if (!out) return false;
    const cJSON *auth = std::strcmp(kind, "ai_usage") == 0 ? field(operations, "authJson") : nullptr;
    const cJSON *auth_op = field(auth, "op");
    const bool consume_pending = is_string(auth_op) && std::strcmp(auth_op->valuestring, "consume-pending") == 0;
    if (consume_pending) {
        if (!pending || !pending->refresh_token[0] || (!pending->claude && !pending->account_id[0])) return false;
        for (const cJSON *entry = existing ? existing->child : nullptr; entry; entry = entry->next) {
            if (!entry->string || std::strcmp(entry->string, "refreshToken") == 0 ||
                std::strcmp(entry->string, "accountId") == 0 ||
                std::strcmp(entry->string, "refreshIssuedAtUtc") == 0) continue;
            cJSON *copy = clone_node(arena, entry);
            if (!copy || !add_node(arena, out, copy, entry->string)) return false;
        }
        return add_string(arena, out, "refreshToken", pending->refresh_token) &&
            add_string(arena, out, "accountId", pending->account_id) &&
            add_number(arena, out, "refreshIssuedAtUtc",
                       static_cast<double>(pending->refresh_issued_at_utc));
    }
    auto apply_operation = [&](const cJSON *entry) -> bool {
        if (!entry || !entry->string || !cJSON_IsObject(entry)) return false;
        const cJSON *op = field(entry, "op");
        if (!is_string(op)) return false;
        if (std::strcmp(op->valuestring, "remove") == 0) return true;
        if (std::strcmp(op->valuestring, "set") == 0) {
            const cJSON *value = field(entry, "value");
            return is_string(value) && add_string(arena, out, entry->string, value->valuestring);
        }
        return false;
    };
    for (const cJSON *entry = existing ? existing->child : nullptr; entry; entry = entry->next) {
        if (std::strcmp(kind, "ai_usage") == 0) {
            const cJSON *auth = field(operations, "authJson");
            const cJSON *auth_op = field(auth, "op");
            if (is_string(auth_op) && std::strcmp(auth_op->valuestring, "remove") == 0) continue;
        }
        const cJSON *change = entry->string ? field(operations, entry->string) : nullptr;
        if (change) {
            const cJSON *op = field(change, "op");
            if (!op || !is_string(op)) return false;
            if (std::strcmp(op->valuestring, "remove") == 0) continue;
            if (std::strcmp(op->valuestring, "set") == 0) {
                const cJSON *value = field(change, "value");
                if (!is_string(value) || !add_string(arena, out, entry->string, value->valuestring)) return false;
                continue;
            }
        }
        cJSON *copy = clone_node(arena, entry);
        if (!copy || !add_node(arena, out, copy, entry->string)) return false;
    }
    for (const cJSON *entry = operations ? operations->child : nullptr; entry; entry = entry->next) {
        if (std::strcmp(kind, "ai_usage") == 0 && entry->string && std::strcmp(entry->string, "authJson") == 0) {
            const cJSON *auth_op = field(entry, "op");
            if (is_string(auth_op) && std::strcmp(auth_op->valuestring, "remove") == 0) continue;
            return false;
        }
        if (!entry->string || (existing && field(existing, entry->string))) continue;
        if (!apply_operation(entry)) return false;
    }
    (void)kind;
    return true;
}

bool make_upsert_instance(component_config_json::Arena &arena, const cJSON *change,
                          const cJSON *existing,
                          const ai_usage_service::PendingCredentialCommit *pending,
                          cJSON *&out, bool &changed) {
    char id[65]{}, kind[33]{};
    double schema = 0, old_revision = 0;
    if (!get_string(change, "id", id, sizeof(id)) || !get_string(change, "kind", kind, sizeof(kind)) ||
        !get_number(change, "schema", schema)) return false;
    const cJSON *settings = field(change, "settings"), *ops = field(change, "credentials");
    const esp_err_t valid_settings = validate_settings(kind, static_cast<uint16_t>(schema), settings);
    const esp_err_t valid_credentials = validate_credentials(kind, ops);
    if (valid_settings != ESP_OK || valid_credentials != ESP_OK) return false;
    if (std::strcmp(kind, "ai_usage") == 0) {
        char provider[16]{};
        if (!get_string(settings, "provider", provider, sizeof(provider))) return false;
        const bool claude = std::strcmp(provider, "claude") == 0;
        const cJSON *auth = field(ops, "authJson");
        const cJSON *auth_op = field(auth, "op");
        if (is_string(auth_op) && std::strcmp(auth_op->valuestring, "consume-pending") == 0) {
            char language[12]{};
            const char *pending_language = pending && pending->language == AiUsageLanguage::Chinese ? "zh" :
                pending && pending->language == AiUsageLanguage::English ? "en" : "default";
            if (!pending || claude != pending->claude || std::strcmp(id, pending->instance_id) != 0 ||
                !get_string(settings, "language", language, sizeof(language)) ||
                std::strcmp(language, pending_language) != 0) return false;
        } else {
            char previous_provider[16]{};
            if (existing && (!get_string(field(existing, "settings"), "provider", previous_provider, sizeof(previous_provider)) ||
                std::strcmp(provider, previous_provider) != 0)) return false;
            if (claude && !existing) return false;
        }
    }
    for (const cJSON *credential = ops ? ops->child : nullptr; credential; credential = credential->next) {
        if (std::strcmp(kind, "ai_usage") == 0 && credential->string &&
            std::strcmp(credential->string, "authJson") == 0) {
            const cJSON *operation = field(credential, "op");
            if (is_string(operation) && std::strcmp(operation->valuestring, "consume-pending") == 0 &&
                (!pending || std::strcmp(id, pending->instance_id) != 0)) return false;
        }
    }
    cJSON *new_settings = clone_node(arena, settings);
    cJSON *new_credentials = nullptr;
    if (!new_settings || !make_credentials(arena, kind,
            existing ? field(existing, "credentials") : nullptr, ops, pending, new_credentials)) return false;
    changed = !existing || !json_equal(field(existing, "settings"), new_settings) ||
              !json_equal(field(existing, "credentials"), new_credentials);
    bool runtime_changed = changed;
    if (existing && std::strcmp(kind, "ai_usage") == 0 &&
        json_equal(field(existing, "credentials"), new_credentials) &&
        json_equal_except_key(field(existing, "settings"), new_settings, "language")) {
        // Language changes only the presentation. Keep the Codex data revision
        // stable so the last successful usage snapshot remains readable.
        runtime_changed = false;
    }
    uint32_t next = 1;
    if (!existing && std::strcmp(kind, "ai_usage") == 0) {
        // A removed AI instance may still have an in-flight request. Never reuse its revision.
        if (manager.revision == UINT32_MAX) return false;
        next = manager.revision + 1U;
    }
    if (existing && get_number(existing, "configRevision", old_revision)) {
        if (old_revision >= UINT32_MAX) return false;
        next = static_cast<uint32_t>(old_revision) + (runtime_changed ? 1U : 0U);
    }
    if (std::strcmp(kind, "gmail_unread") == 0) {
        const cJSON *old_credentials = existing ? field(existing, "credentials") : nullptr;
        const cJSON *old_token = field(old_credentials, "refreshToken");
        const cJSON *new_token = field(new_credentials, "refreshToken");
        const bool token_changed = !is_string(old_token) || !is_string(new_token) ||
                                   std::strcmp(old_token->valuestring, new_token->valuestring) != 0;
        if (token_changed) {
            // The Gmail runtime uses this generation to invalidate its access-token
            // cache and unread snapshot after unified-config credential changes.
            cJSON *versioned_credentials = arena.make_object();
            if (!versioned_credentials) return false;
            for (const cJSON *entry = new_credentials->child; entry; entry = entry->next) {
                if (entry->string && std::strcmp(entry->string, "generation") == 0) continue;
                cJSON *copy = clone_node(arena, entry);
                if (!copy || !add_node(arena, versioned_credentials, copy, entry->string)) return false;
            }
            if (!add_number(arena, versioned_credentials, "generation", next)) return false;
            new_credentials = versioned_credentials;
            changed = !existing || !json_equal(field(existing, "settings"), new_settings) ||
                      !json_equal(field(existing, "credentials"), new_credentials);
            if (existing && get_number(existing, "configRevision", old_revision))
                next = static_cast<uint32_t>(old_revision) + (changed ? 1U : 0U);
        }
    }
    out = arena.make_object();
    if (!out || !add_string(arena, out, "id", id) || !add_string(arena, out, "kind", kind) ||
        !add_number(arena, out, "schema", schema) || !add_node(arena, out, new_settings, "settings") ||
        !add_node(arena, out, new_credentials, "credentials")) return false;
    if (!add_number(arena, out, "configRevision", next)) return false;
    secure_clear(id, sizeof(id)); secure_clear(kind, sizeof(kind));
    return true;
}

esp_err_t build_submit_candidate(const cJSON *request_root, const char *request_id,
                                 const char *request_hash, uint32_t next_revision,
                                 uint32_t &next_layout_revision, bool &semantic_changed,
                                 const ai_usage_service::PendingCredentialCommit *pending,
                                 uint32_t &pending_config_revision) {
    semantic_changed = false;
    pending_config_revision = 0;
    if (manager.partial) return ESP_ERR_NOT_SUPPORTED;
    cJSON *current = nullptr;
    esp_err_t result = parse_snapshot_locked(current);
    if (result != ESP_OK) return result;
    const cJSON *old_instances = field(current, "instances");
    const cJSON *changes = field(request_root, "changes");
    const cJSON *layout = field(request_root, "layout");
    if (!cJSON_IsArray(changes) || cJSON_GetArraySize(const_cast<cJSON *>(changes)) > 18) return ESP_ERR_INVALID_SIZE;
    for (const cJSON *change = changes->child; change; change = change->next) {
        char id[65]{}, kind[33]{}, op[16]{};
        if (!cJSON_IsObject(change) || !get_string(change, "id", id, sizeof(id)) ||
            !get_string(change, "kind", kind, sizeof(kind)) || !get_string(change, "op", op, sizeof(op)) ||
            !valid_request_id(id)) return ESP_ERR_INVALID_ARG;
        for (const cJSON *prior = changes->child; prior != change; prior = prior->next) {
            char prior_id[65]{};
            if (get_string(prior, "id", prior_id, sizeof(prior_id)) && std::strcmp(id, prior_id) == 0) return ESP_ERR_INVALID_ARG;
        }
        const cJSON *existing = find_instance_by_id(old_instances, id);
        char old_kind[33]{};
        if (existing && !get_string(existing, "kind", old_kind, sizeof(old_kind))) return ESP_ERR_INVALID_STATE;
        if (std::strcmp(op, "remove") == 0) {
            static constexpr const char *KEYS[] = {"op", "id", "kind"};
            const Descriptor *descriptor = descriptor_for_kind(kind);
            if (!only_fields(change, KEYS, 3) || !descriptor || !descriptor->supported || !existing ||
                std::strcmp(old_kind, kind) != 0) return ESP_ERR_INVALID_ARG;
            semantic_changed = true;
        } else if (std::strcmp(op, "upsert") == 0) {
            static constexpr const char *KEYS[] = {"op", "id", "kind", "schema", "settings", "credentials"};
            double schema = 0;
            const Descriptor *descriptor = descriptor_for_kind(kind);
            if (!only_fields(change, KEYS, 6) || !descriptor || !descriptor->supported ||
                !get_number(change, "schema", schema) || schema < 1 || schema > UINT16_MAX || std::floor(schema) != schema ||
                validate_settings(kind, static_cast<uint16_t>(schema), field(change, "settings")) != ESP_OK ||
                validate_credentials(kind, field(change, "credentials")) != ESP_OK ||
                (existing && std::strcmp(old_kind, kind) != 0)) return ESP_ERR_INVALID_ARG;
            if (std::strcmp(kind, "ai_usage") == 0) {
                const cJSON *credentials = field(change, "credentials");
                const cJSON *auth = field(credentials, "authJson");
                const cJSON *auth_op = field(auth, "op");
                if (is_string(auth_op) && std::strcmp(auth_op->valuestring, "consume-pending") == 0 &&
                    (!pending || std::strcmp(id, pending->instance_id) != 0)) return ESP_ERR_INVALID_STATE;
            }
        } else return ESP_ERR_INVALID_ARG;
        secure_clear(id, sizeof(id)); secure_clear(kind, sizeof(kind));
        secure_clear(op, sizeof(op)); secure_clear(old_kind, sizeof(old_kind));
    }

    cJSON *new_instances = manager.arena.make_array();
    if (!new_instances) return ESP_ERR_NO_MEM;
    for (const cJSON *old = old_instances->child; old; old = old->next) {
        char id[65]{}, kind[33]{}, op[16]{};
        if (!get_string(old, "id", id, sizeof(id)) || !get_string(old, "kind", kind, sizeof(kind))) return ESP_ERR_INVALID_STATE;
        const cJSON *change = find_change_by_id(changes, id);
        if (!change) {
            cJSON *copy = clone_node(manager.arena, old);
            if (!copy || !add_node(manager.arena, new_instances, copy)) return ESP_ERR_NO_MEM;
            continue;
        }
        if (!get_string(change, "op", op, sizeof(op))) return ESP_ERR_INVALID_ARG;
        if (std::strcmp(op, "remove") == 0) continue;
        cJSON *updated = nullptr; bool changed = false;
        if (!make_upsert_instance(manager.arena, change, old, pending, updated, changed) || !add_node(manager.arena, new_instances, updated))
            return ESP_ERR_INVALID_ARG;
        semantic_changed |= changed;
    }
    for (const cJSON *change = changes->child; change; change = change->next) {
        char id[65]{}, op[16]{};
        if (!get_string(change, "id", id, sizeof(id)) || !get_string(change, "op", op, sizeof(op))) return ESP_ERR_INVALID_ARG;
        if (std::strcmp(op, "upsert") == 0 && !find_instance_by_id(old_instances, id)) {
            cJSON *created = nullptr; bool changed = false;
            if (!make_upsert_instance(manager.arena, change, nullptr, pending, created, changed) || !add_node(manager.arena, new_instances, created))
                return ESP_ERR_INVALID_ARG;
            semantic_changed |= changed;
        }
    }
    const size_t new_count = static_cast<size_t>(cJSON_GetArraySize(new_instances));
    if (new_count > 18) return ESP_ERR_INVALID_SIZE;
    if (pending) {
        const cJSON *pending_instance = find_instance_by_id(new_instances, pending->instance_id);
        double revision = 0;
        if (!pending_instance || !get_number(pending_instance, "configRevision", revision) ||
            revision < 1 || revision > UINT32_MAX || std::floor(revision) != revision)
            return ESP_ERR_INVALID_STATE;
        pending_config_revision = static_cast<uint32_t>(revision);
    }
    size_t layout_count = 0;
    if (!valid_layout_request(layout, new_instances, layout_count)) return ESP_ERR_INVALID_ARG;
    const cJSON *old_layout = field(current, "layout");
    const bool layout_changed = !json_equal(old_layout, layout);
    semantic_changed |= layout_changed;
    double old_layout_revision = 0;
    if (!get_number(current, "layoutRevision", old_layout_revision) || old_layout_revision < 0 ||
        std::floor(old_layout_revision) != old_layout_revision || old_layout_revision >= UINT32_MAX)
        return ESP_ERR_INVALID_STATE;
    next_layout_revision = static_cast<uint32_t>(old_layout_revision) + (layout_changed ? 1U : 0U);
    if (!semantic_changed) return ESP_OK;

    cJSON *candidate = manager.arena.make_object();
    cJSON *layout_copy = clone_node(manager.arena, layout);
    if (!candidate || !layout_copy || !add_number(manager.arena, candidate, "schema", SNAPSHOT_SCHEMA) ||
        !add_string(manager.arena, candidate, "deviceId", manager.device_id) ||
        !add_number(manager.arena, candidate, "revision", next_revision) ||
        !add_number(manager.arena, candidate, "layoutRevision", next_layout_revision) ||
        !add_string(manager.arena, candidate, "layoutState", layout_count ? "ready" : "empty") ||
        !add_node(manager.arena, candidate, layout_copy, "layout") ||
        !add_node(manager.arena, candidate, new_instances, "instances") ||
        !add_string(manager.arena, candidate, "lastRequestId", request_id) ||
        !add_string(manager.arena, candidate, "lastRequestHash", request_hash) ||
        !add_number(manager.arena, candidate, "lastRequestRevision", next_revision)) return ESP_ERR_NO_MEM;
    result = manager.arena.serialize(candidate, manager.candidate,
        store::REQUIRED_BUFFER_BYTES, manager.candidate_size, MAX_JSON_DEPTH);
    if (result != ESP_OK) return result;
    if (manager.candidate_size > store::MAX_SNAPSHOT_BYTES) return ESP_ERR_INVALID_SIZE;
    return ESP_OK;
}

template<class T, class Encode>
esp_err_t copy_array_configs(T *out, uint32_t *revisions, size_t capacity,
                             size_t &count, const char *kind, Encode encode) {
    count = 0;
    if (!manager.ready || (!out && capacity) || (out && (!revisions ||
        !esp_ptr_external_ram(out) || !esp_ptr_external_ram(revisions)))) return ESP_ERR_INVALID_STATE;
    if (!manager.mutex || xSemaphoreTake(manager.mutex, portMAX_DELAY) != pdTRUE) return ESP_ERR_TIMEOUT;
    cJSON *root = nullptr;
    esp_err_t result = parse_snapshot_locked(root);
    const cJSON *instances = result == ESP_OK ? field(root, "instances") : nullptr;
    size_t actual = 0;
    for (const cJSON *item = instances ? instances->child : nullptr; result == ESP_OK && item; item = item->next) {
        char item_kind[33]{};
        if (!get_string(item, "kind", item_kind, sizeof(item_kind))) { result = ESP_ERR_INVALID_STATE; break; }
        if (std::strcmp(item_kind, kind) != 0) continue;
        if (!out) { ++actual; continue; }
        if (actual >= capacity) { result = ESP_ERR_INVALID_SIZE; break; }
        if (!encode(item, out[actual])) { result = ESP_ERR_INVALID_STATE; break; }
        double revision = 0;
        if (!get_number(item, "configRevision", revision) || revision < 1) { result = ESP_ERR_INVALID_STATE; break; }
        revisions[actual++] = static_cast<uint32_t>(revision);
    }
    if (result == ESP_OK) count = actual;
    manager.arena.reset();
    xSemaphoreGive(manager.mutex);
    return result;
}

bool layout_entry(const cJSON *item, dashboard_layout::Item &out) {
    static constexpr const char *KEYS[] = {"id", "kind", "col", "row", "w", "h", "enabled", "language"};
    if (!only_fields(item, KEYS, 8)) return false;
    char kind[dashboard_layout::kind_capacity]{};
    double col = 0, row = 0, w = 0, h = 0;
    bool enabled = false;
    if (!get_string(item, "id", out.id, sizeof(out.id)) || !get_string(item, "kind", kind, sizeof(kind)) ||
        !get_number(item, "col", col) || !get_number(item, "row", row) ||
        !get_number(item, "w", w) || !get_number(item, "h", h) || !get_bool(item, "enabled", enabled) ||
        std::floor(col) != col || std::floor(row) != row || std::floor(w) != w || std::floor(h) != h ||
        col < 1 || col > dashboard_layout::grid_columns || row < 1 || row > dashboard_layout::grid_rows ||
        w < 1 || w > dashboard_layout::grid_columns || h < 1 || h > dashboard_layout::grid_rows) return false;
    std::strncpy(out.kind, kind, sizeof(out.kind) - 1);
    out.column = static_cast<uint8_t>(col); out.row = static_cast<uint8_t>(row);
    out.columns = static_cast<uint8_t>(w); out.rows = static_cast<uint8_t>(h); out.enabled = enabled ? 1 : 0;
    char language[8]{};
    if (field(item, "language")) {
        if (!get_string(item, "language", language, sizeof(language)) ||
            (std::strcmp(language, "zh") != 0 && std::strcmp(language, "en") != 0)) return false;
        out.language = std::strcmp(language, "zh") == 0 ? 1 : 2;
    }
    return dashboard_layout::valid_item(out);
}
} // namespace

esp_err_t init() {
    if (!manager.mutex || xSemaphoreTake(manager.mutex, portMAX_DELAY) != pdTRUE) return ESP_ERR_TIMEOUT;
    if (manager.ready) { xSemaphoreGive(manager.mutex); return ESP_OK; }
    if (!normalize_device_id(manager.device_id)) { xSemaphoreGive(manager.mutex); return ESP_FAIL; }
    esp_err_t result = manager.arena.init(ARENA_BYTES);
    if (result == ESP_OK) result = manager.request_arena.init(ARENA_BYTES);
    if (result == ESP_OK) result = manager.validation_arena.init(ARENA_BYTES);
    if (result == ESP_OK) {
        manager.snapshot = static_cast<uint8_t *>(heap_caps_calloc(
            1, store::REQUIRED_BUFFER_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
        manager.candidate = static_cast<uint8_t *>(heap_caps_calloc(
            1, store::REQUIRED_BUFFER_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
        manager.work = static_cast<uint8_t *>(heap_caps_calloc(
            1, store::REQUIRED_BUFFER_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
        if (!manager.snapshot || !manager.candidate || !manager.work) result = ESP_ERR_NO_MEM;
    }
    if (result == ESP_OK) {
        result = run_store_work(WorkKind::Load);
        if (result == ESP_ERR_NOT_FOUND) {
            result = build_legacy_snapshot();
            if (result == ESP_OK && !manager.partial && std::strcmp(manager.layout_state, "missing") != 0) {
                std::memcpy(manager.candidate, manager.snapshot, manager.snapshot_size);
                manager.candidate_size = manager.snapshot_size;
                result = run_store_work(WorkKind::Commit, manager.candidate_size);
                if (result == ESP_OK) {
                    result = run_store_work(WorkKind::LoadCandidate);
                    manager.persisted = result == ESP_OK;
                    if (result == ESP_OK) {
                        uint8_t *old = manager.snapshot;
                        manager.snapshot = manager.candidate;
                        manager.candidate = old;
                        manager.snapshot_size = manager.candidate_size;
                        secure_clear(manager.candidate, store::REQUIRED_BUFFER_BYTES);
                    }
                }
            } else if (result == ESP_OK) {
                // Partial legacy imports remain RAM-only and read-only. The old
                // per-component keys stay untouched for explicit recovery.
                manager.persisted = false;
                manager.revision = 0;
            }
        } else if (result == ESP_OK) {
            manager.persisted = true;
        }
    }
    if (result == ESP_OK) {
        manager.ready = true;
        if (manager.snapshot_size) {
            manager.arena.reset();
            esp_err_t parse_error = ESP_OK;
            cJSON *root = manager.arena.parse(manager.snapshot, manager.snapshot_size,
                MAX_JSON_TOKENS, MAX_JSON_DEPTH, parse_error);
            char state[12]{};
            double layout_revision = 0;
            if (parse_error != ESP_OK || !get_string(root, "layoutState", state, sizeof(state))) result = ESP_ERR_INVALID_STATE;
            else {
                std::strncpy(manager.layout_state, state, sizeof(manager.layout_state) - 1);
                if (get_number(root, "layoutRevision", layout_revision)) manager.layout_revision = static_cast<uint32_t>(layout_revision);
                else manager.layout_revision = manager.revision;
            }
            manager.arena.reset();
        }
    }
    if (result != ESP_OK) {
        manager.ready = false;
        if (manager.snapshot) { secure_clear(manager.snapshot, store::REQUIRED_BUFFER_BYTES); heap_caps_free(manager.snapshot); manager.snapshot = nullptr; }
        if (manager.candidate) { secure_clear(manager.candidate, store::REQUIRED_BUFFER_BYTES); heap_caps_free(manager.candidate); manager.candidate = nullptr; }
        if (manager.work) { secure_clear(manager.work, store::REQUIRED_BUFFER_BYTES); heap_caps_free(manager.work); manager.work = nullptr; }
        manager.arena.release();
        manager.request_arena.release();
        manager.validation_arena.release();
        secure_clear(manager.device_id, sizeof(manager.device_id));
    }
    xSemaphoreGive(manager.mutex);
    return result;
}

bool ready() { return manager.ready; }

esp_err_t handle_json(const uint8_t *request, size_t request_bytes,
                      uint8_t *response, size_t response_capacity,
                      size_t &response_bytes, const char *validated_owner_ticket) {
    response_bytes = 0;
    bool notify_config_changed = false;
    bool notify_bambu_changed = false;
    bool pending_claimed = false;
    bool pending_committed = false;
    bool mutation_locked = false;
    uint32_t pending_config_revision = 0;
    ai_usage_service::PendingCredentialCommit *pending_commit = nullptr;
    if (!manager.ready || !request || !request_bytes || request_bytes > MAX_REQUEST_BYTES ||
        !response || !response_capacity || !esp_ptr_external_ram(request) ||
        !esp_ptr_external_ram(response)) return ESP_ERR_INVALID_ARG;

    // Parse and claim the AI OAuth handoff before taking the manager mutex.
    // This keeps the pending-owner lock order acyclic. The HTTP adapter has a
    // single static request mutex, so request_arena has one caller at a time.
    manager.request_arena.reset();
    esp_err_t result = ESP_OK;
    cJSON *request_root = manager.request_arena.parse(request, request_bytes, MAX_JSON_TOKENS, MAX_JSON_DEPTH, result);
    if (result != ESP_OK || !cJSON_IsObject(request_root) || !unique_keys_recursive(request_root)) {
        manager.request_arena.reset(); return ESP_ERR_INVALID_ARG;
    }
    char op[16]{};
    if (!get_string(request_root, "op", op, sizeof(op)) || !device_matches(request_root)) {
        manager.request_arena.reset(); return ESP_ERR_INVALID_ARG;
    }
    char requested_pending_id[65]{};
    char requested_instance_id[65]{};
    if (std::strcmp(op, "submit") == 0) {
        const cJSON *changes = field(request_root, "changes");
        for (const cJSON *change = cJSON_IsArray(changes) ? changes->child : nullptr;
             change; change = change->next) {
            const cJSON *credentials = field(change, "credentials");
            const cJSON *auth = field(credentials, "authJson");
            const cJSON *auth_op = field(auth, "op");
            if (!is_string(auth_op) || std::strcmp(auth_op->valuestring, "consume-pending") != 0) continue;
            const cJSON *pending_id = field(auth, "pendingId");
            if (pending_commit) {
                if (pending_claimed) (void)ai_usage_service::finish_pending(*pending_commit, false, 0);
                secure_clear(pending_commit, sizeof(*pending_commit)); heap_caps_free(pending_commit); pending_commit = nullptr;
                manager.request_arena.reset(); return ESP_ERR_INVALID_ARG;
            }
            if (!get_string(change, "id", requested_instance_id, sizeof(requested_instance_id)) ||
                !get_string(auth, "pendingId", requested_pending_id, sizeof(requested_pending_id)) ||
                !is_string(pending_id) || !validated_owner_ticket || !*validated_owner_ticket) {
                manager.request_arena.reset(); return ESP_ERR_INVALID_ARG;
            }
            pending_commit = allocate_psram<ai_usage_service::PendingCredentialCommit>();
            if (!pending_commit) { manager.request_arena.reset(); return ESP_ERR_NO_MEM; }
            result = ai_usage_service::claim_pending(requested_pending_id, validated_owner_ticket, *pending_commit);
            if (result != ESP_OK) {
                secure_clear(pending_commit, sizeof(*pending_commit)); heap_caps_free(pending_commit); pending_commit = nullptr;
                manager.request_arena.reset(); return result;
            }
            pending_claimed = true;
            if (std::strcmp(requested_instance_id, pending_commit->instance_id) != 0) {
                (void)ai_usage_service::finish_pending(*pending_commit, false, 0);
                secure_clear(pending_commit, sizeof(*pending_commit)); heap_caps_free(pending_commit); pending_commit = nullptr;
                manager.request_arena.reset(); return ESP_ERR_INVALID_STATE;
            }
        }
    }
    secure_clear(requested_pending_id, sizeof(requested_pending_id));
    secure_clear(requested_instance_id, sizeof(requested_instance_id));
    if (std::strcmp(op, "submit") == 0) {
        if (!mutation_mutex || xSemaphoreTake(mutation_mutex, portMAX_DELAY) != pdTRUE) {
            if (pending_claimed && pending_commit) (void)ai_usage_service::finish_pending(*pending_commit, false, 0);
            if (pending_commit) { secure_clear(pending_commit, sizeof(*pending_commit)); heap_caps_free(pending_commit); }
            manager.request_arena.reset(); return ESP_ERR_TIMEOUT;
        }
        mutation_locked = true;
    }
    if (!manager.mutex || xSemaphoreTake(manager.mutex, portMAX_DELAY) != pdTRUE) {
        if (pending_claimed && pending_commit) (void)ai_usage_service::finish_pending(*pending_commit, false, 0);
        if (pending_commit) { secure_clear(pending_commit, sizeof(*pending_commit)); heap_caps_free(pending_commit); }
        if (mutation_locked) xSemaphoreGive(mutation_mutex);
        manager.request_arena.reset(); return ESP_ERR_TIMEOUT;
    }
    manager.arena.reset();
    cJSON *response_root = nullptr;
    if (result == ESP_OK && std::strcmp(op, "read") == 0) {
        static constexpr const char *KEYS[] = {"op", "deviceId"};
        if (!only_fields(request_root, KEYS, 2)) result = ESP_ERR_INVALID_ARG;
        cJSON *stored = nullptr;
        if (result == ESP_OK) result = parse_snapshot_locked(stored);
        if (result == ESP_OK) response_root = manager.arena.make_object();
        if (result == ESP_OK && !response_root) result = ESP_ERR_NO_MEM;
        const cJSON *layout = result == ESP_OK ? field(stored, "layout") : nullptr;
        const cJSON *instances = result == ESP_OK ? field(stored, "instances") : nullptr;
        if (result == ESP_OK && (!add_bool(manager.arena, response_root, "ok", true) ||
            !add_string(manager.arena, response_root, "deviceId", manager.device_id) ||
            !add_number(manager.arena, response_root, "schema", SNAPSHOT_SCHEMA) ||
            !add_number(manager.arena, response_root, "revision", manager.revision) ||
            !add_string(manager.arena, response_root, "layoutState", manager.layout_state))) result = ESP_ERR_NO_MEM;
        if (result == ESP_OK) {
            cJSON *layout_copy = clone_node(manager.arena, layout);
            if (!layout_copy || !add_node(manager.arena, response_root, layout_copy, "layout")) result = ESP_ERR_NO_MEM;
        }
        cJSON *output_instances = result == ESP_OK ? manager.arena.make_array() : nullptr;
        if (result == ESP_OK && !output_instances) result = ESP_ERR_NO_MEM;
        for (const cJSON *item = instances ? instances->child : nullptr; result == ESP_OK && item; item = item->next) {
            cJSON *copy = manager.arena.make_object();
            const cJSON *settings = field(item, "settings"), *credentials = field(item, "credentials");
            cJSON *settings_copy = clone_node(manager.arena, settings);
            cJSON *credential_state = manager.arena.make_object();
            char kind[33]{};
            const bool got_kind = get_string(item, "kind", kind, sizeof(kind));
            if (!copy || !settings_copy || !credential_state || !got_kind) { result = ESP_ERR_NO_MEM; break; }
            const char *simple_fields[] = {"id", "kind", "schema", "configRevision"};
            for (const char *name : simple_fields) {
                cJSON *value = clone_node(manager.arena, field(item, name));
                if (!value || !add_node(manager.arena, copy, value, name)) { result = ESP_ERR_NO_MEM; break; }
            }
            if (result == ESP_OK && std::strcmp(kind, "ai_usage") == 0) {
                const cJSON *token = field(credentials, "refreshToken"), *account = field(credentials, "accountId");
                const cJSON *provider = field(field(item, "settings"), "provider");
                const bool claude = is_string(provider) && std::strcmp(provider->valuestring, "claude") == 0;
                const bool configured = is_string(token) && token->valuestring[0] && (claude || (is_string(account) && account->valuestring[0]));
                if (!add_string(manager.arena, credential_state, "authJson", configured ? "configured" : "missing")) result = ESP_ERR_NO_MEM;
            } else for (const cJSON *secret = credentials ? credentials->child : nullptr; result == ESP_OK && secret; secret = secret->next) {
                if (!secret->string || !is_secret_name(secret->string)) continue;
                const bool public_field =
                    (std::strcmp(kind, "bambu") == 0 && std::strcmp(secret->string, "accessCode") == 0) ||
                    (std::strcmp(kind, "gmail_unread") == 0 && std::strcmp(secret->string, "refreshToken") == 0) ||
                    (std::strcmp(kind, "agenda_today") == 0 &&
                     (std::strcmp(secret->string, "todoistClientId") == 0 ||
                      std::strcmp(secret->string, "todoistRefreshToken") == 0 ||
                      std::strcmp(secret->string, "didaApiToken") == 0));
                if (public_field && !add_string(manager.arena, credential_state, secret->string,
                    cJSON_IsString(secret) && secret->valuestring && secret->valuestring[0] ? "configured" : "missing")) result = ESP_ERR_NO_MEM;
            }
            if (result == ESP_OK && (!add_node(manager.arena, copy, settings_copy, "settings") ||
                !add_node(manager.arena, copy, credential_state, "credentialState") || !add_node(manager.arena, output_instances, copy))) result = ESP_ERR_NO_MEM;
            secure_clear(kind, sizeof(kind));
        }
        if (result == ESP_OK && !add_node(manager.arena, response_root, output_instances, "instances")) result = ESP_ERR_NO_MEM;
    } else if (result == ESP_OK && (std::strcmp(op, "status") == 0 || std::strcmp(op, "cancel") == 0)) {
        static constexpr const char *KEYS[] = {"op", "deviceId", "requestId"};
        char request_id[65]{};
        if (result == ESP_OK && (!only_fields(request_root, KEYS, 3) || !get_string(request_root, "requestId", request_id, sizeof(request_id)))) result = ESP_ERR_INVALID_ARG;
        if (result == ESP_OK && !valid_request_id(request_id)) result = ESP_ERR_INVALID_ARG;
        cJSON *stored = nullptr;
        if (result == ESP_OK) result = parse_snapshot_locked(stored);
        const cJSON *last_id = result == ESP_OK ? field(stored, "lastRequestId") : nullptr;
        double last_revision = 0;
        const bool known = is_string(last_id) && std::strcmp(last_id->valuestring, request_id) == 0 &&
            get_number(stored, "lastRequestRevision", last_revision);
        if (result == ESP_OK) response_root = manager.arena.make_object();
        if (result == ESP_OK && !response_root) result = ESP_ERR_NO_MEM;
        if (result == ESP_OK && (!add_bool(manager.arena, response_root, "ok", true) ||
            !add_string(manager.arena, response_root, "deviceId", manager.device_id) ||
            !add_string(manager.arena, response_root, "requestId", request_id) ||
            !add_string(manager.arena, response_root, "state", known ? "succeeded" : "unknown") ||
            (known && !add_number(manager.arena, response_root, "revision", last_revision)))) result = ESP_ERR_NO_MEM;
        secure_clear(request_id, sizeof(request_id));
    } else if (result == ESP_OK && std::strcmp(op, "submit") == 0) {
        static constexpr const char *KEYS[] = {"op", "deviceId", "expectedRevision", "requestId", "changes", "layout"};
        char request_id[65]{}, request_hash[17]{};
        double expected_revision = 0;
        if (!only_fields(request_root, KEYS, 6) || !get_string(request_root, "requestId", request_id, sizeof(request_id)) ||
            !valid_request_id(request_id) || !get_number(request_root, "expectedRevision", expected_revision) ||
            expected_revision < 0 || expected_revision > UINT32_MAX || std::floor(expected_revision) != expected_revision ||
            !cJSON_IsArray(field(request_root, "changes")) || !cJSON_IsArray(field(request_root, "layout"))) {
            result = ESP_ERR_INVALID_ARG;
        }
        hash_text(hash_bytes(UINT64_C(14695981039346656037), request, request_bytes), request_hash);
        cJSON *stored = nullptr;
        if (result == ESP_OK) result = parse_snapshot_locked(stored);
        const cJSON *last_id = result == ESP_OK ? field(stored, "lastRequestId") : nullptr;
        const cJSON *last_hash = result == ESP_OK ? field(stored, "lastRequestHash") : nullptr;
        double last_revision = 0;
        const bool same_request_id = is_string(last_id) && std::strcmp(last_id->valuestring, request_id) == 0;
        if (result == ESP_OK && same_request_id) {
            if (!is_string(last_hash) || std::strcmp(last_hash->valuestring, request_hash) != 0 ||
                !get_number(stored, "lastRequestRevision", last_revision)) result = ESP_ERR_INVALID_STATE;
            else {
                response_root = manager.arena.make_object();
                if (!response_root || !add_bool(manager.arena, response_root, "ok", true) ||
                    !add_string(manager.arena, response_root, "deviceId", manager.device_id) ||
                    !add_string(manager.arena, response_root, "requestId", request_id) ||
                    !add_string(manager.arena, response_root, "state", "succeeded") ||
                    !add_number(manager.arena, response_root, "revision", last_revision)) result = ESP_ERR_NO_MEM;
            }
        } else if (result == ESP_OK) {
            if (manager.revision != static_cast<uint32_t>(expected_revision)) result = ESP_ERR_INVALID_STATE;
            else if (manager.revision == UINT32_MAX) result = ESP_ERR_INVALID_SIZE;
            else {
                uint32_t next_layout_revision = 0;
                bool semantic_changed = false;
                result = build_submit_candidate(request_root, request_id, request_hash,
                    manager.revision + 1, next_layout_revision, semantic_changed,
                    pending_commit, pending_config_revision);
                if (semantic_changed) {
                    const cJSON *changes = field(request_root, "changes");
                    for (const cJSON *change = changes ? changes->child : nullptr; change; change = change->next) {
                        char kind[33]{};
                        if (get_string(change, "kind", kind, sizeof(kind)) && std::strcmp(kind, "bambu") == 0)
                            notify_bambu_changed = true;
                    }
                }
                if (result == ESP_OK && !semantic_changed) {
                    pending_committed = pending_claimed;
                    response_root = manager.arena.make_object();
                    if (!response_root || !add_bool(manager.arena, response_root, "ok", true) ||
                        !add_string(manager.arena, response_root, "deviceId", manager.device_id) ||
                        !add_string(manager.arena, response_root, "requestId", request_id) ||
                        !add_string(manager.arena, response_root, "state", "succeeded") ||
                        !add_number(manager.arena, response_root, "revision", manager.revision)) result = ESP_ERR_NO_MEM;
                }
                bool durable_commit = false;
                if (result == ESP_OK && semantic_changed)
                    result = persist_candidate_locked(manager.candidate_size, durable_commit);
                if (result == ESP_OK && semantic_changed) {
                    if (result == ESP_OK) {
                        uint8_t *old = manager.snapshot;
                        manager.snapshot = manager.candidate;
                        manager.candidate = old;
                        manager.snapshot_size = manager.candidate_size;
                        manager.layout_revision = next_layout_revision;
                        manager.persisted = true;
                        manager.partial = false;
                        notify_config_changed = true;
                        pending_committed = pending_claimed;
                        std::strncpy(manager.layout_state,
                            cJSON_GetArraySize(field(request_root, "layout")) ? "ready" : "empty",
                            sizeof(manager.layout_state) - 1);
                        secure_clear(manager.candidate, store::REQUIRED_BUFFER_BYTES);
                        manager.arena.reset();
                        response_root = manager.arena.make_object();
                        if (!response_root || !add_bool(manager.arena, response_root, "ok", true) ||
                            !add_string(manager.arena, response_root, "deviceId", manager.device_id) ||
                            !add_string(manager.arena, response_root, "requestId", request_id) ||
                            !add_string(manager.arena, response_root, "state", "succeeded") ||
                            !add_number(manager.arena, response_root, "revision", manager.revision)) result = ESP_ERR_NO_MEM;
                    } else if (durable_commit) {
                        manager.ready = false; // Flash committed but read-back failed; do not expose stale RAM as authoritative.
                    }
                }
            }
        }
        secure_clear(request_id, sizeof(request_id)); secure_clear(request_hash, sizeof(request_hash));
    } else if (result == ESP_OK) {
        result = ESP_ERR_INVALID_ARG;
    }
    if (result == ESP_OK) result = manager.arena.serialize(response_root, response,
        response_capacity, response_bytes, MAX_JSON_DEPTH);
    manager.arena.reset();
    manager.request_arena.reset();
    xSemaphoreGive(manager.mutex);
    if (mutation_locked) xSemaphoreGive(mutation_mutex);
    if (pending_claimed && pending_commit) {
        const esp_err_t finish_result = ai_usage_service::finish_pending(
            *pending_commit, pending_committed, pending_config_revision);
        if (finish_result != ESP_OK)
            ESP_LOGE(LOG_TAG, "AI pending credential handoff finalization failed: %s",
                     esp_err_to_name(finish_result));
    }
    if (pending_commit) {
        secure_clear(pending_commit, sizeof(*pending_commit));
        heap_caps_free(pending_commit);
    }
    if (result == ESP_OK && notify_config_changed) {
        const esp_err_t agenda_sync = agenda_today_component_sync_manager_config();
        if (agenda_sync != ESP_OK)
            ESP_LOGW(LOG_TAG, "Agenda runtime reconciliation after config commit failed: %s",
                     esp_err_to_name(agenda_sync));
        component_runtime_notify(COMPONENT_EVENT_CONFIG_CHANGED | COMPONENT_EVENT_COMPONENT_CONFIG_COMMITTED);
        if (notify_bambu_changed) bambu_service_notify_config_changed();
    }
    return result;
}

esp_err_t copy_clock_configs(ClockDateConfig *out, uint32_t *revisions,
                             size_t capacity, size_t &count) {
    return copy_array_configs(out, revisions, capacity, count, "clock", encode_clock);
}
esp_err_t copy_weather_configs(WeatherConfig *out, uint32_t *revisions,
                               size_t capacity, size_t &count) {
    return copy_array_configs(out, revisions, capacity, count, "weather", encode_weather);
}
esp_err_t copy_bambu_configs(BambuPrinterConfig *out, uint32_t *revisions,
                             size_t capacity, size_t &count) {
    return copy_array_configs(out, revisions, capacity, count, "bambu", encode_bambu);
}
esp_err_t copy_countdown_configs(CountdownConfig *out, uint32_t *revisions,
                                 size_t capacity, size_t &count) {
    return copy_array_configs(out, revisions, capacity, count, "countdown_anniversary", encode_countdown);
}
esp_err_t copy_daily_quote_configs(DailyQuoteConfig *out, uint32_t *revisions,
                                   size_t capacity, size_t &count) {
    return copy_array_configs(out, revisions, capacity, count, "daily_quote", encode_daily_quote);
}

esp_err_t copy_agenda(AgendaTodayLegacyExport &out, uint32_t &revision) {
    secure_clear(&out, sizeof(out)); revision = 0;
    out.unsupported_fields = AGENDA_LEGACY_EXPORT_UNSUPPORTED_GATEWAY_URL;
    if (!manager.ready || xSemaphoreTake(manager.mutex, portMAX_DELAY) != pdTRUE) return ESP_ERR_INVALID_STATE;
    cJSON *root = nullptr; esp_err_t result = parse_snapshot_locked(root);
    const cJSON *item = result == ESP_OK ? find_instance(root, "agenda_today", nullptr) : nullptr;
    if (result == ESP_OK && item) {
        const cJSON *settings = field(item, "settings"), *credentials = field(item, "credentials");
        char source[20]{}, language[12]{}; bool privacy = false;
        if (!get_string(settings, "source", source, sizeof(source)) || !get_string(settings, "language", language, sizeof(language)) ||
            !get_bool(settings, "privacy", privacy)) result = ESP_ERR_INVALID_STATE;
        else {
            out.config_present = true; out.settings.configured = true; out.settings.privacy = privacy;
            out.settings.source = std::strcmp(source, "todoist") == 0 ? AgendaSourceMode::Todoist :
                std::strcmp(source, "dida365") == 0 ? AgendaSourceMode::Dida365 : AgendaSourceMode::ManualHttp;
            out.settings.language = std::strcmp(language, "zh") == 0 ? AgendaLanguage::Chinese :
                std::strcmp(language, "en") == 0 ? AgendaLanguage::English : AgendaLanguage::Default;
            // The canonical record can retain credentials for both providers.
            if (out.settings.source == AgendaSourceMode::Todoist && field(credentials, "todoistClientId")) {
                out.credential_kind = AgendaLegacyCredentialKind::Todoist;
                get_string(credentials, "todoistClientId", out.todoist_client_id, sizeof(out.todoist_client_id));
                get_string(credentials, "todoistRefreshToken", out.provider_token, sizeof(out.provider_token));
            } else if (out.settings.source == AgendaSourceMode::Dida365 && field(credentials, "didaApiToken")) {
                out.credential_kind = AgendaLegacyCredentialKind::Dida365;
                get_string(credentials, "didaApiToken", out.provider_token, sizeof(out.provider_token));
            }
            double rev = 0; if (get_number(item, "configRevision", rev)) out.config_revision = static_cast<uint32_t>(rev);
            revision = out.config_revision;
            double metadata = 0;
            if (get_number(credentials, "manualStoreRevision", metadata)) out.manual_store_revision = static_cast<uint32_t>(metadata);
            bool manual_present = false;
            if (get_bool(credentials, "manualStorePresent", manual_present)) out.manual_store_present = manual_present;
            if (get_number(credentials, "manualStoreConfigured", metadata)) out.manual_store_configured = static_cast<uint8_t>(metadata);
            if (get_number(credentials, "manualStoreSource", metadata)) out.manual_store_source = static_cast<uint8_t>(metadata);
            if (get_number(credentials, "manualStorePrivacy", metadata)) out.manual_store_privacy = static_cast<uint8_t>(metadata);
            if (get_number(credentials, "manualStoreLanguage", metadata)) out.manual_store_language = static_cast<uint8_t>(metadata);
            const cJSON *items = field(settings, "items");
            if (items && cJSON_IsArray(items)) for (const cJSON *record = items->child; record; record = record->next) {
                if (out.manual_item_count >= AGENDA_TODAY_MAX_ITEMS) { result = ESP_ERR_INVALID_SIZE; break; }
                AgendaManualItem &target = out.manual_items[out.manual_item_count++];
                char priority[12]{}; bool completed = false; double completed_at = 0;
                if (!get_string(record, "id", target.id, sizeof(target.id)) || !get_string(record, "title", target.title, sizeof(target.title)) ||
                    !get_string(record, "dueDate", target.due_date, sizeof(target.due_date)) || !get_string(record, "dueTime", target.due_time, sizeof(target.due_time)) ||
                    !get_string(record, "completedDate", target.completed_date, sizeof(target.completed_date)) ||
                    !get_string(record, "priority", priority, sizeof(priority)) || !get_bool(record, "completed", completed) ||
                    !get_number(record, "completedAtUtc", completed_at)) { result = ESP_ERR_INVALID_STATE; break; }
                target.completed = completed; target.highest_priority = std::strcmp(priority, "high") == 0; target.completed_at_utc = static_cast<int64_t>(completed_at);
            }
            if (!out.manual_store_present) out.manual_store_present = out.manual_item_count != 0;
            if (!out.manual_store_configured) out.manual_store_configured = out.settings.configured;
            if (!out.manual_store_revision) out.manual_store_revision = out.config_revision;
        }
    }
    manager.arena.reset(); xSemaphoreGive(manager.mutex);
    if (result != ESP_OK) secure_clear(&out, sizeof(out));
    return result;
}

esp_err_t copy_gmail(GmailUnreadLegacyExport &out, uint32_t &revision) {
    secure_clear(&out, sizeof(out)); revision = 0;
    out.unsupported_fields = GMAIL_LEGACY_EXPORT_UNSUPPORTED_CLIENT_ID |
                             GMAIL_LEGACY_EXPORT_UNSUPPORTED_CLIENT_SECRET;
    if (!manager.ready || !esp_ptr_external_ram(&out) || xSemaphoreTake(manager.mutex, portMAX_DELAY) != pdTRUE) return ESP_ERR_INVALID_STATE;
    cJSON *root = nullptr; esp_err_t result = parse_snapshot_locked(root);
    const cJSON *item = result == ESP_OK ? find_instance(root, "gmail_unread", nullptr) : nullptr;
    if (result == ESP_OK && item) {
        const cJSON *credentials = field(item, "credentials");
        if (!get_string(item, "id", out.id, sizeof(out.id)) || !get_string(credentials, "refreshToken", out.refresh_token, sizeof(out.refresh_token))) result = ESP_ERR_INVALID_STATE;
        else {
            out.configured = out.refresh_token[0] != 0;
            double rev = 0;
            if (get_number(item, "configRevision", rev)) out.settings_revision = static_cast<uint32_t>(rev);
            if (!get_number(credentials, "generation", rev)) rev = out.settings_revision;
            out.generation = static_cast<uint32_t>(rev);
            revision = out.settings_revision;
        }
    }
    manager.arena.reset(); xSemaphoreGive(manager.mutex);
    if (result != ESP_OK) secure_clear(&out, sizeof(out));
    return result;
}

esp_err_t copy_ai(AiUsageLegacyExport &out, uint32_t &revision) {
    secure_clear(&out, sizeof(out)); revision = 0; out.unsupported_providers = AI_USAGE_LEGACY_EXPORT_UNSUPPORTED_CLAUDE;
    if (!manager.ready || !esp_ptr_external_ram(&out) || xSemaphoreTake(manager.mutex, portMAX_DELAY) != pdTRUE) return ESP_ERR_INVALID_STATE;
    cJSON *root = nullptr; esp_err_t result = parse_snapshot_locked(root);
    const cJSON *instances = result == ESP_OK ? field(root, "instances") : nullptr;
    for (const cJSON *item = instances ? instances->child : nullptr; result == ESP_OK && item; item = item->next) {
        char kind[33]{}, provider[16]{};
        if (!get_string(item, "kind", kind, sizeof(kind)) || std::strcmp(kind, "ai_usage") != 0) continue;
        const cJSON *settings = field(item, "settings"), *credentials = field(item, "credentials");
        const cJSON *token = field(credentials, "refreshToken");
        if (!is_string(token) || !token->valuestring[0]) continue;
        if (!get_string(settings, "provider", provider, sizeof(provider)) || out.count >= AI_USAGE_MAX_INSTANCES) { result = ESP_ERR_NOT_SUPPORTED; break; }
        AiUsageLegacyCredential &target = out.codex[out.count++];
        target.claude = std::strcmp(provider, "claude") == 0;
        char language[12]{}; double issued = 0, rev = 0;
        if (!get_string(item, "id", target.id, sizeof(target.id)) || !get_string(credentials, "refreshToken", target.refresh_token, sizeof(target.refresh_token)) ||
            !get_string(credentials, "accountId", target.account_id, sizeof(target.account_id)) || !get_string(settings, "language", language, sizeof(language)) ||
            !get_number(credentials, "refreshIssuedAtUtc", issued) || !get_number(item, "configRevision", rev)) { result = ESP_ERR_INVALID_STATE; break; }
        target.language = std::strcmp(language, "zh") == 0 ? AiUsageLanguage::Chinese : std::strcmp(language, "en") == 0 ? AiUsageLanguage::English : AiUsageLanguage::Default;
        target.refresh_issued_at_utc = static_cast<int64_t>(issued); target.revision = static_cast<uint32_t>(rev); revision = target.revision;
    }
    manager.arena.reset(); xSemaphoreGive(manager.mutex);
    if (result != ESP_OK) secure_clear(&out, sizeof(out));
    return result;
}

esp_err_t copy_layout(dashboard_layout::Snapshot &out, uint32_t &revision) {
    std::memset(&out, 0, sizeof(out)); revision = 0;
    if (!manager.ready || !esp_ptr_external_ram(&out) || xSemaphoreTake(manager.mutex, portMAX_DELAY) != pdTRUE) return ESP_ERR_INVALID_STATE;
    cJSON *root = nullptr; esp_err_t result = parse_snapshot_locked(root);
    double schema = 0; get_number(root, "schema", schema); out.schema = static_cast<uint8_t>(schema);
    out.revision = manager.layout_revision; revision = manager.layout_revision;
    const cJSON *layout = result == ESP_OK ? field(root, "layout") : nullptr;
    if (result == ESP_OK && cJSON_IsArray(layout)) {
        for (const cJSON *item = layout->child; item; item = item->next) {
            if (out.count >= dashboard_layout::max_instances || !layout_entry(item, out.items[out.count])) { result = ESP_ERR_INVALID_STATE; break; }
            ++out.count;
        }
    } else if (result == ESP_OK && !cJSON_IsNull(layout)) result = ESP_ERR_INVALID_STATE;
    if (result == ESP_OK && out.count) result = dashboard_layout::valid_snapshot(out, false) ? ESP_OK : ESP_ERR_INVALID_STATE;
    manager.arena.reset(); xSemaphoreGive(manager.mutex);
    if (result != ESP_OK) { std::memset(&out, 0, sizeof(out)); revision = 0; }
    return result;
}

esp_err_t has_layout_items(bool &has_items) {
    has_items = false;
    if (!manager.ready || xSemaphoreTake(manager.mutex, portMAX_DELAY) != pdTRUE)
        return ESP_ERR_INVALID_STATE;
    cJSON *root = nullptr;
    esp_err_t result = parse_snapshot_locked(root);
    const cJSON *layout = result == ESP_OK ? field(root, "layout") : nullptr;
    if (result == ESP_OK && cJSON_IsArray(layout)) has_items = cJSON_GetArraySize(layout) > 0;
    else if (result == ESP_OK && !cJSON_IsNull(layout)) result = ESP_ERR_INVALID_STATE;
    manager.arena.reset();
    xSemaphoreGive(manager.mutex);
    return result;
}

esp_err_t get_layout_revision(uint32_t &revision) {
    revision = 0;
    if (!manager.ready || xSemaphoreTake(manager.mutex, portMAX_DELAY) != pdTRUE)
        return ESP_ERR_INVALID_STATE;
    revision = manager.layout_revision;
    xSemaphoreGive(manager.mutex);
    return ESP_OK;
}

esp_err_t copy_clock_id(char (&id)[dashboard_layout::id_capacity]) {
    id[0] = '\0';
    if (!manager.ready || xSemaphoreTake(manager.mutex, portMAX_DELAY) != pdTRUE)
        return ESP_ERR_INVALID_STATE;
    cJSON *root = nullptr;
    esp_err_t result = parse_snapshot_locked(root);
    const cJSON *layout = result == ESP_OK ? field(root, "layout") : nullptr;
    bool found = false;
    if (result == ESP_OK && cJSON_IsArray(layout)) {
        for (const cJSON *entry = layout->child; entry; entry = entry->next) {
            dashboard_layout::Item item{};
            if (!layout_entry(entry, item)) { result = ESP_ERR_INVALID_STATE; break; }
            if (!item.enabled || std::strcmp(item.kind, "clock") != 0) continue;
            if (found) { result = ESP_ERR_INVALID_STATE; break; }
            std::strncpy(id, item.id, dashboard_layout::id_capacity - 1);
            found = true;
        }
    } else if (result == ESP_OK && !cJSON_IsNull(layout)) result = ESP_ERR_INVALID_STATE;
    manager.arena.reset();
    xSemaphoreGive(manager.mutex);
    if (result != ESP_OK) id[0] = '\0';
    return result;
}

esp_err_t rotate_agenda_todoist_token(uint32_t expected_config_revision, const char *refresh_token,
                                      uint32_t &updated_config_revision) {
    updated_config_revision = expected_config_revision;
    if (!manager.ready || !refresh_token || !esp_ptr_external_ram(refresh_token)) return ESP_ERR_INVALID_ARG;
    const size_t token_size = strnlen(refresh_token, 257);
    if (!token_size || token_size > 256) return ESP_ERR_INVALID_ARG;
    for (size_t i = 0; i < token_size; ++i) {
        const unsigned char c = static_cast<unsigned char>(refresh_token[i]);
        if (c < 0x21 || c > 0x7e) return ESP_ERR_INVALID_ARG;
    }
    if (!mutation_mutex || xSemaphoreTake(mutation_mutex, portMAX_DELAY) != pdTRUE) return ESP_ERR_TIMEOUT;
    if (!manager.mutex || xSemaphoreTake(manager.mutex, portMAX_DELAY) != pdTRUE) {
        xSemaphoreGive(mutation_mutex); return ESP_ERR_TIMEOUT;
    }
    esp_err_t result = ESP_OK;
    bool changed = false;
    if (!manager.ready || !manager.persisted || manager.partial) result = ESP_ERR_INVALID_STATE;
    cJSON *current = nullptr;
    if (result == ESP_OK) result = parse_snapshot_locked(current);
    const cJSON *old_item = result == ESP_OK ? find_instance(current, "agenda_today", nullptr) : nullptr;
    const cJSON *settings = old_item ? field(old_item, "settings") : nullptr;
    const cJSON *credentials = old_item ? field(old_item, "credentials") : nullptr;
    double old_config_revision = 0;
    char source[20]{};
    if (result == ESP_OK && (!old_item || !get_string(settings, "source", source, sizeof(source)) ||
        std::strcmp(source, "todoist") != 0 || !get_number(old_item, "configRevision", old_config_revision) ||
        old_config_revision != expected_config_revision)) result = ESP_ERR_INVALID_STATE;
    const cJSON *old_token = result == ESP_OK ? field(credentials, "todoistRefreshToken") : nullptr;
    if (result == ESP_OK && (!old_token || !is_string(old_token))) result = ESP_ERR_INVALID_STATE;
    if (result == ESP_OK && std::strcmp(old_token->valuestring, refresh_token) != 0) {
        if (expected_config_revision == UINT32_MAX || manager.revision == UINT32_MAX) result = ESP_ERR_INVALID_SIZE;
        else changed = true;
    }
    if (result == ESP_OK && changed) {
        bool durable_commit = false;
        cJSON *candidate_root = manager.arena.make_object();
        cJSON *candidate_instances = manager.arena.make_array();
        if (!candidate_root || !candidate_instances) result = ESP_ERR_NO_MEM;
        for (const cJSON *item = field(current, "instances") ? field(current, "instances")->child : nullptr;
             result == ESP_OK && item; item = item->next) {
            const cJSON *id_node = field(item, "id");
            if (item != old_item) {
                cJSON *copy = clone_node(manager.arena, item);
                if (!copy || !add_node(manager.arena, candidate_instances, copy)) result = ESP_ERR_NO_MEM;
                continue;
            }
            cJSON *copy = manager.arena.make_object();
            cJSON *new_credentials = manager.arena.make_object();
            if (!copy || !new_credentials) { result = ESP_ERR_NO_MEM; break; }
            for (const cJSON *credential = credentials->child; credential; credential = credential->next) {
                if (credential->string && std::strcmp(credential->string, "todoistRefreshToken") == 0) continue;
                cJSON *credential_copy = clone_node(manager.arena, credential);
                if (!credential_copy || !add_node(manager.arena, new_credentials, credential_copy, credential->string)) {
                    result = ESP_ERR_NO_MEM; break;
                }
            }
            if (result != ESP_OK || !add_string(manager.arena, new_credentials, "todoistRefreshToken", refresh_token)) {
                result = ESP_ERR_NO_MEM; break;
            }
            for (const cJSON *part = item->child; part; part = part->next) {
                const char *key = part->string;
                if (key && std::strcmp(key, "credentials") == 0) {
                    if (!add_node(manager.arena, copy, new_credentials, key)) result = ESP_ERR_NO_MEM;
                } else if (key && std::strcmp(key, "configRevision") == 0) {
                    if (!add_number(manager.arena, copy, key, expected_config_revision + 1U)) result = ESP_ERR_NO_MEM;
                } else {
                    cJSON *part_copy = clone_node(manager.arena, part);
                    if (!part_copy || !add_node(manager.arena, copy, part_copy, key)) result = ESP_ERR_NO_MEM;
                }
                if (result != ESP_OK) break;
            }
            if (result == ESP_OK && (!id_node || !add_node(manager.arena, candidate_instances, copy))) result = ESP_ERR_NO_MEM;
        }
        for (const cJSON *part = current ? current->child : nullptr; result == ESP_OK && part; part = part->next) {
            const char *key = part->string;
            if (key && std::strcmp(key, "instances") == 0) {
                if (!add_node(manager.arena, candidate_root, candidate_instances, key)) result = ESP_ERR_NO_MEM;
            } else if (key && std::strcmp(key, "revision") == 0) {
                if (!add_number(manager.arena, candidate_root, key, manager.revision + 1U)) result = ESP_ERR_NO_MEM;
            } else {
                cJSON *part_copy = clone_node(manager.arena, part);
                if (!part_copy || !add_node(manager.arena, candidate_root, part_copy, key)) result = ESP_ERR_NO_MEM;
            }
        }
        if (result == ESP_OK) result = manager.arena.serialize(candidate_root, manager.candidate,
            store::REQUIRED_BUFFER_BYTES, manager.candidate_size, MAX_JSON_DEPTH);
        if (result == ESP_OK && manager.candidate_size > store::MAX_SNAPSHOT_BYTES) result = ESP_ERR_INVALID_SIZE;
        if (result == ESP_OK) result = persist_candidate_locked(manager.candidate_size, durable_commit);
        if (result == ESP_OK) {
            uint8_t *old_snapshot = manager.snapshot;
            manager.snapshot = manager.candidate;
            manager.candidate = old_snapshot;
            manager.snapshot_size = manager.candidate_size;
            manager.partial = false;
            manager.persisted = true;
            secure_clear(manager.candidate, store::REQUIRED_BUFFER_BYTES);
        } else if (durable_commit) {
            // The durable commit succeeded but its read-back failed. Do not
            // leave RAM serving the older generation as authoritative.
            manager.ready = false;
        }
    }
    if (result == ESP_OK) updated_config_revision = expected_config_revision + (changed ? 1U : 0U);
    if (result != ESP_OK) secure_clear(manager.candidate, store::REQUIRED_BUFFER_BYTES);
    manager.arena.reset();
    xSemaphoreGive(manager.mutex);
    xSemaphoreGive(mutation_mutex);
    if (result == ESP_OK && changed) component_runtime_notify(COMPONENT_EVENT_CONFIG_CHANGED);
    return result;
}

esp_err_t rotate_ai_usage_token(const char *instance_id, uint32_t expected_config_revision,
                                const char *refresh_token, int64_t refresh_issued_at_utc,
                                uint32_t &updated_config_revision) {
    updated_config_revision = expected_config_revision;
    if (!manager.ready || !instance_id || !refresh_token ||
        !esp_ptr_external_ram(refresh_token) || !valid_request_id(instance_id) ||
        refresh_issued_at_utc < 0 || static_cast<uint64_t>(refresh_issued_at_utc) > UINT32_MAX)
        return ESP_ERR_INVALID_ARG;
    const size_t token_size = strnlen(refresh_token, AI_USAGE_REFRESH_TOKEN_MAX_BYTES + 1);
    if (!token_size || token_size > AI_USAGE_REFRESH_TOKEN_MAX_BYTES) return ESP_ERR_INVALID_ARG;
    for (size_t i = 0; i < token_size; ++i) {
        const unsigned char c = static_cast<unsigned char>(refresh_token[i]);
        if (c < 0x21 || c > 0x7e) return ESP_ERR_INVALID_ARG;
    }
    if (!mutation_mutex || xSemaphoreTake(mutation_mutex, portMAX_DELAY) != pdTRUE) return ESP_ERR_TIMEOUT;
    if (!manager.mutex || xSemaphoreTake(manager.mutex, portMAX_DELAY) != pdTRUE) {
        xSemaphoreGive(mutation_mutex); return ESP_ERR_TIMEOUT;
    }
    esp_err_t result = ESP_OK;
    bool changed = false;
    if (!manager.ready || !manager.persisted || manager.partial) result = ESP_ERR_INVALID_STATE;
    cJSON *current = nullptr;
    if (result == ESP_OK) result = parse_snapshot_locked(current);
    const cJSON *old_item = result == ESP_OK ? find_instance_by_id(field(current, "instances"), instance_id) : nullptr;
    const cJSON *settings = old_item ? field(old_item, "settings") : nullptr;
    const cJSON *credentials = old_item ? field(old_item, "credentials") : nullptr;
    char kind[33]{}, provider[16]{};
    double old_revision = 0, old_issued_at = 0;
    if (result == ESP_OK && (!old_item || !get_string(old_item, "kind", kind, sizeof(kind)) ||
        std::strcmp(kind, "ai_usage") != 0 || !get_string(settings, "provider", provider, sizeof(provider)) ||
        !get_number(old_item, "configRevision", old_revision) ||
        old_revision != expected_config_revision || !get_number(credentials, "refreshIssuedAtUtc", old_issued_at)))
        result = ESP_ERR_INVALID_STATE;
    // Claude refresh runs only on the periodic worker. Rotating its token does not invalidate usage from the same account.
    const bool keep_usage_revision = std::strcmp(provider, "claude") == 0;
    const cJSON *old_token = result == ESP_OK ? field(credentials, "refreshToken") : nullptr;
    if (result == ESP_OK && (!is_string(old_token) || !old_token->valuestring[0])) result = ESP_ERR_INVALID_STATE;
    if (result == ESP_OK && (std::strcmp(old_token->valuestring, refresh_token) != 0 ||
        old_issued_at != static_cast<double>(refresh_issued_at_utc))) {
        if ((!keep_usage_revision && expected_config_revision == UINT32_MAX) || manager.revision == UINT32_MAX) result = ESP_ERR_INVALID_SIZE;
        else changed = true;
    }
    if (result == ESP_OK && changed) {
        bool durable_commit = false;
        cJSON *candidate_root = manager.arena.make_object();
        cJSON *candidate_instances = manager.arena.make_array();
        if (!candidate_root || !candidate_instances) result = ESP_ERR_NO_MEM;
        for (const cJSON *item = field(current, "instances") ? field(current, "instances")->child : nullptr;
             result == ESP_OK && item; item = item->next) {
            if (item != old_item) {
                cJSON *copy = clone_node(manager.arena, item);
                if (!copy || !add_node(manager.arena, candidate_instances, copy)) result = ESP_ERR_NO_MEM;
                continue;
            }
            cJSON *copy = manager.arena.make_object();
            cJSON *new_credentials = manager.arena.make_object();
            if (!copy || !new_credentials) { result = ESP_ERR_NO_MEM; break; }
            for (const cJSON *credential = credentials->child; credential; credential = credential->next) {
                if (credential->string && (std::strcmp(credential->string, "refreshToken") == 0 ||
                    std::strcmp(credential->string, "refreshIssuedAtUtc") == 0)) continue;
                cJSON *credential_copy = clone_node(manager.arena, credential);
                if (!credential_copy || !add_node(manager.arena, new_credentials, credential_copy, credential->string)) {
                    result = ESP_ERR_NO_MEM; break;
                }
            }
            if (result != ESP_OK || !add_string(manager.arena, new_credentials, "refreshToken", refresh_token) ||
                !add_number(manager.arena, new_credentials, "refreshIssuedAtUtc",
                            static_cast<double>(refresh_issued_at_utc))) { result = ESP_ERR_NO_MEM; break; }
            for (const cJSON *part = item->child; part; part = part->next) {
                const char *key = part->string;
                if (key && std::strcmp(key, "credentials") == 0) {
                    if (!add_node(manager.arena, copy, new_credentials, key)) result = ESP_ERR_NO_MEM;
                } else if (key && std::strcmp(key, "configRevision") == 0) {
                    if (!add_number(manager.arena, copy, key, expected_config_revision + (keep_usage_revision ? 0U : 1U))) result = ESP_ERR_NO_MEM;
                } else {
                    cJSON *part_copy = clone_node(manager.arena, part);
                    if (!part_copy || !add_node(manager.arena, copy, part_copy, key)) result = ESP_ERR_NO_MEM;
                }
                if (result != ESP_OK) break;
            }
            if (result == ESP_OK && !add_node(manager.arena, candidate_instances, copy)) result = ESP_ERR_NO_MEM;
        }
        for (const cJSON *part = current ? current->child : nullptr; result == ESP_OK && part; part = part->next) {
            const char *key = part->string;
            if (key && std::strcmp(key, "instances") == 0) {
                if (!add_node(manager.arena, candidate_root, candidate_instances, key)) result = ESP_ERR_NO_MEM;
            } else if (key && std::strcmp(key, "revision") == 0) {
                if (!add_number(manager.arena, candidate_root, key, manager.revision + 1U)) result = ESP_ERR_NO_MEM;
            } else {
                cJSON *part_copy = clone_node(manager.arena, part);
                if (!part_copy || !add_node(manager.arena, candidate_root, part_copy, key)) result = ESP_ERR_NO_MEM;
            }
        }
        if (result == ESP_OK) result = manager.arena.serialize(candidate_root, manager.candidate,
            store::REQUIRED_BUFFER_BYTES, manager.candidate_size, MAX_JSON_DEPTH);
        if (result == ESP_OK && manager.candidate_size > store::MAX_SNAPSHOT_BYTES) result = ESP_ERR_INVALID_SIZE;
        if (result == ESP_OK) result = persist_candidate_locked(manager.candidate_size, durable_commit);
        if (result == ESP_OK) {
            uint8_t *old_snapshot = manager.snapshot;
            manager.snapshot = manager.candidate;
            manager.candidate = old_snapshot;
            manager.snapshot_size = manager.candidate_size;
            manager.partial = false;
            manager.persisted = true;
            secure_clear(manager.candidate, store::REQUIRED_BUFFER_BYTES);
        } else if (durable_commit) {
            manager.ready = false;
        }
    }
    if (result == ESP_OK) updated_config_revision = expected_config_revision + (changed && !keep_usage_revision ? 1U : 0U);
    if (result != ESP_OK) secure_clear(manager.candidate, store::REQUIRED_BUFFER_BYTES);
    manager.arena.reset();
    secure_clear(kind, sizeof(kind)); secure_clear(provider, sizeof(provider));
    xSemaphoreGive(manager.mutex);
    xSemaphoreGive(mutation_mutex);
    if (result == ESP_OK && changed) component_runtime_notify(COMPONENT_EVENT_CONFIG_CHANGED);
    return result;
}

} // namespace component_config
