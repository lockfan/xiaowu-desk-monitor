#pragma once

#include <cstddef>
#include <cstdint>
#include "component_storage.hpp"
#include "esp_err.h"

constexpr size_t DAILY_QUOTE_MAX_INSTANCES = 1;
constexpr size_t DAILY_QUOTE_ID_MAX_BYTES = 64;
constexpr size_t DAILY_QUOTE_CUSTOM_MAX = 5;
constexpr size_t DAILY_QUOTE_CUSTOM_TEXT_MAX_BYTES = 80;
constexpr size_t DAILY_QUOTE_TEXT_MAX_BYTES = 320;

enum class DailyQuoteMode : uint8_t { Automatic = 0, Custom = 1 };
enum class DailyQuoteLanguage : uint8_t { Chinese = 0, English = 1 };

struct DailyQuoteConfig {
    char id[DAILY_QUOTE_ID_MAX_BYTES + 1]{};
    DailyQuoteMode mode = DailyQuoteMode::Automatic;
    DailyQuoteLanguage language = DailyQuoteLanguage::Chinese;
    uint8_t custom_count = 0;
    uint8_t reserved = 0;
    char custom[DAILY_QUOTE_CUSTOM_MAX][DAILY_QUOTE_CUSTOM_TEXT_MAX_BYTES + 1]{};
};

struct DailyQuoteSnapshot {
    bool valid = false;
    bool synchronized = false;
    uint16_t catalog_index = 0;
    uint16_t reserved = 0;
    char date[11]{};
    char text[DAILY_QUOTE_TEXT_MAX_BYTES + 1]{};
    char author[64]{};
};

struct DailyQuoteComponentView {
    char id[DAILY_QUOTE_ID_MAX_BYTES + 1]{};
    DailyQuoteMode mode = DailyQuoteMode::Automatic;
    DailyQuoteLanguage language = DailyQuoteLanguage::Chinese;
    DailyQuoteSnapshot data{};
    component::DataMeta meta{};
};

esp_err_t daily_quote_component_init();
bool daily_quote_component_ready();
esp_err_t daily_quote_component_replace_begin();
esp_err_t daily_quote_component_replace_put(const DailyQuoteConfig &config);
esp_err_t daily_quote_component_replace_custom(const char *id, size_t index, const char *text);
esp_err_t daily_quote_component_replace_commit();
void daily_quote_component_replace_abort();
esp_err_t daily_quote_component_copy_views(DailyQuoteComponentView *views, size_t capacity, size_t &count);
// One-time legacy export including all custom quote text. `configs` is
// caller-owned storage for up to DAILY_QUOTE_MAX_INSTANCES records;
// nullptr/0 queries the count. Copies under the store read mutex without
// allocation or a task-stack record array. Use caller-owned PSRAM; no internal
// fallback is performed.
esp_err_t daily_quote_component_export_legacy_configs(DailyQuoteConfig *configs, size_t capacity,
                                                      size_t &count);
esp_err_t register_daily_quote_config_endpoint();
