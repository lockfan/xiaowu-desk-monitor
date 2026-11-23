#include "lunar_almanac_data.hpp"

#include <limits.h>
#include <stdint.h>
#include <string.h>

extern "C" {
extern const uint8_t _binary_lunar_almanac_2026_2050_bin_start[];
extern const uint8_t _binary_lunar_almanac_2026_2050_bin_end[];
}

namespace lunar_almanac_data {
namespace {

constexpr size_t HEADER_BYTES = 29;
constexpr uint8_t SCHEMA_VERSION = 2;
constexpr int DATA_START_YEAR = 2026;
constexpr int DATA_END_YEAR = 2050;
constexpr uint32_t EXPECTED_RECORD_COUNT = 9131;
constexpr uint8_t SHICHEN_COUNT = 12;

struct Layout {
    const uint8_t *token_offsets;
    const uint8_t *dictionary;
    const uint8_t *deity_metadata;
    const uint8_t *hour_patterns;
    const uint8_t *day_offsets;
    const uint8_t *records;
    size_t dictionary_bytes;
    size_t record_bytes;
    uint16_t token_count;
    uint8_t deity_count;
    uint8_t pattern_count;
    uint32_t record_count;
};

uint16_t read_u16(const uint8_t *p) {
    return static_cast<uint16_t>(p[0]) |
        static_cast<uint16_t>(static_cast<uint16_t>(p[1]) << 8);
}

uint32_t read_u32(const uint8_t *p) {
    return static_cast<uint32_t>(p[0]) |
        (static_cast<uint32_t>(p[1]) << 8) |
        (static_cast<uint32_t>(p[2]) << 16) |
        (static_cast<uint32_t>(p[3]) << 24);
}

uint32_t read_u24(const uint8_t *p) {
    return static_cast<uint32_t>(p[0]) |
        (static_cast<uint32_t>(p[1]) << 8) |
        (static_cast<uint32_t>(p[2]) << 16);
}

bool add_section(size_t &cursor, size_t bytes, size_t total) {
    if (cursor > total || bytes > total - cursor) return false;
    cursor += bytes;
    return true;
}

bool load_layout(Layout &layout) {
    const size_t image_bytes = static_cast<size_t>(
        _binary_lunar_almanac_2026_2050_bin_end - _binary_lunar_almanac_2026_2050_bin_start);
    const uint8_t *const image = _binary_lunar_almanac_2026_2050_bin_start;
    if (image_bytes < HEADER_BYTES || image[0] != 'L' || image[1] != 'A' ||
        image[2] != 'L' || image[3] != 'M' || image[4] != SCHEMA_VERSION ||
        read_u16(image + 5) != DATA_START_YEAR || read_u16(image + 7) != DATA_END_YEAR) {
        return false;
    }

    layout.record_count = read_u32(image + 9);
    layout.token_count = read_u16(image + 13);
    layout.deity_count = image[15];
    layout.pattern_count = image[16];
    const uint32_t token_directory_bytes = read_u32(image + 17);
    const uint32_t dictionary_bytes = read_u32(image + 21);
    const uint32_t day_directory_bytes = read_u32(image + 25);
    if (layout.record_count != EXPECTED_RECORD_COUNT || layout.token_count == 0 ||
        layout.deity_count == 0 || layout.deity_count > 16 || layout.pattern_count == 0 ||
        token_directory_bytes != static_cast<uint32_t>(layout.token_count) * 2U ||
        day_directory_bytes != (layout.record_count + 1U) * 3U) {
        return false;
    }

    size_t cursor = HEADER_BYTES;
    if (!add_section(cursor, token_directory_bytes, image_bytes)) return false;
    layout.token_offsets = image + HEADER_BYTES;
    layout.dictionary = image + cursor;
    layout.dictionary_bytes = dictionary_bytes;
    if (!add_section(cursor, dictionary_bytes, image_bytes)) return false;
    layout.deity_metadata = image + cursor;
    if (!add_section(cursor, static_cast<size_t>(layout.deity_count) * 3U, image_bytes)) return false;
    layout.hour_patterns = image + cursor;
    if (!add_section(cursor, static_cast<size_t>(layout.pattern_count) * 6U, image_bytes)) return false;
    layout.day_offsets = image + cursor;
    if (!add_section(cursor, day_directory_bytes, image_bytes)) return false;
    layout.records = image + cursor;
    layout.record_bytes = image_bytes - cursor;

    if (read_u24(layout.day_offsets) != 0 ||
        read_u24(layout.day_offsets + static_cast<size_t>(layout.record_count) * 3U) != layout.record_bytes) {
        return false;
    }
    return true;
}

bool token_view(const Layout &layout, uint16_t token_id, TextView &out) {
    if (token_id >= layout.token_count) return false;
    const uint16_t offset = read_u16(layout.token_offsets + static_cast<size_t>(token_id) * 2U);
    if (offset >= layout.dictionary_bytes) return false;
    const uint8_t length = layout.dictionary[offset];
    if (static_cast<size_t>(length) > layout.dictionary_bytes - offset - 1U) return false;
    out.data = reinterpret_cast<const char *>(layout.dictionary + offset + 1U);
    out.size = length;
    return true;
}

bool parse_list(const uint8_t *&cursor, const uint8_t *end, uint16_t token_count,
                TokenListView &out) {
    if (cursor >= end) return false;
    const uint8_t count = *cursor++;
    if (static_cast<size_t>(end - cursor) < static_cast<size_t>(count)) return false;
    for (uint8_t index = 0; index < count; ++index) {
        if (cursor[index] >= token_count) return false;
    }
    out.encoded_ids = cursor;
    out.count = count;
    cursor += static_cast<size_t>(count);
    return true;
}

bool is_leap_year(int year) {
    return year % 4 == 0 && (year % 100 != 0 || year % 400 == 0);
}

uint32_t days_before_year(int year) {
    const uint32_t prior = static_cast<uint32_t>(year - 1);
    return prior * 365U + prior / 4U - prior / 100U + prior / 400U;
}

bool date_to_index(int year, int month, int day, uint32_t &index) {
    if (month < 1 || month > 12 || day < 1) return false;
    if (year < DATA_START_YEAR || year > DATA_END_YEAR) return false;
    static constexpr uint8_t month_days[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    const int days_this_month = month_days[month - 1] + ((month == 2 && is_leap_year(year)) ? 1 : 0);
    if (day > days_this_month) return false;
    uint32_t day_of_year = static_cast<uint32_t>(day - 1);
    for (int current_month = 1; current_month < month; ++current_month) {
        day_of_year += month_days[current_month - 1];
        if (current_month == 2 && is_leap_year(year)) ++day_of_year;
    }
    index = days_before_year(year) - days_before_year(DATA_START_YEAR) + day_of_year;
    return index < EXPECTED_RECORD_COUNT;
}

esp_err_t deity_at(const Layout &layout, uint8_t deity_index, DeityView &out) {
    if (deity_index >= layout.deity_count) return ESP_ERR_INVALID_RESPONSE;
    const uint8_t *entry = layout.deity_metadata + static_cast<size_t>(deity_index) * 3U;
    const uint16_t name_id = entry[0];
    const uint16_t category_id = entry[1];
    const uint16_t luck_id = entry[2];
    if (!token_view(layout, name_id, out.name) || !token_view(layout, category_id, out.category) ||
        !token_view(layout, luck_id, out.luck)) {
        return ESP_ERR_INVALID_RESPONSE;
    }
    return ESP_OK;
}

} // namespace

esp_err_t validate() {
    Layout layout{};
    if (!load_layout(layout)) return ESP_ERR_INVALID_RESPONSE;

    for (uint16_t token_id = 0; token_id < layout.token_count; ++token_id) {
        TextView text{};
        if (!token_view(layout, token_id, text)) return ESP_ERR_INVALID_RESPONSE;
    }
    for (uint8_t deity_index = 0; deity_index < layout.deity_count; ++deity_index) {
        DeityView deity{};
        if (deity_at(layout, deity_index, deity) != ESP_OK) return ESP_ERR_INVALID_RESPONSE;
    }
    for (uint8_t pattern_index = 0; pattern_index < layout.pattern_count; ++pattern_index) {
        const uint8_t *pattern = layout.hour_patterns + static_cast<size_t>(pattern_index) * 6U;
        for (uint8_t hour_index = 0; hour_index < SHICHEN_COUNT; ++hour_index) {
            const uint8_t packed = pattern[hour_index / 2U];
            const uint8_t deity_index = (hour_index % 2U == 0) ? (packed & 0x0fU) : (packed >> 4U);
            if (deity_index >= layout.deity_count) return ESP_ERR_INVALID_RESPONSE;
        }
    }
    return ESP_OK;
}

esp_err_t lookup(int year, int month, int day, DayView &out) {
    out = DayView{};
    uint32_t record_index = 0;
    if (!date_to_index(year, month, day, record_index)) {
        if (year < DATA_START_YEAR || year > DATA_END_YEAR) return ESP_ERR_NOT_SUPPORTED;
        return ESP_ERR_INVALID_ARG;
    }

    Layout layout{};
    if (!load_layout(layout)) return ESP_ERR_INVALID_RESPONSE;
    const uint32_t begin = read_u24(layout.day_offsets + static_cast<size_t>(record_index) * 3U);
    const uint32_t end = read_u24(layout.day_offsets + static_cast<size_t>(record_index + 1U) * 3U);
    if (begin >= end || end > layout.record_bytes) return ESP_ERR_INVALID_RESPONSE;
    const uint8_t *cursor = layout.records + begin;
    const uint8_t *const record_end = layout.records + end;
    if (static_cast<size_t>(record_end - cursor) < 7U) return ESP_ERR_INVALID_RESPONSE;

    out.year_gan_zhi_token = cursor[0];
    const uint8_t month_code = cursor[1];
    const uint8_t month_value = month_code & 0x7fU;
    if (month_value == 0 || month_value > 12 || cursor[2] == 0 || cursor[2] > 30) return ESP_ERR_INVALID_RESPONSE;
    out.lunar_month = (month_code & 0x80U) ? -static_cast<int8_t>(month_value) : static_cast<int8_t>(month_value);
    out.lunar_day = cursor[2];
    out.day_deity_index = cursor[3];
    out.hour_pattern_index = cursor[4];
    out.month_gan_zhi_token = cursor[5];
    out.day_gan_zhi_token = cursor[6];
    if (out.day_deity_index >= layout.deity_count || out.hour_pattern_index >= layout.pattern_count ||
        out.year_gan_zhi_token >= layout.token_count || out.month_gan_zhi_token >= layout.token_count ||
        out.day_gan_zhi_token >= layout.token_count) {
        return ESP_ERR_INVALID_RESPONSE;
    }
    cursor += 7;

    if (!parse_list(cursor, record_end, layout.token_count, out.festivals) ||
        !parse_list(cursor, record_end, layout.token_count, out.solar_terms) ||
        !parse_list(cursor, record_end, layout.token_count, out.yi) ||
        !parse_list(cursor, record_end, layout.token_count, out.ji) || cursor != record_end) {
        out = DayView{};
        return ESP_ERR_INVALID_RESPONSE;
    }
    return ESP_OK;
}

esp_err_t token(uint16_t token_id, TextView &out) {
    out = TextView{};
    Layout layout{};
    if (!load_layout(layout)) return ESP_ERR_INVALID_RESPONSE;
    return token_view(layout, token_id, out) ? ESP_OK : ESP_ERR_INVALID_ARG;
}

esp_err_t list_token(const TokenListView &list, uint8_t index, TextView &out) {
    out = TextView{};
    if (index >= list.count || !list.encoded_ids) return ESP_ERR_INVALID_ARG;
    return token(list.encoded_ids[index], out);
}

esp_err_t year_zodiac(const DayView &day, TextView &out) {
    out = TextView{};
    TextView year_gan_zhi{};
    const esp_err_t result = token(day.year_gan_zhi_token, year_gan_zhi);
    if (result != ESP_OK) return result;
    if (year_gan_zhi.size != 6U) return ESP_ERR_INVALID_RESPONSE;
    static constexpr const char *branches[] = {"子", "丑", "寅", "卯", "辰", "巳", "午", "未", "申", "酉", "戌", "亥"};
    static constexpr const char *zodiacs[] = {"鼠", "牛", "虎", "兔", "龙", "蛇", "马", "羊", "猴", "鸡", "狗", "猪"};
    for (size_t index = 0; index < 12U; ++index) {
        if (memcmp(year_gan_zhi.data + 3U, branches[index], 3U) == 0) {
            out.data = zodiacs[index];
            out.size = 3U;
            return ESP_OK;
        }
    }
    return ESP_ERR_INVALID_RESPONSE;
}

esp_err_t day_deity(const DayView &day, DeityView &out) {
    out = DeityView{};
    Layout layout{};
    if (!load_layout(layout)) return ESP_ERR_INVALID_RESPONSE;
    return deity_at(layout, day.day_deity_index, out);
}

esp_err_t hour_deity(const DayView &day, uint8_t shichen_index, DeityView &out) {
    out = DeityView{};
    if (shichen_index >= SHICHEN_COUNT) return ESP_ERR_INVALID_ARG;
    Layout layout{};
    if (!load_layout(layout)) return ESP_ERR_INVALID_RESPONSE;
    if (day.hour_pattern_index >= layout.pattern_count) return ESP_ERR_INVALID_RESPONSE;
    const uint8_t *pattern = layout.hour_patterns + static_cast<size_t>(day.hour_pattern_index) * 6U;
    const uint8_t packed = pattern[shichen_index / 2U];
    const uint8_t deity_index = (shichen_index % 2U == 0) ? (packed & 0x0fU) : (packed >> 4U);
    return deity_at(layout, deity_index, out);
}

esp_err_t shichen_index_for_local_hour(uint8_t hour, uint8_t &out) {
    out = 0;
    if (hour > 23U) return ESP_ERR_INVALID_ARG;
    out = static_cast<uint8_t>(((static_cast<unsigned>(hour) + 1U) / 2U) % SHICHEN_COUNT);
    return ESP_OK;
}

} // namespace lunar_almanac_data
