#include "ai_usage_component.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <type_traits>

#include "component_storage.hpp"
#include "component_storage_policy.hpp"
#include "component_config_manager.hpp"
#include "component_runtime.hpp"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

namespace {
constexpr char TAG[] = "ai-usage-component";
constexpr char NVS_KEY[] = "ai_usage_v1";
constexpr uint32_t STORE_MAGIC = 0x41495531; // AIU1
constexpr uint8_t LEGACY_STORE_VERSION = 1;
constexpr uint8_t STORE_VERSION = 2;

struct CodexCredentialV1 {
    uint8_t language = static_cast<uint8_t>(AiUsageLanguage::Default);
    uint8_t reserved[3]{};
    char id[AI_USAGE_ID_MAX_BYTES + 1]{};
    char refresh_token[AI_USAGE_REFRESH_TOKEN_MAX_BYTES + 1]{};
    char account_id[AI_USAGE_ACCOUNT_ID_MAX_BYTES + 1]{};
};

struct AiUsageStoreV1 {
    uint32_t magic = STORE_MAGIC;
    uint8_t version = LEGACY_STORE_VERSION;
    uint8_t count = 0;
    uint16_t reserved = 0;
    CodexCredentialV1 codex[AI_USAGE_MAX_INSTANCES]{};
};

struct CodexCredential {
    uint8_t language = static_cast<uint8_t>(AiUsageLanguage::Default);
    uint8_t reserved[3]{};
    char id[AI_USAGE_ID_MAX_BYTES + 1]{};
    char refresh_token[AI_USAGE_REFRESH_TOKEN_MAX_BYTES + 1]{};
    char account_id[AI_USAGE_ACCOUNT_ID_MAX_BYTES + 1]{};
    int64_t refresh_issued_at_utc = 0;
};

struct AiUsageStore {
    uint32_t magic = STORE_MAGIC;
    uint8_t version = STORE_VERSION;
    uint8_t count = 0;
    uint16_t reserved = 0;
    CodexCredential codex[AI_USAGE_MAX_INSTANCES]{};
};

static_assert(sizeof(AiUsageStore) <= 8 * 1024,
              "AI usage credential store must remain within the bounded component workspace");
static_assert(sizeof(AiUsageStore) == 6488,
              "ai_usage_v1 persisted store size changed; review schema and resource budget");
static_assert(std::is_trivially_copyable_v<AiUsageStore>);

component::Settings<AiUsageStore> settings;
component::DataBuffer<AiUsageData, AI_USAGE_MAX_INSTANCES> latest_data;
using RuntimeIds = char[AI_USAGE_MAX_INSTANCES][AI_USAGE_ID_MAX_BYTES + 1];
RuntimeIds *runtime_ids = nullptr;
static_assert(sizeof(RuntimeIds) == 585);
static_assert((sizeof(AiUsageData) + sizeof(component::DataMeta)) * AI_USAGE_MAX_INSTANCES <= 2048);
uint32_t revisions[AI_USAGE_MAX_INSTANCES]{};
constexpr int64_t DATA_TTL_US = 5LL * 60 * 1000000;

StaticSemaphore_t update_mutex_storage{};
SemaphoreHandle_t update_mutex = nullptr;
StaticSemaphore_t manager_copy_mutex_storage{};
SemaphoreHandle_t manager_copy_mutex = xSemaphoreCreateMutexStatic(&manager_copy_mutex_storage);
AiUsageLegacyExport *manager_copy_scratch = nullptr; // Reusable PSRAM snapshot, serialized by manager_copy_mutex.
bool initialized = false;

bool bounded_length(const char *value, size_t capacity, size_t &length) {
    if (!value || !capacity) return false;
    const void *terminator = std::memchr(value, '\0', capacity);
    if (!terminator) return false;
    length = static_cast<const char *>(terminator) - value;
    return true;
}

bool valid_text(const char *value, size_t capacity, size_t max_bytes, bool required) {
    size_t length = 0;
    if (!bounded_length(value, capacity, length) || length > max_bytes || (required && length == 0)) return false;
    for (size_t index = 0; index < length; ++index) {
        const unsigned char ch = static_cast<unsigned char>(value[index]);
        if (ch < 0x20 || ch == 0x7f) return false;
    }
    return true;
}

void zero_export(AiUsageLegacyExport &out) {
    volatile uint8_t *bytes = reinterpret_cast<volatile uint8_t *>(&out);
    for (size_t i = 0; i < sizeof(out); ++i) bytes[i] = 0;
}

esp_err_t lock_manager_ai_export(AiUsageLegacyExport *&out, uint32_t &config_revision,
                                 TickType_t wait = pdMS_TO_TICKS(250)) {
    out = nullptr;
    config_revision = 0;
    if (!manager_copy_mutex || xSemaphoreTake(manager_copy_mutex, wait) != pdTRUE) return ESP_ERR_TIMEOUT;
    if (!manager_copy_scratch) manager_copy_scratch = static_cast<AiUsageLegacyExport *>(
        heap_caps_malloc(sizeof(AiUsageLegacyExport), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (!manager_copy_scratch) {
        xSemaphoreGive(manager_copy_mutex);
        return ESP_ERR_NO_MEM;
    }
    zero_export(*manager_copy_scratch);
    const esp_err_t result = component_config::copy_ai(*manager_copy_scratch, config_revision);
    if (result != ESP_OK || manager_copy_scratch->count > AI_USAGE_MAX_INSTANCES) {
        zero_export(*manager_copy_scratch);
        xSemaphoreGive(manager_copy_mutex);
        return result != ESP_OK ? result : ESP_ERR_INVALID_STATE;
    }
    out = manager_copy_scratch;
    return ESP_OK;
}

void unlock_manager_ai_export() {
    if (manager_copy_scratch) zero_export(*manager_copy_scratch);
    if (manager_copy_mutex) xSemaphoreGive(manager_copy_mutex);
}

size_t runtime_slot_locked(const char *id) {
    if (runtime_ids) for (size_t slot = 0; slot < AI_USAGE_MAX_INSTANCES; ++slot)
        if (std::strcmp((*runtime_ids)[slot], id) == 0) return slot;
    return AI_USAGE_MAX_INSTANCES;
}

esp_err_t ensure_runtime_buffer_locked(const AiUsageLegacyExport &snapshot) {
    if (snapshot.count == 0) {
        if (runtime_ids) {
            heap_caps_free(runtime_ids);
            runtime_ids = nullptr;
            latest_data.release();
        }
        return ESP_OK;
    }
    if (!runtime_ids) {
        runtime_ids = static_cast<RuntimeIds *>(heap_caps_calloc(1, sizeof(RuntimeIds), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
        if (!runtime_ids) return ESP_ERR_NO_MEM;
    }
    const esp_err_t result = latest_data.init();
    if (result != ESP_OK) return result;
    for (size_t slot = 0; slot < AI_USAGE_MAX_INSTANCES; ++slot) {
        auto &id = (*runtime_ids)[slot];
        if (!id[0]) continue;
        bool retained = false;
        for (size_t i = 0; i < snapshot.count; ++i)
            retained = retained || std::strcmp(id, snapshot.codex[i].id) == 0;
        if (!retained) {
            latest_data.reset(slot, 0);
            id[0] = '\0';
        }
    }
    for (size_t i = 0; i < snapshot.count; ++i) {
        const auto &credential = snapshot.codex[i];
        size_t slot = runtime_slot_locked(credential.id);
        if (slot == AI_USAGE_MAX_INSTANCES) {
            slot = runtime_slot_locked("");
            if (slot == AI_USAGE_MAX_INSTANCES) return ESP_ERR_INVALID_STATE;
            std::strcpy((*runtime_ids)[slot], credential.id);
            latest_data.reset(slot, credential.revision);
            continue;
        }
        AiUsageData ignored_data{};
        component::DataMeta meta{};
        if (!latest_data.copy(slot, credential.revision, ignored_data, meta))
            latest_data.reset(slot, credential.revision);
    }
    return ESP_OK;
}

bool valid_id(const char *id, size_t capacity) {
    if (!valid_text(id, capacity, AI_USAGE_ID_MAX_BYTES, true)) return false;
    for (const char *ch = id; *ch; ++ch) {
        if (!((*ch >= 'A' && *ch <= 'Z') || (*ch >= 'a' && *ch <= 'z') ||
              (*ch >= '0' && *ch <= '9') || *ch == '_' || *ch == '-')) return false;
    }
    return true;
}

esp_err_t validate_store(const AiUsageStore &store) {
    if (store.magic != STORE_MAGIC || store.version != STORE_VERSION || store.reserved != 0 ||
        store.count > AI_USAGE_MAX_INSTANCES) return ESP_ERR_INVALID_SIZE;
    for (size_t index = 0; index < store.count; ++index) {
        const auto &credential = store.codex[index];
        if (credential.language > static_cast<uint8_t>(AiUsageLanguage::English) ||
            credential.reserved[0] != 0 || credential.reserved[1] != 0 || credential.reserved[2] != 0 ||
            !valid_id(credential.id, sizeof(credential.id)) ||
            !valid_text(credential.refresh_token, sizeof(credential.refresh_token),
                        AI_USAGE_REFRESH_TOKEN_MAX_BYTES, true) ||
            !valid_text(credential.account_id, sizeof(credential.account_id),
                        AI_USAGE_ACCOUNT_ID_MAX_BYTES, false) ||
            credential.refresh_issued_at_utc < 0) return ESP_ERR_INVALID_SIZE;
        for (size_t prior = 0; prior < index; ++prior) {
            if (std::strcmp(store.codex[prior].id, credential.id) == 0) return ESP_ERR_INVALID_SIZE;
        }
    }
    return ESP_OK;
}

constexpr size_t persisted_store_size(const AiUsageStore &store) {
    return offsetof(AiUsageStore, codex) + static_cast<size_t>(store.count) * sizeof(CodexCredential);
}

esp_err_t migrate_persisted_store(AiUsageStore &store, size_t stored_size) {
    if (store.version == STORE_VERSION) {
        if (stored_size != sizeof(AiUsageStore) && stored_size != persisted_store_size(store))
            return ESP_ERR_INVALID_SIZE;
        return validate_store(store);
    }
    if (store.version != LEGACY_STORE_VERSION || stored_size > sizeof(AiUsageStoreV1))
        return ESP_ERR_INVALID_SIZE;

    // The loaded blob already lives in PSRAM. Validate and expand it in place;
    // never put full credential stores (including refresh tokens) on main's stack.
    static_assert(offsetof(AiUsageStoreV1, codex) == offsetof(AiUsageStore, codex));
    static_assert(offsetof(CodexCredentialV1, language) == offsetof(CodexCredential, language));
    static_assert(offsetof(CodexCredentialV1, reserved) == offsetof(CodexCredential, reserved));
    static_assert(offsetof(CodexCredentialV1, id) == offsetof(CodexCredential, id));
    static_assert(offsetof(CodexCredentialV1, refresh_token) == offsetof(CodexCredential, refresh_token));
    static_assert(offsetof(CodexCredentialV1, account_id) == offsetof(CodexCredential, account_id));

    auto *bytes = reinterpret_cast<uint8_t *>(&store);
    uint32_t magic = 0;
    uint8_t version = 0;
    uint8_t count = 0;
    uint16_t reserved = 0;
    std::memcpy(&magic, bytes + offsetof(AiUsageStoreV1, magic), sizeof(magic));
    std::memcpy(&version, bytes + offsetof(AiUsageStoreV1, version), sizeof(version));
    std::memcpy(&count, bytes + offsetof(AiUsageStoreV1, count), sizeof(count));
    std::memcpy(&reserved, bytes + offsetof(AiUsageStoreV1, reserved), sizeof(reserved));
    if (magic != STORE_MAGIC || version != LEGACY_STORE_VERSION || reserved != 0 ||
        count > AI_USAGE_MAX_INSTANCES) return ESP_ERR_INVALID_SIZE;

    const size_t expected_size = offsetof(AiUsageStoreV1, codex) +
        static_cast<size_t>(count) * sizeof(CodexCredentialV1);
    if (stored_size != sizeof(AiUsageStoreV1) && stored_size != expected_size)
        return ESP_ERR_INVALID_SIZE;

    const size_t old_records = offsetof(AiUsageStoreV1, codex);
    for (size_t index = 0; index < count; ++index) {
        const size_t record = old_records + index * sizeof(CodexCredentialV1);
        const uint8_t language = bytes[record + offsetof(CodexCredentialV1, language)];
        const uint8_t *reserved_bytes = bytes + record + offsetof(CodexCredentialV1, reserved);
        const char *id = reinterpret_cast<const char *>(bytes + record + offsetof(CodexCredentialV1, id));
        const char *refresh_token = reinterpret_cast<const char *>(
            bytes + record + offsetof(CodexCredentialV1, refresh_token));
        const char *account_id = reinterpret_cast<const char *>(
            bytes + record + offsetof(CodexCredentialV1, account_id));
        if (language > static_cast<uint8_t>(AiUsageLanguage::English) ||
            reserved_bytes[0] != 0 || reserved_bytes[1] != 0 || reserved_bytes[2] != 0 ||
            !valid_id(id, AI_USAGE_ID_MAX_BYTES + 1) ||
            !valid_text(refresh_token, AI_USAGE_REFRESH_TOKEN_MAX_BYTES + 1,
                        AI_USAGE_REFRESH_TOKEN_MAX_BYTES, true) ||
            !valid_text(account_id, AI_USAGE_ACCOUNT_ID_MAX_BYTES + 1,
                        AI_USAGE_ACCOUNT_ID_MAX_BYTES, false)) return ESP_ERR_INVALID_SIZE;
        for (size_t prior = 0; prior < index; ++prior) {
            const size_t prior_record = old_records + prior * sizeof(CodexCredentialV1);
            const char *prior_id = reinterpret_cast<const char *>(
                bytes + prior_record + offsetof(CodexCredentialV1, id));
            if (std::strcmp(prior_id, id) == 0) return ESP_ERR_INVALID_SIZE;
        }
    }

    // Expand from the last record backward so each destination can overlap only
    // records already migrated. Common fields retain their v1 offsets.
    for (size_t index = count; index > 0; --index) {
        const size_t slot = index - 1;
        const size_t source = old_records + slot * sizeof(CodexCredentialV1);
        const size_t destination = offsetof(AiUsageStore, codex) + slot * sizeof(CodexCredential);
        std::memmove(bytes + destination, bytes + source, sizeof(CodexCredentialV1));
        std::memset(bytes + destination + sizeof(CodexCredentialV1), 0,
                    sizeof(CodexCredential) - sizeof(CodexCredentialV1));
        const int64_t unknown_refresh_time = 0;
        std::memcpy(bytes + destination + offsetof(CodexCredential, refresh_issued_at_utc),
                    &unknown_refresh_time, sizeof(unknown_refresh_time));
    }
    store.magic = STORE_MAGIC;
    store.version = STORE_VERSION;
    store.count = count;
    store.reserved = 0;
    return ESP_OK;
}

esp_err_t load_settings() {
    return settings.load_bounded_migrating(NVS_KEY, offsetof(AiUsageStoreV1, codex), migrate_persisted_store);
}

esp_err_t ensure_settings_loaded(bool &was_loaded) {
    if (!update_mutex) return ESP_ERR_INVALID_STATE;
    if (xSemaphoreTake(update_mutex, pdMS_TO_TICKS(250)) != pdTRUE) return ESP_ERR_TIMEOUT;
    was_loaded = initialized;
    esp_err_t result = ESP_OK;
    if (!initialized) {
        result = load_settings();
        if (result == ESP_OK) {
            result = latest_data.init();
            if (result == ESP_OK) initialized = true;
            else (void)settings.unload();
        }
    }
    xSemaphoreGive(update_mutex);
    return result;
}

void unload_settings_locked() {
    const esp_err_t result = settings.unload();
    if (result == ESP_OK) { latest_data.release(); initialized = false; }
    else ESP_LOGW(TAG, "AI usage idle credential store release failed: %s", esp_err_to_name(result));
}

esp_err_t begin_update(AiUsageStore *&candidate) {
    if (!update_mutex || xSemaphoreTake(update_mutex, pdMS_TO_TICKS(250)) != pdTRUE) return ESP_ERR_TIMEOUT;
    if (!initialized) {
        xSemaphoreGive(update_mutex);
        return ESP_ERR_INVALID_STATE;
    }
    candidate = static_cast<AiUsageStore *>(component::settings_blob_allocate(sizeof(AiUsageStore)));
    if (!candidate) {
        xSemaphoreGive(update_mutex);
        return ESP_ERR_NO_MEM;
    }
    std::memset(candidate, 0, sizeof(*candidate));
    settings.read([&](const AiUsageStore &current, uint32_t) {
        if (current.magic == STORE_MAGIC && current.version == STORE_VERSION &&
            current.count <= AI_USAGE_MAX_INSTANCES) {
            candidate->count = current.count;
            for (size_t index = 0; index < current.count; ++index)
                candidate->codex[index] = current.codex[index];
        }
    });
    candidate->magic = STORE_MAGIC;
    candidate->version = STORE_VERSION;
    candidate->reserved = 0;
    return ESP_OK;
}

void end_update(AiUsageStore *candidate) {
    if (candidate) {
        std::memset(candidate, 0, sizeof(*candidate));
        component::settings_blob_free(candidate);
    }
    if (update_mutex) xSemaphoreGive(update_mutex);
}

esp_err_t persist_candidate(AiUsageStore &candidate) {
    const esp_err_t validation = validate_store(candidate);
    if (validation != ESP_OK) return validation;
    bool changed = false;
    const bool erase = candidate.count == 0;
    const esp_err_t persisted = component::active_workset_replace(component::ActiveKind::AiUsage, candidate.count, [&]() {
        return settings.replace_bounded(candidate, erase ? 0 : persisted_store_size(candidate), changed, erase,
                                        [](const AiUsageStore &, uint32_t) {});
    });
    if (persisted != ESP_OK)
        ESP_LOGE(TAG, "Credential persistence failed: %s (%d)",
                 esp_err_to_name(persisted), static_cast<int>(persisted));
    return persisted;
}

void remove_at(AiUsageStore &store, size_t position) {
    if (position >= store.count) return;
    for (size_t index = position + 1; index < store.count; ++index)
        store.codex[index - 1] = store.codex[index];
    --store.count;
    std::memset(&store.codex[store.count], 0, sizeof(store.codex[store.count]));
}
} // namespace

esp_err_t ai_usage_component_init() {
    if (initialized) return ESP_OK;
    update_mutex = xSemaphoreCreateMutexStatic(&update_mutex_storage);
    if (!update_mutex) return ESP_ERR_NO_MEM;
    size_t count = 0;
    size_t stored_size = 0;
    bool found = false;
    esp_err_t result = component::settings_blob_size(NVS_KEY, stored_size, found);
    if (result == ESP_OK && found) {
        result = load_settings();
        if (result == ESP_OK) {
            initialized = true;
            settings.read([&](const AiUsageStore &store, uint32_t) { count = store.count; });
            if (!count) unload_settings_locked();
            if (count) {
                result = latest_data.init();
                for (size_t i = 0; result == ESP_OK && i < count; ++i) {
                    revisions[i] = 1;
                    latest_data.reset(i, revisions[i]);
                }
            }
        }
    }
    // If a saved AI blob exists but cannot be read, reserve its maximum
    // possible active count. This blocks unsafe over-admission without
    // preventing the already-configured weather and printer services from booting.
    const size_t registered_count = result == ESP_OK ? count : AI_USAGE_MAX_INSTANCES;
    const esp_err_t registered = component::active_workset_register(
        component::ActiveKind::AiUsage, registered_count);
    if (registered != ESP_OK) return registered;
    if (result != ESP_OK) {
        ESP_LOGE(TAG, "AI usage credential store unavailable (%s); conservatively reserved=%u; optional service disabled",
                 esp_err_to_name(result), static_cast<unsigned>(registered_count));
        return result;
    }
    // An empty legacy store is still a ready owner shell. The shared manager
    // may publish manager-only instances after this bounded legacy probe.
    initialized = true;
    if (!found) {
        ESP_LOGI(TAG, "AI usage idle; no credential store loaded: instances=0 capacity=%u store_bytes=%u",
                 static_cast<unsigned>(AI_USAGE_MAX_INSTANCES), static_cast<unsigned>(sizeof(AiUsageStore)));
    } else {
        ESP_LOGI(TAG, "Codex instance credential properties loaded: instances=%u capacity=%u store_bytes=%u persisted_blob_bytes=%u",
                 static_cast<unsigned>(count), static_cast<unsigned>(AI_USAGE_MAX_INSTANCES),
                 static_cast<unsigned>(sizeof(AiUsageStore)), static_cast<unsigned>(stored_size));
    }
    return ESP_OK;
}

esp_err_t ai_usage_component_store_codex(const char *id,
                                         const char *refresh_token,
                                         const char *account_id,
                                         AiUsageLanguage language, int64_t refresh_issued_at_utc,
                                         const AiUsageData *data) {
    if (!valid_id(id, id ? AI_USAGE_ID_MAX_BYTES + 1 : 0) ||
        !valid_text(refresh_token, refresh_token ? AI_USAGE_REFRESH_TOKEN_MAX_BYTES + 1 : 0,
                    AI_USAGE_REFRESH_TOKEN_MAX_BYTES, true) ||
        !valid_text(account_id, account_id ? AI_USAGE_ACCOUNT_ID_MAX_BYTES + 1 : 0,
                    AI_USAGE_ACCOUNT_ID_MAX_BYTES, false) ||
        static_cast<uint8_t>(language) > static_cast<uint8_t>(AiUsageLanguage::English) ||
        refresh_issued_at_utc < 0) return ESP_ERR_INVALID_ARG;

    bool settings_were_loaded = false;
    esp_err_t result = ensure_settings_loaded(settings_were_loaded);
    if (result != ESP_OK) return result;
    AiUsageStore *candidate = nullptr;
    result = begin_update(candidate);
    if (result != ESP_OK) {
        if (!settings_were_loaded && update_mutex && xSemaphoreTake(update_mutex, pdMS_TO_TICKS(250)) == pdTRUE) {
            unload_settings_locked();
            xSemaphoreGive(update_mutex);
        }
        return result;
    }
    size_t target = candidate->count;
    for (size_t index = 0; index < candidate->count; ++index) {
        if (std::strcmp(candidate->codex[index].id, id) == 0) {
            target = index;
            break;
        }
    }
    if (target == candidate->count && candidate->count == AI_USAGE_MAX_INSTANCES) {
        end_update(candidate);
        return ESP_ERR_NO_MEM;
    }
    if (target == candidate->count) ++candidate->count;
    CodexCredential &credential = candidate->codex[target];
    std::memset(&credential, 0, sizeof(credential));
    credential.language = static_cast<uint8_t>(language);
    std::snprintf(credential.id, sizeof(credential.id), "%s", id);
    std::snprintf(credential.refresh_token, sizeof(credential.refresh_token), "%s", refresh_token);
    std::snprintf(credential.account_id, sizeof(credential.account_id), "%s", account_id);
    credential.refresh_issued_at_utc = refresh_issued_at_utc;
    result = persist_candidate(*candidate);
    if (result == ESP_OK) {
        revisions[target] = component::next_revision(revisions[target]);
        latest_data.reset(target, revisions[target]);
        if (data) latest_data.publish(target, revisions[target], *data, component::Source::Http,
                                      esp_timer_get_time(), DATA_TTL_US);
    }
    if (result != ESP_OK && !settings_were_loaded) unload_settings_locked();
    end_update(candidate);
    if (result == ESP_OK) component_runtime_notify(COMPONENT_EVENT_CONFIG_CHANGED);
    return result;
}

esp_err_t ai_usage_component_remove(const char *id) {
    if (!valid_id(id, id ? AI_USAGE_ID_MAX_BYTES + 1 : 0)) return ESP_ERR_INVALID_ARG;
    if (!initialized) return ESP_OK;
    AiUsageStore *candidate = nullptr;
    esp_err_t result = begin_update(candidate);
    if (result != ESP_OK) return result;
    size_t target = candidate->count;
    for (size_t index = 0; index < candidate->count; ++index) {
        if (std::strcmp(candidate->codex[index].id, id) == 0) {
            target = index;
            break;
        }
    }
    if (target == candidate->count) {
        end_update(candidate);
        return ESP_OK;
    }
    remove_at(*candidate, target);
    result = persist_candidate(*candidate);
    if (result == ESP_OK) {
        for (size_t i = target; i < candidate->count; ++i) {
            revisions[i] = revisions[i + 1]; latest_data.relocate(i + 1, i);
        }
        revisions[candidate->count] = component::next_revision(revisions[candidate->count]);
        latest_data.reset(candidate->count, revisions[candidate->count]);
    }
    if (result == ESP_OK && candidate->count == 0) unload_settings_locked();
    end_update(candidate);
    if (result == ESP_OK) component_runtime_notify(COMPONENT_EVENT_CONFIG_CHANGED);
    return result;
}

bool ai_usage_component_copy_codex(const char *id,
                                   char *refresh_token, size_t refresh_capacity,
                                   char *account_id, size_t account_capacity, uint32_t *revision,
                                   AiUsageLanguage *language, int64_t *refresh_issued_at_utc, bool *claude) {
    if (refresh_token && refresh_capacity) std::memset(refresh_token, 0, refresh_capacity);
    if (account_id && account_capacity) std::memset(account_id, 0, account_capacity);
    if (revision) *revision = 0;
    if (language) *language = AiUsageLanguage::Default;
    if (refresh_issued_at_utc) *refresh_issued_at_utc = 0;
    if (claude) *claude = false;
    if (!initialized || !valid_id(id, id ? AI_USAGE_ID_MAX_BYTES + 1 : 0) ||
        !refresh_token || refresh_capacity == 0 || !account_id || account_capacity == 0) return false;
    AiUsageLegacyExport *snapshot = nullptr;
    uint32_t ignored_config_revision = 0;
    const esp_err_t copied = lock_manager_ai_export(snapshot, ignored_config_revision);
    if (copied != ESP_OK) return false;
    bool found = false;
    if (snapshot->count <= AI_USAGE_MAX_INSTANCES) {
        for (size_t index = 0; index < snapshot->count; ++index) {
            const AiUsageLegacyCredential &credential = snapshot->codex[index];
            if (std::strcmp(credential.id, id) != 0 || (!claude && credential.claude)) continue;
            if (std::strlen(credential.refresh_token) >= refresh_capacity ||
                std::strlen(credential.account_id) >= account_capacity) break;
            std::strcpy(refresh_token, credential.refresh_token);
            std::strcpy(account_id, credential.account_id);
            if (claude) *claude = credential.claude;
            if (revision) *revision = credential.revision;
            if (language) *language = credential.language;
            if (refresh_issued_at_utc) *refresh_issued_at_utc = credential.refresh_issued_at_utc;
            found = true;
            break;
        }
    }
    if (!found) {
        std::memset(refresh_token, 0, refresh_capacity);
        std::memset(account_id, 0, account_capacity);
        if (revision) *revision = 0;
        if (language) *language = AiUsageLanguage::Default;
        if (refresh_issued_at_utc) *refresh_issued_at_utc = 0;
    }
    unlock_manager_ai_export();
    return found;
}

size_t ai_usage_component_count() {
    if (!initialized) return 0;
    AiUsageLegacyExport *snapshot = nullptr;
    uint32_t ignored_config_revision = 0;
    if (lock_manager_ai_export(snapshot, ignored_config_revision) != ESP_OK) return 0;
    const size_t count = snapshot->count;
    unlock_manager_ai_export();
    return count;
}

esp_err_t ai_usage_component_copy_ids(char (*ids)[AI_USAGE_ID_MAX_BYTES + 1],
                                      uint32_t *out_revisions, size_t capacity,
                                      size_t &count) {
    count = 0;
    if (!initialized || !ids || !out_revisions) return ESP_ERR_INVALID_ARG;
    AiUsageLegacyExport *snapshot = nullptr;
    uint32_t ignored_config_revision = 0;
    esp_err_t result = lock_manager_ai_export(snapshot, ignored_config_revision);
    if (result == ESP_OK) {
        count = snapshot->count;
        if (!count && update_mutex && xSemaphoreTake(update_mutex, portMAX_DELAY) == pdTRUE) {
            result = ensure_runtime_buffer_locked(*snapshot);
            xSemaphoreGive(update_mutex);
        }
        if (capacity < count) result = ESP_ERR_INVALID_SIZE;
        else for (size_t index = 0; index < count; ++index) {
            std::snprintf(ids[index], AI_USAGE_ID_MAX_BYTES + 1, "%s", snapshot->codex[index].id);
            out_revisions[index] = snapshot->codex[index].revision;
        }
    }
    if (snapshot) unlock_manager_ai_export();
    if (result != ESP_OK) count = 0;
    return result;
}

esp_err_t ai_usage_component_rotate(const char *id, uint32_t revision, const char *token,
                                    int64_t refresh_issued_at_utc) {
    if (!token || !valid_text(token, AI_USAGE_REFRESH_TOKEN_MAX_BYTES + 1, AI_USAGE_REFRESH_TOKEN_MAX_BYTES, true) ||
        refresh_issued_at_utc < 0) return ESP_ERR_INVALID_ARG;
    AiUsageStore *candidate = nullptr;
    esp_err_t result = begin_update(candidate);
    if (result != ESP_OK) return result;
    result = ESP_ERR_NOT_FOUND;
    for (size_t i = 0; i < candidate->count; ++i) {
        if (std::strcmp(candidate->codex[i].id, id) || revisions[i] != revision) continue;
        std::snprintf(candidate->codex[i].refresh_token, sizeof(candidate->codex[i].refresh_token), "%s", token);
        candidate->codex[i].refresh_issued_at_utc = refresh_issued_at_utc;
        result = persist_candidate(*candidate); break;
    }
    end_update(candidate); return result;
}

esp_err_t ai_usage_component_configure(const char *id, AiUsageLanguage language) {
    if (static_cast<unsigned>(language) > 2) return ESP_ERR_INVALID_ARG;
    AiUsageStore *candidate = nullptr;
    esp_err_t result = begin_update(candidate);
    if (result != ESP_OK) return result;
    result = ESP_ERR_NOT_FOUND;
    for (size_t i = 0; i < candidate->count; ++i) {
        if (std::strcmp(candidate->codex[i].id, id)) continue;
        candidate->codex[i].language = static_cast<uint8_t>(language);
        result = persist_candidate(*candidate); break;
    }
    end_update(candidate); return result;
}

void ai_usage_component_publish(const char *id, uint32_t revision, const AiUsageData *data, const char *error) {
    if (!initialized || !id || !update_mutex) return;
    AiUsageLegacyExport *snapshot = nullptr;
    uint32_t ignored_config_revision = 0;
    if (lock_manager_ai_export(snapshot, ignored_config_revision, portMAX_DELAY) != ESP_OK) return;
    if (xSemaphoreTake(update_mutex, portMAX_DELAY) != pdTRUE) {
        unlock_manager_ai_export();
        return;
    }
    if (ensure_runtime_buffer_locked(*snapshot) == ESP_OK) {
        for (size_t i = 0; i < snapshot->count; ++i) {
            const auto &credential = snapshot->codex[i];
            if (std::strcmp(credential.id, id) || credential.revision != revision) continue;
            const size_t slot = runtime_slot_locked(id);
            if (data) latest_data.publish(slot, revision, *data, component::Source::Http,
                                          esp_timer_get_time(), DATA_TTL_US);
            else latest_data.fail(slot, revision, error);
            break;
        }
    }
    xSemaphoreGive(update_mutex);
    unlock_manager_ai_export();
}

esp_err_t ai_usage_component_copy_views(AiUsageView *views, size_t capacity, size_t &count) {
    count = 0;
    if (!initialized || !update_mutex) return ESP_ERR_INVALID_STATE;
    AiUsageLegacyExport *snapshot = nullptr;
    uint32_t ignored_config_revision = 0;
    esp_err_t result = lock_manager_ai_export(snapshot, ignored_config_revision);
    if (result != ESP_OK) return result;
    if (xSemaphoreTake(update_mutex, pdMS_TO_TICKS(250)) != pdTRUE) {
        unlock_manager_ai_export();
        return ESP_ERR_TIMEOUT;
    }
    result = ensure_runtime_buffer_locked(*snapshot);
    count = snapshot->count;
    if (views && capacity < count) result = ESP_ERR_INVALID_SIZE;
    if (result == ESP_OK && views) {
        for (size_t i = 0; i < count; ++i) {
            auto &view = views[i]; view = AiUsageView{};
            std::strcpy(view.id, snapshot->codex[i].id);
            view.language = snapshot->codex[i].language;
            view.claude = snapshot->codex[i].claude;
            component::DataMeta meta{};
            latest_data.copy(runtime_slot_locked(view.id), snapshot->codex[i].revision, view.data, meta);
            view.has_data = meta.valid; view.stale = !meta.valid || meta.stale;
            std::snprintf(view.error, sizeof(view.error), "%s", meta.error);
        }
    }
    xSemaphoreGive(update_mutex);
    unlock_manager_ai_export();
    if (result != ESP_OK) count = 0;
    return result;
}

esp_err_t ai_usage_component_export_legacy(AiUsageLegacyExport &out) {
    zero_export(out);
    out.unsupported_providers = AI_USAGE_LEGACY_EXPORT_UNSUPPORTED_CLAUDE;
    if (!initialized || !update_mutex) return ESP_ERR_INVALID_STATE;
    if (xSemaphoreTake(update_mutex, pdMS_TO_TICKS(250)) != pdTRUE) return ESP_ERR_TIMEOUT;
    esp_err_t result = ESP_OK;
    settings.read([&](const AiUsageStore &store, uint32_t) {
        if (store.count > AI_USAGE_MAX_INSTANCES) {
            result = ESP_ERR_INVALID_STATE;
            return;
        }
        out.count = store.count;
        for (size_t i = 0; i < store.count; ++i) {
            const CodexCredential &source = store.codex[i];
            AiUsageLegacyCredential &target = out.codex[i];
            std::memcpy(target.id, source.id, sizeof(target.id));
            std::memcpy(target.refresh_token, source.refresh_token, sizeof(target.refresh_token));
            std::memcpy(target.account_id, source.account_id, sizeof(target.account_id));
            target.language = static_cast<AiUsageLanguage>(source.language);
            target.refresh_issued_at_utc = source.refresh_issued_at_utc;
            target.revision = revisions[i];
            std::memcpy(target.reserved, source.reserved, sizeof(target.reserved));
        }
    });
    xSemaphoreGive(update_mutex);
    if (result != ESP_OK) zero_export(out);
    return result;
}
