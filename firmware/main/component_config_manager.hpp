#pragma once

#include <cstddef>
#include <cstdint>
#include "esp_err.h"
#include "agenda_today_component.hpp"
#include "ai_usage_component.hpp"
#include "bambu_component.hpp"
#include "clock_date_component.hpp"
#include "countdown_component.hpp"
#include "daily_quote_component.hpp"
#include "dashboard_layout.hpp"
#include "gmail_unread_component.hpp"
#include "weather_component.hpp"

namespace component_config {

// Wire limits are transport ceilings, not a promise that the complete request
// is allocated on an HTTPD task stack. The HTTP adapter stages both buffers in
// PSRAM and rejects larger payloads before dispatch.
constexpr size_t MAX_REQUEST_BYTES = 24 * 1024;
constexpr size_t MAX_RESPONSE_BYTES = 32 * 1024;

// Initializes the static manager after the legacy component stores and layout
// have loaded, but before any network job can run.
esp_err_t init();
bool ready();

// Handles one UTF-8 JSON operation (`read`, `submit`, `status`, or `cancel`).
// The caller owns both bounded buffers. For submit, the manager must copy any
// asynchronous payload it retains before returning. Response bytes are JSON,
// are not NUL-terminated, and may be sent directly as one HTTP response.
// For ai_usage.credentials.authJson={op:"consume-pending",pendingId:...},
// submit must claim the AI service's owner-bound pending record before taking
// the manager mutex, persist its credentials in the canonical instance record,
// then finish the claim after releasing that mutex on every post-claim path.
// Wipe the claimed PSRAM record after finish; never persist via the legacy
// ai_usage_component_store_codex() path. `validated_owner_ticket` is the
// request's already-validated X-MSP-Weather-Token; it is required to claim an
// owner-bound AI pending OAuth record and is never persisted or logged.
esp_err_t handle_json(const uint8_t *request, size_t request_bytes,
                      uint8_t *response, size_t response_capacity,
                      size_t &response_bytes, const char *validated_owner_ticket);

// Runtime readers receive bounded value copies from one published manager
// generation. Secrets are returned only to the owning service for a short
// copy and must be zeroized by the caller after use. These functions never
// return pointers into manager-owned storage.
esp_err_t copy_clock_configs(ClockDateConfig *out, uint32_t *config_revisions,
                             size_t capacity, size_t &count);
esp_err_t copy_weather_configs(WeatherConfig *out, uint32_t *config_revisions,
                               size_t capacity, size_t &count);
esp_err_t copy_bambu_configs(BambuPrinterConfig *out, uint32_t *config_revisions,
                             size_t capacity, size_t &count);
esp_err_t copy_countdown_configs(CountdownConfig *out, uint32_t *config_revisions,
                                 size_t capacity, size_t &count);
esp_err_t copy_daily_quote_configs(DailyQuoteConfig *out, uint32_t *config_revisions,
                                   size_t capacity, size_t &count);
esp_err_t copy_agenda(AgendaTodayLegacyExport &out, uint32_t &config_revision);
esp_err_t copy_gmail(GmailUnreadLegacyExport &out, uint32_t &config_revision);
esp_err_t copy_ai(AiUsageLegacyExport &out, uint32_t &config_revision);
esp_err_t copy_layout(dashboard_layout::Snapshot &out, uint32_t &revision);
// Lightweight layout metadata reads avoid placing the 1.7 KiB layout snapshot
// on task stacks. copy_layout itself requires caller-owned PSRAM storage.
esp_err_t has_layout_items(bool &has_items);
esp_err_t get_layout_revision(uint32_t &revision);
esp_err_t copy_clock_id(char (&id)[dashboard_layout::id_capacity]);

// Provider-owned credential rotation commits through the manager's normal
// worker and dual-slot path, CAS-checking the per-instance Agenda revision.
// refresh_token must be a bounded PSRAM buffer; its contents are copied into
// manager PSRAM staging and cleared before return. The returned revision is
// unchanged for an identical token and advances by one for a rotation.
esp_err_t rotate_agenda_todoist_token(uint32_t expected_config_revision,
                                     const char *refresh_token,
                                     uint32_t &updated_config_revision);

// AI service-owned refresh tokens rotate asynchronously. Persist the rotated
// token and issue time through the same canonical dual-slot transaction.
esp_err_t rotate_ai_usage_token(const char *instance_id,
                               uint32_t expected_config_revision,
                               const char *refresh_token,
                               int64_t refresh_issued_at_utc,
                               uint32_t &updated_config_revision);

} // namespace component_config
