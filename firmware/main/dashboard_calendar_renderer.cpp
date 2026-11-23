#include "dashboard_calendar_renderer.hpp"

#include "dashboard_layout_schema.hpp"
#include "dashboard_raster.hpp"
#include <cstdio>
#include <cstring>

namespace dashboard_calendar_renderer {
namespace {
constexpr uint32_t REV_CALENDAR = 0x43414C03U;
constexpr uint32_t FIELD_TITLE = 0x43414C54U;
constexpr uint32_t FIELD_RULE = 0x43414C52U;
constexpr uint32_t FIELD_WEEKDAY = 0x43414C80U;
constexpr uint32_t FIELD_DAY = 0x43414D00U;
constexpr int8_t DAY_DIGIT_GAP_THIRDS = 6; // 2 pixels between date digits.

int measure(const dashboard_fonts::FontView &font, const char *text) {
    const auto sink = [](void *, int16_t, int16_t, uint8_t) {};
    return dashboard_fonts::draw_utf8(font, nullptr, text, 0, font.nominal, sink, nullptr);
}

bool draw_numeric_title(dashboard_canvas::Canvas &canvas,
                        const dashboard_field_index::Component &component,
                        const dashboard_fonts::FontView &regular,
                        const dashboard_fonts::FontView &numeric,
                        const char *text, int16_t baseline, int &title_width) {
    struct Run { char text[32]{}; bool digits = false; int width = 0; } runs[8]{};
    size_t run_count = 0;
    const auto *bytes = reinterpret_cast<const unsigned char *>(text);
    size_t length = std::strlen(text), offset = 0;
    while (offset < length) {
        const bool digit = bytes[offset] >= '0' && bytes[offset] <= '9';
        if (!run_count || runs[run_count - 1].digits != digit) {
            if (run_count == 8) return false;
            runs[run_count++].digits = digit;
        }
        auto &run = runs[run_count - 1];
        size_t used = 1;
        if (bytes[offset] >= 0x80) {
            if ((bytes[offset] & 0xE0U) == 0xC0U) used = 2;
            else if ((bytes[offset] & 0xF0U) == 0xE0U) used = 3;
            else if ((bytes[offset] & 0xF8U) == 0xF0U) used = 4;
        }
        if (offset + used > length || std::strlen(run.text) + used >= sizeof(run.text)) return false;
        const size_t at = std::strlen(run.text);
        std::memcpy(run.text + at, bytes + offset, used);
        offset += used;
    }
    title_width = 0;
    for (size_t i = 0; i < run_count; ++i) {
        const auto &font = runs[i].digits ? numeric : regular;
        runs[i].width = measure(font, runs[i].text);
        if (runs[i].width <= 0) return false;
        title_width += runs[i].width;
    }
    int x = (int(component.pixels.w) - title_width) / 2;
    for (size_t i = 0; i < run_count; ++i) {
        const auto &font = runs[i].digits ? numeric : regular;
        if (!dashboard_canvas::draw_text(canvas, component, FIELD_TITLE, REV_CALENDAR,
                font, nullptr, runs[i].text, static_cast<int16_t>(x), baseline)) return false;
        x += runs[i].width;
    }
    return true;
}

bool draw_horizontal(dashboard_canvas::Canvas &canvas,
                     const dashboard_field_index::Component &component,
                     uint32_t field_id, uint16_t y, uint16_t x, uint16_t width) {
    if (!width || unsigned(x) + width > component.pixels.w || y >= component.pixels.h) return false;
    if (!dashboard_raster::fill_gray2(canvas.gray2, canvas.gray2_bytes,
            uint16_t(component.pixels.x + x), uint16_t(component.pixels.y + y), width, 1, 0)) return false;
    return dashboard_canvas::add_field_region(canvas, component, field_id, REV_CALENDAR,
        {x, y, width, 1});
}

void put_black(uint8_t *frame, unsigned x, unsigned y) {
    const size_t pixel = size_t(y) * dashboard_raster::width + x;
    const unsigned shift = 6U - unsigned(pixel & 3U) * 2U;
    frame[pixel >> 2] &= uint8_t(~(3U << shift));
}

bool draw_today_ring(dashboard_canvas::Canvas &canvas,
                     const dashboard_field_index::Component &component,
                     uint32_t field_id, int center_x, int center_y, int radius) {
    if (!canvas.gray2 || canvas.gray2_bytes != dashboard_raster::gray2_bytes || radius < 1 ||
        center_x - radius < 0 || center_y - radius < 0 ||
        center_x + radius >= component.pixels.w || center_y + radius >= component.pixels.h) return false;
    // Eight-way midpoint circle, no square highlight and no filled background.
    int x = radius, y = 0, error = 1 - radius;
    auto pixel = [&](int px, int py) {
        put_black(canvas.gray2, unsigned(component.pixels.x + center_x + px),
                  unsigned(component.pixels.y + center_y + py));
    };
    while (x >= y) {
        pixel(x, y); pixel(y, x); pixel(-y, x); pixel(-x, y);
        pixel(-x, -y); pixel(-y, -x); pixel(y, -x); pixel(x, -y);
        ++y;
        if (error < 0) error += 2 * y + 1;
        else { --x; error += 2 * (y - x) + 1; }
    }
    return dashboard_canvas::add_field_region(canvas, component, field_id, REV_CALENDAR,
        {static_cast<uint16_t>(center_x - radius), static_cast<uint16_t>(center_y - radius),
         static_cast<uint16_t>(radius * 2 + 1), static_cast<uint16_t>(radius * 2 + 1)});
}

bool render_one(dashboard_canvas::Canvas &canvas,
                const dashboard_field_index::Component &component,
                const CalendarView &view, const dashboard_fonts::Catalog &fonts,
                bool protected_only) {
    const auto *title_font = dashboard_fonts::find(fonts, "noto18");
    const auto *body_font = dashboard_fonts::find(fonts, "noto16");
    const auto *title_digits = dashboard_fonts::find(fonts, "aldrich18");
    const auto *day_digits = dashboard_fonts::find(fonts, "aldrich16");
    if (!title_font || !body_font || !title_digits || !day_digits ||
        component.pixels.w < 220 || component.pixels.h != 240) return false;

    const int width = component.pixels.w;
    // Every date and weekday is day-fixed; one whole-component protected area
    // avoids exhausting the shared 64-rectangle budget on individual glyphs.
    if (!dashboard_canvas::protect_region(canvas, component.pixels)) return false;
    static constexpr const char *MONTHS[] = {"January","February","March","April","May","June",
        "July","August","September","October","November","December"};
    char title[32]{};
    if (view.valid && view.month >= 1 && view.month <= 12) {
        if (view.english) std::snprintf(title, sizeof(title), "%s %04d", MONTHS[view.month-1], view.year);
        else std::snprintf(title, sizeof(title), "%04d年%u月", view.year, unsigned(view.month));
    }
    int title_width = 0;
    if (!draw_numeric_title(canvas, component, *title_font, *title_digits, title, 25, title_width) ||
        title_width > width - 16) return false;
    // The whole day-fixed calendar is protected, so its static rule and ring
    // must be present before that protection is applied to ordinary windows.
    (void)protected_only;
    if (!draw_horizontal(canvas, component, FIELD_RULE, 34, 8, uint16_t(width - 16))) return false;
    static constexpr const char *ZH[] = {"一", "二", "三", "四", "五", "六", "日"};
    static constexpr const char *EN[] = {"Mo", "Tu", "We", "Th", "Fr", "Sa", "Su"};
    const auto center = [width](unsigned column) {
        const int reference_x = 8 + int((251U * (2U * column + 1U) + 7U) / 14U);
        return (reference_x * width + 133) / 267;
    };
    for (unsigned day = 0; day < 7; ++day) {
        const char *label = view.english ? EN[day] : ZH[day];
        const int text_width = measure(*body_font, label);
        const int x = center(day) - text_width / 2;
        if (!dashboard_canvas::draw_text(canvas, component, FIELD_WEEKDAY + day,
                REV_CALENDAR, *body_font, nullptr, label, static_cast<int16_t>(x), 70)) return false;
    }

    if (!view.valid || view.month < 1 || view.month > 12 || view.today > view.days_in_month ||
        view.weekday_first_monday > 6 || view.days_in_month < 28 || view.days_in_month > 31) return true;

    for (unsigned day = 1; day <= view.days_in_month; ++day) {
        const unsigned cell = unsigned(view.weekday_first_monday) + day - 1U;
        const int row = int(cell / 7U), col = int(cell % 7U);
        char number[4]{};
        std::snprintf(number, sizeof(number), "%u", day);
        const int text_width = dashboard_canvas::scaled_number_ink_width(
            *day_digits, number, 16, DAY_DIGIT_GAP_THIRDS);
        if (text_width <= 0) return false;
        const int center_x = center(unsigned(col));
        const int baseline = 96 + row * 26;
        const uint32_t field_id = FIELD_DAY + day;
        if (day == view.today &&
            !draw_today_ring(canvas, component, field_id, center_x, baseline - 5, 13)) return false;
        if (!dashboard_canvas::draw_scaled_number(canvas, component, field_id, REV_CALENDAR,
                *day_digits, number, static_cast<int16_t>(center_x - text_width / 2),
                static_cast<int16_t>(baseline), 16, DAY_DIGIT_GAP_THIRDS,
                static_cast<uint16_t>(text_width), true)) return false;
    }
    return true;
}
} // namespace

bool render_active(dashboard_canvas::Canvas &canvas,
                   const dashboard_field_index::Component *components, size_t component_count,
                   const CalendarView *calendars, size_t calendar_count,
                   const dashboard_fonts::Catalog &fonts, bool protected_gray_only) {
    if ((component_count && !components) || (calendar_count && !calendars)) return false;
    size_t active = 0;
    for (size_t i = 0; i < component_count; ++i) {
        if (std::strcmp(components[i].kind, "calendar") != 0) continue;
        ++active;
        const CalendarView *match = nullptr;
        for (size_t c = 0; c < calendar_count; ++c)
            if (dashboard_layout::stable_instance_key(calendars[c].id) == components[i].instance_key) {
                if (match) return false;
                match = &calendars[c];
            }
        if (!match || !render_one(canvas, components[i], *match, fonts, protected_gray_only)) return false;
    }
    return active <= dashboard_layout::max_instances;
}
} // namespace dashboard_calendar_renderer
