#pragma once

#include <cstddef>
#include <cstdint>
#include "component_storage.hpp"
#include "esp_err.h"

constexpr size_t GMAIL_UNREAD_ID_MAX_BYTES = 32;

struct GmailUnreadSnapshot {
    uint32_t unread_count = 0;
    int64_t fetched_at_utc = 0;
};

struct GmailUnreadComponentView {
    char id[GMAIL_UNREAD_ID_MAX_BYTES + 1]{};
    bool configured = false;
    GmailUnreadSnapshot data{};
    component::DataMeta meta{};
};

constexpr uint32_t GMAIL_LEGACY_EXPORT_UNSUPPORTED_CLIENT_ID = 1U << 0;
constexpr uint32_t GMAIL_LEGACY_EXPORT_UNSUPPORTED_CLIENT_SECRET = 1U << 1;
struct GmailUnreadLegacyExport {
    bool configured = false;
    uint32_t generation = 0;
    uint32_t settings_revision = 0;
    uint32_t unsupported_fields = GMAIL_LEGACY_EXPORT_UNSUPPORTED_CLIENT_ID |
                                  GMAIL_LEGACY_EXPORT_UNSUPPORTED_CLIENT_SECRET;
    char id[GMAIL_UNREAD_ID_MAX_BYTES + 1]{};
    char refresh_token[513]{};
};
static_assert(sizeof(GmailUnreadLegacyExport) <= 640,
              "Gmail migration export must remain a bounded caller-owned record");

esp_err_t gmail_unread_component_init();
// Bounded read-only legacy-store preparation for DeviceConfigManager import.
// Does not allocate runtime snapshots/caches or register scheduler jobs.
esp_err_t gmail_unread_component_prepare_legacy();
bool gmail_unread_component_ready();
esp_err_t gmail_unread_component_set_credentials(const char *instance_id,
                                                const char *refresh_token);
esp_err_t gmail_unread_component_remove(const char *instance_id);
esp_err_t gmail_unread_component_copy_views(GmailUnreadComponentView *views,
                                            size_t capacity,
                                            size_t &count);
// Runtime manager reads reuse one component-owned PSRAM scratch guarded by a
// dedicated mutex; the buffer is zeroized after each copy and never falls back
// to internal heap.
// Caller must place `out` in PSRAM (capacity sizeof(GmailUnreadLegacyExport))
// and zeroize it after use. Copies only persisted id/generation/configured and
// refresh token. Current storage has no client_id/client_secret; these are
// reported unsupported. `gmail_unread_component_prepare_legacy()` must run
// first; the active-settings lock is held for one fixed copy.
esp_err_t gmail_unread_component_export_legacy(GmailUnreadLegacyExport &out);
esp_err_t register_gmail_unread_config_endpoint();

