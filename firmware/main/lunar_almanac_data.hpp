#pragma once

#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

namespace lunar_almanac_data {

struct TextView {
    // Points into the embedded table and is not NUL-terminated.
    const char *data;
    size_t size;
};

struct TokenListView {
    const uint8_t *encoded_ids;
    uint8_t count;
};

struct DayView {
    uint16_t year_gan_zhi_token;
    int8_t lunar_month;
    uint8_t lunar_day;
    uint16_t month_gan_zhi_token;
    uint16_t day_gan_zhi_token;
    uint8_t day_deity_index;
    uint8_t hour_pattern_index;
    TokenListView festivals;
    TokenListView solar_terms;
    TokenListView yi;
    TokenListView ji;
};

struct DeityView {
    TextView name;
    TextView category;
    TextView luck;
};

// Read-only, allocation-free access into the embedded firmware data.
// Dates use the Asia/Shanghai civil calendar supplied by the caller.
esp_err_t validate();
esp_err_t lookup(int year, int month, int day, DayView &out);
esp_err_t token(uint16_t token_id, TextView &out);
esp_err_t list_token(const TokenListView &list, uint8_t index, TextView &out);
esp_err_t year_zodiac(const DayView &day, TextView &out);
esp_err_t day_deity(const DayView &day, DeityView &out);
esp_err_t hour_deity(const DayView &day, uint8_t shichen_index, DeityView &out);
esp_err_t shichen_index_for_local_hour(uint8_t hour, uint8_t &out);

} // namespace lunar_almanac_data
