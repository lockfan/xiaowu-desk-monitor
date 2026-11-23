#pragma once

#include <cstdint>
#include "cJSON.h"
#include "esp_err.h"

namespace component_config {

// Descriptors are immutable compile-time metadata. The global active-instance
// limit (18) is enforced by DeviceConfigManager after applying a transaction.
struct Descriptor {
    const char *kind;
    uint16_t schema;
    uint8_t max_instances;
    bool supported;
};

const Descriptor *descriptor_for_kind(const char *kind);

// Validate the public settings/credential shape before an adapter reserves
// memory or touches a store. `reason` is an optional stable, non-sensitive code.
esp_err_t validate_settings(const char *kind, uint16_t schema,
                            const cJSON *settings, const char **reason = nullptr);
esp_err_t validate_credentials(const char *kind, const cJSON *credentials,
                               const char **reason = nullptr);

} // namespace component_config
