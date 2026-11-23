#pragma once

#include <cstdint>
#include "esp_err.h"

enum class DisplayProfileSelection : uint8_t {
    None = 0,
    Epd037E6 = 1,
    Gdey075T7 = 2,
};

// Load and persist the user's explicit panel selection in the ESP NVS store.
esp_err_t load_display_profile_selection();
esp_err_t set_display_profile_selection(DisplayProfileSelection profile);
DisplayProfileSelection get_display_profile_selection();
