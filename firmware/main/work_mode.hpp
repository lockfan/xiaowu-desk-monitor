#pragma once

#include <cstdint>
#include "esp_err.h"

enum class WorkMode : uint8_t {
    StaticImages = 1,
    Dashboard = 2,
};

// Load and persist the user's selected home work mode in ESP NVS.
esp_err_t load_work_mode_selection();
esp_err_t set_work_mode_selection(WorkMode mode);
WorkMode get_work_mode_selection();
const char *work_mode_name(WorkMode mode);
