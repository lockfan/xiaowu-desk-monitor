#pragma once

#include <cstddef>
#include <cstdint>
#include "esp_err.h"

constexpr size_t BAMBU_MAX_PRINTERS = 9;
constexpr size_t BAMBU_ID_MAX_BYTES = 48;
constexpr size_t BAMBU_NAME_MAX_BYTES = 32;

struct BambuPrinterConfig {
    char id[BAMBU_ID_MAX_BYTES + 1]{};
    char name[BAMBU_NAME_MAX_BYTES + 1]{};
    char printer_ip[16]{};
    char access_code[9]{};
    uint8_t language = 0; // 0=Chinese, 1=English
};

esp_err_t bambu_component_init();
// Runtime service copy. Caller buffer holds up to BAMBU_MAX_PRINTERS records;
// nullptr/0 queries the active count.
esp_err_t bambu_component_copy_configs(BambuPrinterConfig *configs, size_t capacity, size_t &count);
// One-time legacy export of the full persisted config, including access_code.
// Caller buffer holds up to BAMBU_MAX_PRINTERS records; nullptr/0 queries the
// count. Copies under the store read mutex with no allocation or task-stack
// record array. Use caller-owned PSRAM; no internal fallback is performed.
// Caller must securely clear the returned credentials.
esp_err_t bambu_component_export_legacy_configs(BambuPrinterConfig *configs, size_t capacity,
                                                size_t &count);
esp_err_t register_bambu_config_endpoint();
#if CONFIG_MSP_ENABLE_FAULT_INJECTION_SELFTEST
esp_err_t bambu_component_fault_test_bam2_migration();
esp_err_t bambu_component_fault_test_legacy_migration();
#endif
