#pragma once

#include "dashboard_layout_schema.hpp"
#include "dashboard_field_index.hpp"
#include "esp_err.h"

namespace dashboard_layout {
esp_err_t init();
bool ready();
esp_err_t replace_begin();
esp_err_t replace_put(const Item &item);
esp_err_t replace_commit();
void replace_abort();
// When the canonical manager is ready, snapshot storage must be PSRAM-backed.
// Use has_items()/copy_clock_id() for stack-safe metadata reads.
esp_err_t copy_snapshot(Snapshot &snapshot);
esp_err_t has_items(bool &has_items);
// Metadata-only read for the single active device time component.
esp_err_t copy_clock_id(char (&id)[id_capacity]);
// Pure index build over an already-owned snapshot; does not save or refresh.
esp_err_t build_component_index(const Snapshot &snapshot,
                                dashboard_field_index::Component *components,
                                size_t capacity, size_t &count);
esp_err_t register_endpoint();
} // namespace dashboard_layout
