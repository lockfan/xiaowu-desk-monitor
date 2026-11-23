#pragma once

#include <cstddef>
#include <cstdint>
#include "esp_err.h"
#include "component_storage.hpp"

constexpr size_t CLOCK_DATE_MAX_INSTANCES = 18;
constexpr size_t CLOCK_DATE_ID_MAX_BYTES = 64;

enum class ClockDateLanguage : uint8_t { Default = 0, Chinese = 1, English = 2 };

struct ClockDateConfig {
    char id[CLOCK_DATE_ID_MAX_BYTES + 1]{};
    ClockDateLanguage language = ClockDateLanguage::Default;
    char time_zone[81] = "Asia/Shanghai";
};

struct ClockDateSnapshot {
    char time[6]{};
    char date[64]{};
    int64_t unix_seconds = 0;
    bool valid = false;
    bool synchronized = false;
};

struct ClockDateComponentView {
    ClockDateConfig config{};
    ClockDateSnapshot data{};
    component::DataMeta meta{};
};

esp_err_t clock_date_component_init();
esp_err_t clock_date_component_replace_begin();
esp_err_t clock_date_component_replace_put(const ClockDateConfig &config);
esp_err_t clock_date_component_replace_commit();
void clock_date_component_replace_abort();
esp_err_t clock_date_component_get(const char *id, ClockDateConfig &config,
                                   ClockDateSnapshot &snapshot, bool &found,
                                   component::DataMeta *metadata = nullptr);
// Passing nullptr/0 queries the active count. A later copy returns INVALID_SIZE if the list grew.
esp_err_t clock_date_component_copy_views(ClockDateComponentView *views, size_t capacity,
                                          size_t &count);
// One-time legacy export. `configs` is caller-owned storage for up to
// CLOCK_DATE_MAX_INSTANCES records; nullptr/0 queries the count. Copies only
// persisted settings while holding the store read mutex; no snapshot data,
// NVS writes, allocation, or task-stack record array. Caller controls buffer
// placement (use the caller's PSRAM staging buffer; no internal fallback).
esp_err_t clock_date_component_export_legacy_configs(ClockDateConfig *configs, size_t capacity,
                                                     size_t &count);
esp_err_t register_clock_config_endpoint();
