#pragma once

#include <stdint.h>
#include "bambu_component.hpp"
#include "esp_err.h"
#include "component_storage.hpp"

struct BambuPrinterStatus {
    bool configured = false;
    bool connected = false;
    bool state_known = false;
    bool running = false;
    bool metrics_known = false;
    bool last_terminal_event_known = false;
    bool bed_temperature_known = false;
    uint8_t percent = 0;
    uint16_t current_layer = 0;
    uint16_t total_layers = 0;
    uint16_t remaining_minutes = 0;
    uint16_t bed_temperature_deci_c = 0;
    // Volatile monotonic timestamp; intentionally not part of persisted settings.
    int64_t last_terminal_event_us = 0;
    // Read-time projection filled by bambu_service_copy_status().
    uint32_t last_terminal_event_age_seconds = 0;
    int64_t metrics_updated_us = 0;
    int64_t state_updated_us = 0;
};

struct BambuPrinterView {
    char id[49]{};
    char name[33]{};
    uint8_t language = 0; // 0=Chinese, 1=English
    BambuPrinterStatus status{};
    component::DataMeta metadata{};
};

esp_err_t bambu_service_init();
void bambu_service_notify_config_changed();
void bambu_service_notify_network_changed();
void bambu_service_set_ble_security_pending(bool pending);
// Passing nullptr/0 queries the active count. A later copy returns INVALID_SIZE if the list grew.
esp_err_t bambu_service_copy_views(BambuPrinterView *views, size_t capacity, size_t &count);
