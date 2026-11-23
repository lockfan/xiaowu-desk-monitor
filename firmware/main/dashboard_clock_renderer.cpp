#include "dashboard_clock_renderer.hpp"

#include "dashboard_layout_schema.hpp"
#include "dashboard_raster.hpp"
#include <algorithm>
#include <cstring>

namespace dashboard_clock_renderer {
namespace {
constexpr uint32_t FIELD_DATE = 0x434C4B44U; // CLKD
constexpr uint32_t FIELD_TIME = 0x434C4B54U; // CLKT
constexpr uint32_t REV_TIME = 0x05050106U; // Native 5x5 digits and split 9x9 colon-dot envelopes.
constexpr uint32_t REV_DATE = 0x14020105U; // Date shifted down by 8 native pixels.
constexpr uint8_t digits[10][12] = {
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
// Native panel pixels: 5x5 square dots with a uniform 1px grid gap.
constexpr int dot = 5, gap = 1, char_gap = 12, colon_dot = 9, colon_subdot = 4, colon_subgap = 1;
static_assert(2 * colon_subdot + colon_subgap == colon_dot);
constexpr int digit_width = 8 * dot + 7 * gap;
constexpr int digit_height = 12 * dot + 11 * gap;
constexpr int first_dot_x = 11, first_dot_y = 32;

bool draw_time(dashboard_canvas::Canvas &canvas,
               const dashboard_field_index::Component &component,
               const ClockView &clock, const dashboard_fonts::FontView &placeholder_font) {
    auto *frame = canvas.gray2;
    if (!frame || canvas.gray2_bytes != dashboard_raster::gray2_bytes || !canvas.u8g2_ready) return false;
    if (!clock.valid || std::strlen(clock.time) != 5 || clock.time[2] != ':') {
        return dashboard_canvas::draw_text(canvas, component, FIELD_TIME, REV_TIME,
            placeholder_font, nullptr, "", 0, 0);
    }
    int min_x = component.pixels.w, min_y = component.pixels.h, max_x = 0, max_y = 0;
    auto draw_dot = [&](int left, int top, int size) {
        const int width = size;
        const int height = size;
        const int right = left + width;
        const int bottom = top + height;
        min_x = std::min(min_x, left); min_y = std::min(min_y, top);
        max_x = std::max(max_x, right); max_y = std::max(max_y, bottom);
        const uint16_t span_x = uint16_t(component.pixels.x + left);
        const uint16_t span_y = uint16_t(component.pixels.y + top);
        if (!dashboard_raster::fill_gray2(frame, canvas.gray2_bytes,
            span_x, span_y, size, size, 0)) return false;
        // Dynamic display transactions consume the exported U8g2 ink plane.
        u8g2_DrawBox(&canvas.u8g2, span_x, span_y, size, size);
        return true;
    };
    auto draw_colon_dot = [&](int left, int top) {
        for (int row = 0; row < 2; ++row) for (int col = 0; col < 2; ++col)
            if (!draw_dot(left + col * (colon_subdot + colon_subgap),
                          top + row * (colon_subdot + colon_subgap), colon_subdot)) return false;
        return true;
    };
    int x = first_dot_x;
    for (unsigned ch = 0; ch < 5; ++ch) {
        const char c = clock.time[ch];
        if (c == ':') {
            if (!draw_colon_dot(x, first_dot_y + 2 * (dot + gap)) ||
                !draw_colon_dot(x, first_dot_y + 8 * (dot + gap))) return false;
            x += colon_dot + char_gap;
            continue;
        }
        if (c < '0' || c > '9') return false;
        const auto &pattern = digits[c - '0'];
        for (int row = 0; row < 12; ++row) for (int col = 0; col < 8; ++col) {
            if (!(pattern[row] & (0x80U >> col))) continue;
            if (!draw_dot(x + col * (dot + gap), first_dot_y + row * (dot + gap), dot)) return false;
        }
        x += digit_width + char_gap;
    }
    return dashboard_canvas::add_field_region(canvas, component, FIELD_TIME, REV_TIME,
        {uint16_t(min_x), uint16_t(min_y), uint16_t(max_x - min_x), uint16_t(max_y - min_y)});
}

} // namespace

bool render(dashboard_canvas::Canvas &canvas,
            const dashboard_field_index::Component &component,
            const ClockView &clock, const dashboard_fonts::Catalog &fonts,
            bool draw_static_date, bool draw_dynamic_time) {
    const auto *date_font = dashboard_fonts::find(fonts, "noto20");
    if (!date_font || component.pixels.empty()) return false;
    const char *date = clock.valid ? clock.date : "";
    if (draw_static_date) {
        const int x = clock.english ? 8 : 13;
        const int baseline = 130;
        if (baseline + 2 > int(component.pixels.h)) return false;
        if (int(component.pixels.w) <= x + 8 || !dashboard_canvas::draw_text_fit(canvas, component, FIELD_DATE,
                REV_DATE, *date_font, date, static_cast<int16_t>(x),
                static_cast<int16_t>(baseline), static_cast<uint16_t>(component.pixels.w - x - 8), true)) return false;
    }
    if (draw_dynamic_time && !draw_time(canvas, component, clock, *date_font)) return false;
    return true;
}

bool render_active(dashboard_canvas::Canvas &canvas,
                   const dashboard_field_index::Component *components,
                   size_t component_count, const ClockView *clocks,
                   size_t clock_count, const dashboard_fonts::Catalog &fonts,
                   bool draw_static_date, bool draw_dynamic_time) {
    if ((component_count && !components) || (clock_count && !clocks)) return false;
    size_t active_clocks = 0;
    for (size_t i = 0; i < component_count; ++i)
        active_clocks += std::strcmp(components[i].kind, "clock") == 0 ? 1U : 0U;
    if (active_clocks > 18) return false;
    size_t rendered = 0;
    for (size_t i = 0; i < component_count; ++i) {
        if (std::strcmp(components[i].kind, "clock") != 0) continue;
        const ClockView *match = nullptr;
        for (size_t c = 0; c < clock_count; ++c)
            if (dashboard_layout::stable_instance_key(clocks[c].id) == components[i].instance_key) {
                if (match) return false;
                match = &clocks[c];
            }
        if (!match || !render(canvas, components[i], *match, fonts,
                              draw_static_date, draw_dynamic_time)) return false;
        ++rendered;
    }
    return rendered == active_clocks;
}
} // namespace dashboard_clock_renderer
