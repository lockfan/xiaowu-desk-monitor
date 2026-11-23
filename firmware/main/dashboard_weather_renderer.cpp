#include "dashboard_weather_renderer.hpp"

#include "dashboard_layout_schema.hpp"
#include "dashboard_raster.hpp"
#include "dashboard_weather_symbols.hpp"
#include "dashboard_h5_pixel_font.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace dashboard_weather_renderer {
namespace {
constexpr uint32_t REV_WEATHER = 0x5745410CU;
constexpr uint32_t FIELD_CITY = 0x57454143U;
constexpr uint32_t FIELD_ICON = 0x57454149U;
constexpr uint32_t FIELD_CONDITION = 0x57454144U;
constexpr uint32_t FIELD_TEMPERATURE = 0x57454154U;
constexpr uint32_t FIELD_UNIT = 0x57454155U;
constexpr uint32_t FIELD_METRIC_LABELS = 0x5745414CU;
constexpr uint32_t FIELD_AQI = 0x57454151U;
constexpr uint32_t FIELD_HUMIDITY = 0x57454148U;
constexpr uint32_t FIELD_WIND = 0x57454157U;
constexpr uint32_t FIELD_HOURLY_TITLE = 0x57454854U;
constexpr uint32_t FIELD_HOURLY_TIME_BASE = 0x57485400U;
constexpr uint32_t FIELD_HOURLY_ICON_BASE = 0x57484900U;
constexpr uint32_t FIELD_HOURLY_TEMP_BASE = 0x57485000U;
constexpr uint8_t native_digits[10][12] = {
    {0x7E,0xFF,0xC3,0xC3,0xC7,0xCB,0xD3,0xE3,0xC3,0xC3,0xFF,0x7E},
    {0x38,0x78,0x18,0x18,0x18,0x18,0x18,0x18,0x18,0x18,0x7E,0x7E},
    {0x7E,0x7F,0x03,0x03,0x03,0x7F,0xFF,0xC0,0xC0,0xC0,0xFF,0x7F},
    {0x7E,0x7F,0x03,0x03,0x03,0x3F,0x3F,0x03,0x03,0x03,0x7F,0x7E},
    {0xC3,0xC3,0xC3,0xC3,0xC3,0xFF,0xFF,0x03,0x03,0x03,0x03,0x03},
    {0xFE,0xFE,0xC0,0xC0,0xC0,0xFE,0x7F,0x03,0x03,0x03,0xFF,0xFE},
    {0x7E,0xFE,0xC0,0xC0,0xC0,0xFE,0xFF,0xC3,0xC3,0xC3,0xFF,0x7E},
    {0xFF,0xFF,0x03,0x03,0x06,0x0C,0x18,0x18,0x18,0x18,0x18,0x18},
    {0x7E,0xFF,0xC3,0xC3,0xC3,0x7E,0x7E,0xC3,0xC3,0xC3,0xFF,0x7E},
    {0x7E,0xFF,0xC3,0xC3,0xC3,0xFF,0x7F,0x03,0x03,0x03,0x7F,0x7E},
};
constexpr int native_digit_width = 8, native_digit_height = 12, native_digit_gap = 1;

bool temperature_as_fahrenheit(const char *source, char output[8]) {
    if (!source || !*source) return false;
    char *end = nullptr;
    const double value = std::strtod(source, &end);
    if (end == source || !std::isfinite(value)) return false;
    while (*end == ' ' || *end == '\t') ++end;
    const bool degree = static_cast<unsigned char>(end[0]) == 0xC2 &&
                        static_cast<unsigned char>(end[1]) == 0xB0;
    const char *suffix = end + (degree ? 2 : 0);
    const bool already_fahrenheit = *suffix == 'F' || *suffix == 'f';
    if (*suffix && !already_fahrenheit && *suffix != 'C' && *suffix != 'c') return false;
    const double fahrenheit = value * 9.0 / 5.0 + 32.0;
    const int written = std::snprintf(output, 8, "%.0f", already_fahrenheit ? value : std::floor(fahrenheit + 0.5));
    return written > 0 && written < 8;
}

void put_black(uint8_t *frame, unsigned x, unsigned y);

int measure(const dashboard_fonts::FontView &font, const char *text,
            const dashboard_canvas::Canvas &canvas, bool use_remote_advance) {
    return dashboard_canvas::measure_text(canvas, font, text, use_remote_advance);
}

bool contains_ascii_letter(const char *text) {
    if (!text) return false;
    for (const unsigned char *ch = reinterpret_cast<const unsigned char *>(text); *ch; ++ch)
        if ((*ch >= 'A' && *ch <= 'Z') || (*ch >= 'a' && *ch <= 'z')) return true;
    return false;
}

int native_number_width(const char *text) {
    const size_t length = std::strlen(text);
    if (length > size_t((INT16_MAX - native_digit_gap) / (native_digit_width + native_digit_gap))) return -1;
    return length ? int(length) * native_digit_width + (int(length) - 1) * native_digit_gap : 0;
}

bool draw_native_number(dashboard_canvas::Canvas &canvas,
                        const dashboard_field_index::Component &component,
                        uint32_t field_id, const char *text, int16_t local_x, int16_t baseline) {
    if (!canvas.gray2 || !canvas.u8g2_ready || baseline < native_digit_height) return false;
    const int width = native_number_width(text);
    const int top = baseline - native_digit_height;
    if (width <= 0 || local_x < 0 || int(local_x) + width > component.pixels.w ||
        top < 0 || top + native_digit_height > component.pixels.h) return false;
    int x = local_x;
    for (const char *ch = text; *ch; ++ch, x += native_digit_width + native_digit_gap) {
        if (*ch < '0' || *ch > '9') return false;
        const auto &pattern = native_digits[*ch - '0'];
        for (int row = 0; row < native_digit_height; ++row) {
            for (int col = 0; col < native_digit_width; ++col) {
                if (!(pattern[row] & (0x80U >> col))) continue;
                const uint16_t px = uint16_t(component.pixels.x + x + col);
                const uint16_t py = uint16_t(component.pixels.y + top + row);
                if (!dashboard_raster::fill_gray2(canvas.gray2, canvas.gray2_bytes, px, py, 1, 1, 0)) return false;
                u8g2_DrawBox(&canvas.u8g2, px, py, 1, 1);
            }
        }
    }
    return dashboard_canvas::add_field_region(canvas, component, field_id, REV_WEATHER,
        {uint16_t(local_x), uint16_t(top), uint16_t(width), native_digit_height});
}

int mixed_width(const dashboard_fonts::FontView &pixel_font, const char *text,
                const dashboard_canvas::Canvas &canvas, bool use_remote_advance, int mixed_gap = 1) {
    int width = 0;
    bool previous_numeric = false;
    bool previous_colon = false;
    for (size_t start = 0, length = std::strlen(text); start < length;) {
        const bool colon = text[start] == ':';
        const bool numeric = !colon && text[start] >= '0' && text[start] <= '9';
        size_t end = start + 1;
        while (end < length && text[end] != ':' && ((text[end] >= '0' && text[end] <= '9') == numeric)) ++end;
        char run[32]{};
        const size_t run_length = end - start;
        if (run_length >= sizeof(run)) return -1;
        std::memcpy(run, text + start, run_length);
        const int run_width = colon ? measure(pixel_font, ":", canvas, use_remote_advance)
            : numeric ? native_number_width(run) : measure(pixel_font, run, canvas, use_remote_advance);
        if (run_width < 0) return -1;
        if (width && previous_numeric != numeric && !(previous_colon && numeric)) width += mixed_gap;
        width += run_width;
        previous_numeric = numeric;
        previous_colon = colon;
        start = end;
    }
    return width;
}

bool draw_native_colon(dashboard_canvas::Canvas &canvas,
                       const dashboard_field_index::Component &component,
                       uint32_t field_id, int16_t local_x, int16_t baseline,
                       int advance) {
    const int top = baseline - 9;
    const int x = local_x + std::max(0, (advance - 1) / 2);
    if (!canvas.gray2 || !canvas.u8g2_ready || local_x < 0 || advance <= 0 ||
        x >= component.pixels.w || top < 0 || top + 6 > component.pixels.h) return false;
    const uint16_t screen_x = uint16_t(component.pixels.x + x);
    for (int y : {top, top + 4}) {
        const uint16_t screen_y = uint16_t(component.pixels.y + y);
        if (!dashboard_raster::fill_gray2(canvas.gray2, canvas.gray2_bytes,
                screen_x, screen_y, 1, 2, 0)) return false;
        u8g2_DrawBox(&canvas.u8g2, screen_x, screen_y, 1, 2);
    }
    return dashboard_canvas::add_field_region(canvas, component, field_id, REV_WEATHER,
        {uint16_t(x), uint16_t(top), 1, 6});
}

bool draw_mixed(dashboard_canvas::Canvas &canvas,
                const dashboard_field_index::Component &component,
                uint32_t field_id, const dashboard_fonts::FontView &pixel_font,
                const char *text,
                int16_t local_x, int16_t baseline, uint32_t nonnumeric_field_id = 0,
                int mixed_gap = 1, int numeric_baseline_offset = 0, int text_baseline_offset = 0,
                bool use_remote_advance = false, bool local_glyphs_only = false,
                bool protect_from_mono = true) {
    int x = local_x;
    bool previous_numeric = false;
    bool previous_colon = false;
    for (size_t start = 0, length = std::strlen(text); start < length;) {
        const bool colon = text[start] == ':';
        const bool numeric = !colon && text[start] >= '0' && text[start] <= '9';
        size_t end = start + 1;
        while (end < length && text[end] != ':' && ((text[end] >= '0' && text[end] <= '9') == numeric)) ++end;
        char run[32]{};
        const size_t run_length = end - start;
        if (run_length >= sizeof(run)) return false;
        std::memcpy(run, text + start, run_length);
        if (x != local_x && previous_numeric != numeric && !(previous_colon && numeric)) x += mixed_gap;
        const int run_width = colon ? measure(pixel_font, ":", canvas, use_remote_advance)
            : numeric ? native_number_width(run) : measure(pixel_font, run, canvas, use_remote_advance);
        if (run_width < 0 || x < 0 || x >= component.pixels.w) return false;
        const uint32_t run_field_id = !numeric && nonnumeric_field_id
            ? nonnumeric_field_id : field_id;
        const bool drawn = colon
            ? draw_native_colon(canvas, component, field_id, static_cast<int16_t>(x), baseline, run_width)
            : numeric ? draw_native_number(canvas, component, run_field_id, run, static_cast<int16_t>(x),
                static_cast<int16_t>(baseline + numeric_baseline_offset))
            : dashboard_canvas::draw_text(canvas, component, run_field_id, REV_WEATHER,
                pixel_font, nullptr, run, static_cast<int16_t>(x),
                static_cast<int16_t>(baseline + text_baseline_offset), protect_from_mono, false, 0, false,
                false, local_glyphs_only, true);
        if (!drawn) return false;
        x += run_width;
        previous_numeric = numeric;
        previous_colon = colon;
        start = end;
    }
    return true;
}

bool draw_temperature(dashboard_canvas::Canvas &canvas,
                      const dashboard_field_index::Component &component,
                      const dashboard_fonts::FontView &font, const char *text,
                      int &unit_x) {
    constexpr int8_t digit_gap_thirds = 9; // H5 uses a 3px ink gap at 80px digits.
    const int natural = dashboard_canvas::scaled_number_ink_width(
        font, text, 80, digit_gap_thirds, true);
    if (natural <= 0) return false;
    unit_x = 75 + std::min(140, natural) + 5;
    return dashboard_canvas::draw_scaled_number(canvas, component, FIELD_TEMPERATURE,
        REV_WEATHER, font, text, 75, 88, 80, digit_gap_thirds, 140,
        false, false, true);
}

void put_black(uint8_t *frame, unsigned x, unsigned y) {
    if (!frame || x >= dashboard_raster::width || y >= dashboard_raster::height) return;
    const size_t pixel = size_t(y) * dashboard_raster::width + x;
    const unsigned shift = 6U - unsigned(pixel & 3U) * 2U;
    frame[pixel >> 2] &= uint8_t(~(3U << shift));
}

unsigned symbol_kind(const char *code) {
    if (!code) return 2;
    if (std::strcmp(code, "100") == 0) return 0;
    if (std::strcmp(code, "150") == 0) return 3;
    if (code[0] == '3') return 4;
    if (code[0] == '4') return 6;
    if (std::strcmp(code, "503") == 0 || std::strcmp(code, "504") == 0 ||
        std::strcmp(code, "507") == 0 || std::strcmp(code, "508") == 0) return 7;
    if (code[0] == '5') return 5;
    if (std::strcmp(code, "102") == 0 || std::strcmp(code, "103") == 0 ||
        std::strcmp(code, "152") == 0 || std::strcmp(code, "153") == 0) return 1;
    return 2;
}

bool draw_icon(dashboard_canvas::Canvas &canvas,
               const dashboard_field_index::Component &component,
               uint32_t field_id, const char *code, unsigned slot) {
    if ((component.pixels.w != 266 && component.pixels.w != 267) || component.pixels.h != 240 || slot > 4) return false;
    const auto &mask = dashboard_weather_symbols::masks[component.pixels.w == 267][symbol_kind(code)][slot];
    for (int py = 0; py < mask.side; ++py) for (int px = 0; px < mask.side; ++px) {
        const unsigned bit = unsigned(py * mask.side + px);
        if (!(mask.bits[bit >> 3] & (0x80U >> (bit & 7U)))) continue;
        put_black(canvas.gray2, unsigned(component.pixels.x + mask.x + px),
                  unsigned(component.pixels.y + mask.y + py));
    }
    return dashboard_canvas::add_field_region(canvas, component, field_id, REV_WEATHER,
        {static_cast<uint16_t>(mask.x), static_cast<uint16_t>(mask.y), mask.side, mask.side});
}

bool render_one(dashboard_canvas::Canvas &canvas,
                const dashboard_field_index::Component &component,
                const WeatherView &view, const dashboard_fonts::Catalog &fonts, bool protected_only,
                const char **failure_stage) {
    const auto fail = [failure_stage](const char *stage) {
        if (failure_stage) *failure_stage = stage;
        return false;
    };
    const auto *weather_number = dashboard_fonts::find(fonts, "aldrich80");
    const auto *weather_unit = dashboard_fonts::find(fonts, "noto27");
    dashboard_h5_pixel_font::State pixel_state{};
    dashboard_fonts::FontView pixel_font{};
    if (!dashboard_h5_pixel_font::open(pixel_state, pixel_font, canvas.h5_pixel_font, canvas.h5_pixel_font_bytes,
            canvas.mono_overlay, canvas.mono_overlay_bytes)) return fail("pixel-font");
    if (!weather_number || !weather_unit) return fail("required-font-face");
    if (component.pixels.w < 220 || component.pixels.h < 220 || view.hour_count > 4) return fail("component-geometry");
    const int width = component.pixels.w;
    const char *condition = view.valid ? view.condition : "-";
    char converted_temperature[8]{};
    const char *temperature = view.valid ? view.temperature : "--";
    if (view.valid && view.fahrenheit) {
        if (!temperature_as_fahrenheit(view.temperature, converted_temperature)) return fail("temperature-convert");
        temperature = converted_temperature;
    }
    const char *city = *view.city ? view.city : (view.english ? "Weather" : "天气");
    const bool city_uses_latin_spacing = contains_ascii_letter(city);
    if (measure(pixel_font, city, canvas, city_uses_latin_spacing) > width - 24 ||
        !dashboard_canvas::draw_text(canvas, component, FIELD_CITY, REV_WEATHER,
            pixel_font, nullptr, city, 13, 20, true, false, 0, false,
            city_uses_latin_spacing, false)) return fail("city");
    const char *labels[3] = {
        view.english ? "AQI" : "空气指数",
        view.english ? "Humidity" : "湿度",
        view.english ? "Wind" : "风力等级"
    };
    const int centers[3] = {44, 133, 222};
    for (int col=0;col<3;++col) {
        if (view.english && col == 0 && !canvas.local_mono_fallback) {
            const int aq_width = measure(pixel_font, "AQ", canvas, true);
            const int i_width = measure(pixel_font, "I", canvas, true);
            if (aq_width < 0 || i_width < 0) return fail("metric-label");
            const int x = centers[col] - (aq_width + 1 + i_width) / 2;
            if (!dashboard_canvas::draw_text(canvas, component, FIELD_METRIC_LABELS, REV_WEATHER,
                    pixel_font, nullptr, "AQ", int16_t(x), 108, true, false, 0, false, true) ||
                !dashboard_canvas::draw_text(canvas, component, FIELD_METRIC_LABELS, REV_WEATHER,
                    pixel_font, nullptr, "I", int16_t(x + aq_width + 1), 108, true, false, 0, false, true))
                return fail("metric-label");
            continue;
        }
        const int label_width=measure(pixel_font,labels[col],canvas,view.english);
        if(!dashboard_canvas::draw_text(canvas,component,FIELD_METRIC_LABELS+uint32_t(col),REV_WEATHER,
             pixel_font,nullptr,labels[col],int16_t(centers[col]-label_width/2),108,true,false,0,false,
             view.english)) return fail("metric-label");
    }
    const char *hourly_title=view.english ? "Hourly weather" : "逐时天气";
    if(!dashboard_canvas::draw_text(canvas,component,FIELD_HOURLY_TITLE,REV_WEATHER,
         pixel_font,nullptr,hourly_title,13,156,true,false,0,false,view.english)) return fail("hourly-title");
    if(protected_only) return true;

    if (!draw_icon(canvas, component, FIELD_ICON, view.valid ? view.icon : "", 0)) return fail("current-icon");
    if (
        !dashboard_canvas::draw_text(canvas, component, FIELD_CONDITION, REV_WEATHER,
            pixel_font, nullptr, condition, static_cast<int16_t>(40 - measure(pixel_font, condition, canvas, view.english) / 2),
            85, false, false, 0, false, view.english)) return fail("condition");
    int unit_x = 0;
    if (!draw_temperature(canvas, component, *weather_number, temperature, unit_x)) return fail("temperature-number");
    if (
        !dashboard_canvas::draw_text(canvas, component, FIELD_UNIT, REV_WEATHER,
            *weather_unit, nullptr, view.fahrenheit ? "°F" : "°C", static_cast<int16_t>(unit_x), 53)) return fail("temperature-unit");
    char wind_text[24]{};
    if (view.valid && *view.wind) {
        if (view.english && std::strcmp(view.wind, "0") == 0) std::strcpy(wind_text, "Calm");
        else if (view.english) std::snprintf(wind_text, sizeof(wind_text), "Level %s", view.wind);
        else std::snprintf(wind_text, sizeof(wind_text), "%s%s", view.wind, std::strstr(view.wind, "级") ? "" : "级");
    } else std::strcpy(wind_text, "--");
    const char *values[3] = {view.valid ? view.aqi : "--", view.valid ? view.humidity : "--", wind_text};
    const uint32_t value_ids[3] = {FIELD_AQI, FIELD_HUMIDITY, FIELD_WIND};
    for (int col = 0; col < 3; ++col) {
        const int center = centers[col];
        const bool humidity_percent = col == 1 && view.valid && *values[col] && !std::strchr(values[col], '%');
        const bool has_wind_label = std::strstr(values[col], "级") || contains_ascii_letter(values[col]);
        const bool align_wind_value = col == 2 && view.valid && has_wind_label &&
            std::strpbrk(values[col], "0123456789");
        const bool english_wind_label = align_wind_value && contains_ascii_letter(values[col]);
        const int number_gap = align_wind_value && !english_wind_label ? 3 : 1;
        const int number_width = mixed_width(pixel_font, values[col], canvas, false, number_gap);
        if (number_width < 0) return false;
        const int percent_width = humidity_percent ? measure(pixel_font, "%", canvas, false) : 0;
        constexpr int humidity_gap = 2;
        const int value_width = number_width + (humidity_percent ? humidity_gap + percent_width : 0);
        const int value_x = center - value_width / 2;
        if (!draw_mixed(canvas, component, value_ids[col], pixel_font,
                values[col], static_cast<int16_t>(value_x), 131, 0, number_gap,
                align_wind_value ? 1 : 0, align_wind_value ? -1 : 0, false, true,
                !canvas.local_mono_fallback) ||
            (humidity_percent && !dashboard_canvas::draw_text(canvas, component, value_ids[col], REV_WEATHER,
                pixel_font, nullptr, "%", static_cast<int16_t>(value_x + number_width + humidity_gap), 131,
                !canvas.local_mono_fallback, false, 0, false, false, true, true))) {
            return fail(col == 0 ? "metric-aqi" : col == 1 ? "metric-humidity" : "metric-wind");
        }
        if (col < 2) {
            const int rule_x = col ? 178 : 89;
            for (int y = 101; y <= 129; ++y) put_black(canvas.gray2,
                unsigned(component.pixels.x + rule_x), unsigned(component.pixels.y + y));
            if (!dashboard_canvas::add_field_region(canvas, component, FIELD_METRIC_LABELS + uint32_t(0x10 + col),
                    REV_WEATHER, {static_cast<uint16_t>(rule_x), 101, 1, 29})) return fail("metric-divider");
        }
    }

    const int divider_y = 139;
    for (int x = 18; x < width - 18; ++x) put_black(canvas.gray2, unsigned(component.pixels.x + x), unsigned(component.pixels.y + divider_y));
    if (!dashboard_canvas::add_field_region(canvas, component, FIELD_HOURLY_TITLE + 1, REV_WEATHER,
            {18, static_cast<uint16_t>(divider_y), static_cast<uint16_t>(width - 36), 1})) return fail("hourly-divider");
    for (size_t i = 0; i < 4; ++i) {
        const HourView empty{"--:--", "--", "101"};
        const auto &hour = i < view.hour_count ? view.hours[i] : empty;
        const int center = int((100 + i * 200 + 1) / 3);
        const int time_w = mixed_width(pixel_font, hour.time, canvas, false);
        char hour_temp[16]{};
        char hour_fahrenheit[8]{};
        const char *hour_temperature = hour.temperature;
        if (view.fahrenheit && i < view.hour_count) {
            if (!temperature_as_fahrenheit(hour.temperature, hour_fahrenheit)) return fail("hourly-temperature-convert");
            hour_temperature = hour_fahrenheit;
        }
        std::snprintf(hour_temp, sizeof(hour_temp), "%s%s", hour_temperature,
            (i >= view.hour_count || std::strstr(hour_temperature, "°")) ? "" : "°");
        const int temp_w = mixed_width(pixel_font, hour_temp, canvas, false);
        if (time_w < 0 || temp_w < 0 || !draw_mixed(canvas, component,
                FIELD_HOURLY_TIME_BASE + uint32_t(i), pixel_font,
                hour.time, static_cast<int16_t>(center - time_w / 2), 180, 0, 1, 0, 0,
                false, true, !canvas.local_mono_fallback)) return fail("hourly-time");
        if (!draw_icon(canvas, component, FIELD_HOURLY_ICON_BASE + uint32_t(i), hour.icon, unsigned(i + 1)))
            return fail("hourly-icon");
        if (
            !draw_mixed(canvas, component, FIELD_HOURLY_TEMP_BASE + uint32_t(i), pixel_font,
                hour_temp, static_cast<int16_t>(center - temp_w / 2), 227, 0, 1, 0, 0,
                false, true, !canvas.local_mono_fallback)) return fail("hourly-temperature");
    }
    return true;
}
} // namespace

bool render_active(dashboard_canvas::Canvas &canvas,
                   const dashboard_field_index::Component *components, size_t component_count,
                   const WeatherView *weather, size_t weather_count,
                   const dashboard_fonts::Catalog &fonts, bool protected_only, const char **failure_stage) {
    if (failure_stage) *failure_stage = "unknown";
    if ((component_count && !components) || (weather_count && !weather)) {
        if (failure_stage) *failure_stage = "input-array";
        return false;
    }
    size_t active = 0;
    for (size_t i = 0; i < component_count; ++i) {
        if (std::strcmp(components[i].kind, "weather") != 0) continue;
        ++active;
        const WeatherView *match = nullptr;
        for (size_t w = 0; w < weather_count; ++w)
            if (dashboard_layout::stable_instance_key(weather[w].id) == components[i].instance_key) {
                if (match) { if (failure_stage) *failure_stage = "duplicate-weather-match"; return false; }
                match = &weather[w];
            }
        if (!match) { if (failure_stage) *failure_stage = "weather-match-missing"; return false; }
        if (!render_one(canvas, components[i], *match, fonts, protected_only, failure_stage)) return false;
    }
    if (active > dashboard_layout::max_instances) {
        if (failure_stage) *failure_stage = "instance-limit";
        return false;
    }
    return true;
}
} // namespace dashboard_weather_renderer
