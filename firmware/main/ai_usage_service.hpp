#pragma once

#include "ai_usage_component.hpp"
#include "esp_err.h"
#include "esp_http_server.h"

#include <cstddef>
#include <cstdint>

constexpr size_t AI_USAGE_HTTP_URI_HANDLER_COUNT = 8;

esp_err_t ai_usage_service_init();
esp_err_t register_ai_usage_http_handlers(httpd_handle_t server);

namespace ai_usage_service {

// Bounded caller-owned handoff from the OAuth staging owner to the canonical
// component-config transaction. The caller must keep this in PSRAM and wipe it
// after finish_pending returns.
struct PendingCredentialCommit {
    char pending_id[33]{};
    char instance_id[AI_USAGE_ID_MAX_BYTES + 1]{};
    char refresh_token[AI_USAGE_REFRESH_TOKEN_MAX_BYTES + 1]{};
    char account_id[AI_USAGE_ACCOUNT_ID_MAX_BYTES + 1]{};
    AiUsageLanguage language = AiUsageLanguage::Default;
    int64_t refresh_issued_at_utc = 0;
    AiUsageData data{};
    bool claude = false;
};
static_assert(sizeof(PendingCredentialCommit) <= 1024,
              "Pending AI credential handoff exceeded its bounded PSRAM budget");

// claim marks a ready, owner-bound AI preview Committing before copying its
// secrets. Call before taking the manager mutex. finish must run after releasing
// the manager mutex on every path; success clears the preview and publishes its
// usage snapshot against the manager-assigned per-instance revision.
esp_err_t claim_pending(const char *pending_id, const char *owner_ticket,
                        PendingCredentialCommit &out);
esp_err_t finish_pending(PendingCredentialCommit &commit, bool committed,
                         uint32_t config_revision);

} // namespace ai_usage_service
