#pragma once

#include <cstddef>
#include <cstdint>
#include "component_storage.hpp"
#include "esp_err.h"

constexpr size_t COUNTDOWN_MAX_INSTANCES = 18;
constexpr size_t COUNTDOWN_ID_MAX_BYTES = 64;

struct CountdownConfig {
    char id[COUNTDOWN_ID_MAX_BYTES + 1]{};
    char name[49]{};
    char date[11]{};
    char start_date[11]{};
    char preset_id[24]{};
    char icon_id[16]{};
    bool repeat = false;
    bool count_up = false;
};

struct CountdownSnapshot {
    bool valid = false;
    bool synchronized = false;
    bool reverse = false;
    bool today = false;
    bool cumulative = false;
    bool milestone = false;
    int32_t days = 0;
    uint8_t progress_percent = 0;
    uint16_t years = 0;
    uint8_t months = 0;
    uint8_t days_remainder = 0;
    char today_date[11]{};
    char date_label[11]{};
    char prefix[8]{};
    char number[16]{};
    char unit[8]{};
    char side[32]{};
    char footer_left[40]{};
    char footer_right[32]{};
};

struct CountdownComponentView {
    CountdownConfig config{};
    CountdownSnapshot data{};
    component::DataMeta meta{};
};

esp_err_t countdown_component_init();
esp_err_t countdown_component_replace_begin();
esp_err_t countdown_component_replace_put(const CountdownConfig &config);
esp_err_t countdown_component_replace_commit();
void countdown_component_replace_abort();
// Passing nullptr/0 queries the active count. A later copy returns INVALID_SIZE if the list grew.
esp_err_t countdown_component_copy_views(CountdownComponentView *views, size_t capacity, size_t &count);
// One-time legacy export. `configs` is caller-owned storage for up to
// COUNTDOWN_MAX_INSTANCES records; nullptr/0 queries the count. Copies only
// persisted settings under the store read mutex; no snapshot data, NVS writes,
// allocation, or task-stack record array. Use caller-owned PSRAM; no internal
// fallback is performed.
esp_err_t countdown_component_export_legacy_configs(CountdownConfig *configs, size_t capacity,
                                                     size_t &count);
esp_err_t register_countdown_config_endpoint();
