#pragma once

#include <cstddef>
#include <cstdint>
#include "esp_err.h"

constexpr size_t AI_USAGE_MAX_INSTANCES = 9;
constexpr size_t AI_USAGE_ID_MAX_BYTES = 64;
constexpr size_t AI_USAGE_REFRESH_TOKEN_MAX_BYTES = 512;
constexpr size_t AI_USAGE_ACCOUNT_ID_MAX_BYTES = 128;

enum class AiUsageLanguage : uint8_t { Default = 0, Chinese = 1, English = 2 };

struct AiUsageData {
    int64_t fetched_at_utc = 0;
    int64_t five_hour_reset_at = 0;
    int64_t seven_day_reset_at = 0;
    float five_hour_used = 0;
    float seven_day_used = 0;
    bool has_five_hour = false;
    bool has_seven_day = false;
};
struct AiUsageView {
    char id[AI_USAGE_ID_MAX_BYTES + 1]{};
    AiUsageLanguage language = AiUsageLanguage::Default;
    bool has_data = false;
    bool stale = true;
    bool claude = false;
    char error[48]{};
    AiUsageData data{};
};
static_assert(sizeof(AiUsageView) <= 256);

struct AiUsageLegacyCredential {
    char id[AI_USAGE_ID_MAX_BYTES + 1]{};
    char refresh_token[AI_USAGE_REFRESH_TOKEN_MAX_BYTES + 1]{};
    char account_id[AI_USAGE_ACCOUNT_ID_MAX_BYTES + 1]{};
    AiUsageLanguage language = AiUsageLanguage::Default;
    int64_t refresh_issued_at_utc = 0;
    uint32_t revision = 0;
    bool claude = false;
    uint8_t reserved[2]{};
};
constexpr uint32_t AI_USAGE_LEGACY_EXPORT_UNSUPPORTED_CLAUDE = 1U << 0;
struct AiUsageLegacyExport {
    uint8_t count = 0;
    uint16_t reserved = 0;
    uint32_t unsupported_providers = AI_USAGE_LEGACY_EXPORT_UNSUPPORTED_CLAUDE;
    AiUsageLegacyCredential codex[AI_USAGE_MAX_INSTANCES]{};
};
static_assert(sizeof(AiUsageLegacyExport) <= 8 * 1024,
              "AI usage migration export must remain a bounded caller-owned record");

esp_err_t ai_usage_component_init();

// Internal provider adapter API. The refresh token is never exposed through
// device-state or component snapshot serializers.
esp_err_t ai_usage_component_store_codex(const char *id,
                                         const char *refresh_token,
                                         const char *account_id,
                                         AiUsageLanguage language, int64_t refresh_issued_at_utc,
                                         const AiUsageData *data = nullptr);
esp_err_t ai_usage_component_remove(const char *id);
// Legacy callers accept only Codex. The shared worker requests the provider explicitly.
bool ai_usage_component_copy_codex(const char *id,
                                   char *refresh_token, size_t refresh_capacity,
                                   char *account_id, size_t account_capacity,
                                   uint32_t *revision = nullptr, AiUsageLanguage *language = nullptr,
                                   int64_t *refresh_issued_at_utc = nullptr, bool *claude = nullptr);
esp_err_t ai_usage_component_rotate(const char *id, uint32_t revision, const char *token,
                                    int64_t refresh_issued_at_utc);
esp_err_t ai_usage_component_configure(const char *id, AiUsageLanguage language);
void ai_usage_component_publish(const char *id, uint32_t revision, const AiUsageData *data, const char *error);
esp_err_t ai_usage_component_copy_views(AiUsageView *views, size_t capacity, size_t &count);
size_t ai_usage_component_count();
esp_err_t ai_usage_component_copy_ids(char (*ids)[AI_USAGE_ID_MAX_BYTES + 1],
                                      uint32_t *revisions, size_t capacity,
                                      size_t &count);
// Runtime manager reads reuse one component-owned PSRAM scratch guarded by a
// dedicated mutex; the buffer is zeroized after each copy and never falls back
// to internal heap.
// Caller must place `out` in PSRAM (capacity sizeof(AiUsageLegacyExport)) and
// zeroize it after use. Copies all persisted Codex credential fields and the
// matching runtime revision; volatile usage snapshots are not in the legacy
// settings store. Claude is explicitly unsupported: the current store only has
// Codex records. update/settings locks cover one bounded copy of at most nine
// records. No NVS writes, network requests, or logs occur.
esp_err_t ai_usage_component_export_legacy(AiUsageLegacyExport &out);
