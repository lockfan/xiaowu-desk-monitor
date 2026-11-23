#pragma once

#include <cstddef>
#include <cstdint>
#include "component_storage.hpp"
#include "esp_err.h"

constexpr size_t AGENDA_TODAY_MAX_ITEMS = 20;
constexpr size_t AGENDA_TODAY_ID_MAX_BYTES = 32;
constexpr size_t AGENDA_TODAY_TITLE_MAX_BYTES = 48;

enum class AgendaSourceMode : uint8_t { ManualHttp = 0, Todoist = 1, Dida365 = 2 };
enum class AgendaLanguage : uint8_t { Default = 0, Chinese = 1, English = 2 };

struct AgendaComponentSettings {
    bool configured = false;
    AgendaSourceMode source = AgendaSourceMode::ManualHttp;
    bool privacy = false;
    AgendaLanguage language = AgendaLanguage::Default;
};

struct AgendaManualItem {
    char id[AGENDA_TODAY_ID_MAX_BYTES + 1]{};
    char title[AGENDA_TODAY_TITLE_MAX_BYTES + 1]{};
    char due_date[11]{};
    char due_time[9]{}; // Empty for an all-day date; otherwise HH:MM:SS.
    char completed_date[11]{}; // Component-local date captured when completed.
    int64_t completed_at_utc = 0;
    uint8_t completed = 0;
    uint8_t highest_priority = 0;
    uint8_t reserved[6]{};
};

struct AgendaSnapshotItem {
    char id[AGENDA_TODAY_ID_MAX_BYTES + 1]{};
    char title[AGENDA_TODAY_TITLE_MAX_BYTES + 1]{};
    char due_date[11]{};
    char due_time[9]{};
    uint8_t completed = 0;
    uint8_t highest_priority = 0;
    uint8_t overdue = 0;
    uint8_t reserved = 0;
    int64_t completed_at_utc = 0;
};

struct AgendaTodaySnapshot {
    bool valid = false;
    bool synchronized = false;
    bool stale = false;
    bool truncated = false;
    uint8_t item_count = 0;
    uint16_t total_count = 0;
    uint16_t completed_count = 0;
    uint16_t pending_count = 0;
    uint16_t overdue_count = 0;
    uint32_t revision = 0;
    char date[11]{};
    AgendaSnapshotItem items[AGENDA_TODAY_MAX_ITEMS]{};
};

struct AgendaTodayComponentView {
    char id[33]{};
    AgendaComponentSettings settings{};
    AgendaTodaySnapshot data{};
    component::DataMeta meta{};
};

enum class AgendaLegacyCredentialKind : uint8_t { None = 0, Todoist = 1, Dida365 = 2, UnsupportedUnclassified = 3 };
constexpr uint32_t AGENDA_LEGACY_EXPORT_UNSUPPORTED_GATEWAY_URL = 1U << 0;
struct AgendaTodayLegacyExport {
    AgendaComponentSettings settings{};
    AgendaLegacyCredentialKind credential_kind = AgendaLegacyCredentialKind::None;
    uint8_t manual_item_count = 0;
    bool config_present = false;
    bool manual_store_present = false;
    uint32_t unsupported_fields = AGENDA_LEGACY_EXPORT_UNSUPPORTED_GATEWAY_URL;
    uint32_t config_revision = 0;
    uint32_t manual_store_revision = 0;
    uint8_t manual_store_configured = 0;
    uint8_t manual_store_source = 0;
    uint8_t manual_store_privacy = 0;
    uint8_t manual_store_language = 0;
    char todoist_client_id[97]{};
    char legacy_gateway_base_url[97]{};
    // Holds the single persisted provider-token union. Interpret only when
    // credential_kind is Todoist or Dida365; otherwise it is unclassified.
    char provider_token[257]{};
    AgendaManualItem manual_items[AGENDA_TODAY_MAX_ITEMS]{};
};
static_assert(sizeof(AgendaTodayLegacyExport) <= 4096,
              "Agenda migration export must remain a bounded caller-owned record");

esp_err_t agenda_today_component_init();
// Reconcile the provider runtime with the canonical component-config snapshot.
// Called after the manager becomes ready and after a committed agenda change.
esp_err_t agenda_today_component_sync_manager_config();
bool agenda_today_component_ready();
esp_err_t agenda_today_component_set_settings(const AgendaComponentSettings &settings);
esp_err_t agenda_today_component_set_todoist_credentials(const char *client_id,
                                                         const char *refresh_token);
esp_err_t agenda_today_component_set_dida_credentials(const char *api_token);
esp_err_t agenda_today_component_copy_settings(AgendaComponentSettings &settings, size_t &item_count);
esp_err_t agenda_today_component_upsert(const AgendaManualItem &item);
esp_err_t agenda_today_component_delete(const char *id);
esp_err_t agenda_today_component_copy_manual_page(size_t offset, AgendaComponentSettings &settings,
                                                  AgendaManualItem *item, size_t &count, bool &found);
esp_err_t agenda_today_component_copy_views(AgendaTodayComponentView *views, size_t capacity,
                                            size_t &count);
// Manager-backed copy APIs share one PSRAM scratch retained by the component,
// serialized by lifecycle_mutex and zeroized after each read; no per-call
// scratch allocation or internal-heap fallback is used.
// Caller must place `out` in PSRAM (capacity sizeof(AgendaTodayLegacyExport))
// and zeroize it after use because it can contain provider credentials. Copies
// are read-only; no NVS writes, network requests, or logs occur. lifecycle lock
// is held while two bounded settings snapshots are copied (at most 20 items);
// the first call can also lazily read the two bounded NVS blobs. Retired gateway
// URL is copied for recovery and marked unsupported by the current schema.
// ESP_ERR_NOT_SUPPORTED means data was copied, but a nonempty token existed
// while source=ManualHttp and its provider cannot be identified from storage.
esp_err_t agenda_today_component_export_legacy(AgendaTodayLegacyExport &out);
esp_err_t register_agenda_today_config_endpoint();
