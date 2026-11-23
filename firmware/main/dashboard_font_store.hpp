#pragma once

#include "dashboard_fonts.hpp"
#include "esp_err.h"

namespace dashboard_font_store {
// Maps the immutable device font bundle from the reserved assets range. The
// mapping and catalog remain valid for the lifetime of the running image.
esp_err_t initialize();
bool ready();
const dashboard_fonts::Catalog *catalog();
// Native U8g2 Fusion T12 bytes are mapped in the same immutable asset bundle.
const uint8_t *fusion_t12_data(size_t &bytes);
} // namespace dashboard_font_store
