#include "dashboard_countdown_renderer.hpp"

#include "dashboard_layout_schema.hpp"
#include "dashboard_raster.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace dashboard_countdown_renderer {
namespace {
constexpr uint32_t FIELD_TITLE = 0x434E544C; // CNTL
constexpr uint32_t FIELD_DATE = 0x434E5444; // CNTD
constexpr uint32_t FIELD_PREFIX = 0x434E5450; // CNTP
constexpr uint32_t FIELD_NUMBER = 0x434E544E; // CNTN
constexpr uint32_t FIELD_UNIT = 0x434E5455; // CNTU
constexpr uint32_t FIELD_SIDE = 0x434E5453; // CNTS
constexpr uint32_t FIELD_BAR = 0x434E5442; // CNTB
constexpr uint32_t FIELD_FOOTER_LEFT = 0x434E5446; // CNTF
constexpr uint32_t FIELD_FOOTER_RIGHT = 0x434E5447; // CNTG
constexpr uint32_t FIELD_PAPER = 0x434E5457; // CNTW
constexpr uint32_t FIELD_ICON = 0x434E5449; // CNTI
constexpr uint32_t REV_TEXT = 0x10100101U;
constexpr uint32_t REV_HEADER = 0x10100102U;
constexpr uint32_t REV_SIDE = 0x10100103U;
constexpr uint32_t REV_NUMBER = 0x48320001U;
constexpr uint32_t REV_PREFIX_UNIT = 0x48320003U;
constexpr int reference_height = 160;

int measure(const dashboard_fonts::FontView &font,
            const dashboard_fonts::FontView *fallback, const char *text) {
    const auto sink = [](void *, int16_t, int16_t, uint8_t) {};
    return dashboard_fonts::draw_utf8(font, fallback, text, 0, font.nominal, sink, nullptr);
}

bool draw_bar(dashboard_canvas::Canvas &canvas,
              const dashboard_field_index::Component &component,
              uint32_t field_id, uint32_t revision, uint8_t percent, uint16_t y, bool reverse = false) {
    if (percent > 100 || component.pixels.w < 32 || unsigned(y) + 14U > component.pixels.h) return false;
    const uint16_t x = 12;
    const uint16_t w = uint16_t(component.pixels.w - 24), h = 12;
    const uint16_t sx = uint16_t(component.pixels.x + x), sy = uint16_t(component.pixels.y + y);
    // Draw a two-pixel black frame and a white inner track before its current
    // fill. The indexed field is the complete track, so decreasing values are
    // cleared and increasing values are restored in the same white/black pass.
    const uint8_t paper=reverse?0:3, ink=reverse?3:0;
    if (!dashboard_raster::fill_gray2(canvas.gray2, canvas.gray2_bytes, sx, sy, w, h, paper) ||
        !dashboard_raster::fill_gray2(canvas.gray2, canvas.gray2_bytes, sx, sy, w, 2, ink) ||
        !dashboard_raster::fill_gray2(canvas.gray2, canvas.gray2_bytes, sx, uint16_t(sy + h - 2), w, 2, ink) ||
        !dashboard_raster::fill_gray2(canvas.gray2, canvas.gray2_bytes, sx, sy, 2, h, ink) ||
        !dashboard_raster::fill_gray2(canvas.gray2, canvas.gray2_bytes, uint16_t(sx + w - 2), sy, 2, h, ink)) return false;
    const unsigned inner_width = w - 4;
    const unsigned fill_width = (inner_width * percent + 50U) / 100U;
    if (fill_width && !dashboard_raster::fill_gray2(canvas.gray2, canvas.gray2_bytes,
        uint16_t(sx + 2), uint16_t(sy + 2), static_cast<uint16_t>(fill_width), uint16_t(h - 4), ink)) return false;
    return dashboard_canvas::add_field_region(canvas, component, field_id, revision,
                                                {x, y, w, h});
}

size_t codepoints(const char *text) {
    size_t count=0;
    for (const auto *p=reinterpret_cast<const unsigned char *>(text); *p; ++p)
        if ((*p & 0xC0U) != 0x80U) ++count;
    return count;
}

bool together_duration(const char *text, unsigned &years, unsigned &months) {
    int consumed = 0;
    return std::sscanf(text, "%u years, %u months%n", &years, &months, &consumed) == 2 &&
           consumed > 0 && text[consumed] == '\0';
}

bool wedding_year(const char *text) {
    unsigned year = 0;
    int consumed = 0;
    return std::sscanf(text, "Year %u%n", &year, &consumed) == 1 && consumed > 0 &&
           text[consumed] == '\0';
}

bool draw_icon(dashboard_canvas::Canvas &canvas, const dashboard_field_index::Component &component,
               const char *icon, bool reverse) {
    const int ox = int(component.pixels.x) + 11, oy = int(component.pixels.y) + 15;
    const auto pixel = [&](int x, int y) {
        const unsigned sx=unsigned(ox+x), sy=unsigned(oy+y);
        if (reverse) {
            (void)dashboard_raster::fill_gray2(canvas.gray2, canvas.gray2_bytes,
                static_cast<uint16_t>(sx), static_cast<uint16_t>(sy), 1, 1, 3);
            u8g2_SetDrawColor(&canvas.u8g2, 0);
        }
        u8g2_DrawPixel(&canvas.u8g2, sx, sy);
        if (reverse) u8g2_SetDrawColor(&canvas.u8g2, 1);
    };
    const auto line = [&](int x0,int y0,int x1,int y1) {
        x0=(x0*15+24)/48; y0=(y0*15+24)/48;
        x1=(x1*15+24)/48; y1=(y1*15+24)/48;
        const int dx=std::abs(x1-x0),sx=x0<x1?1:-1,dy=-std::abs(y1-y0),sy=y0<y1?1:-1;
        int error=dx+dy;
        for (;;) { pixel(x0,y0); if (x0==x1&&y0==y1) break;
            const int twice=error*2; if(twice>=dy){error+=dy;x0+=sx;} if(twice<=dx){error+=dx;y0+=sy;} }
    };
    const auto poly = [&](const int (*points)[2], size_t count) {
        for (size_t i=1;i<count;++i) line(points[i-1][0],points[i-1][1],points[i][0],points[i][1]);
    };
    if (std::strcmp(icon,"heart")==0) {
        const int p[][2]={{24,42},{8,26},{5,20},{7,14},{12,11},{18,12},{24,18},{30,12},{36,11},{41,14},{43,20},{40,26},{24,42}}; poly(p,13);
    } else if (std::strcmp(icon,"star")==0) {
        const int p[][2]={{24,5},{30,17},{43,19},{34,28},{36,41},{24,35},{12,41},{14,28},{5,19},{18,17},{24,5}}; poly(p,11);
    } else if (std::strcmp(icon,"graduation")==0) {
        const int p[][2]={{4,18},{24,8},{44,18},{24,28},{4,18}}; poly(p,5);
        const int q[][2]={{12,23},{12,33},{18,36},{30,36},{36,33},{36,23}}; poly(q,6); line(44,19,44,36);
    } else if (std::strcmp(icon,"cake")==0) {
        const int p[][2]={{8,24},{40,24},{40,41},{8,41},{8,24}}; poly(p,5); line(5,45,43,45); line(15,10,15,20); line(28,10,28,20); line(8,31,40,31);
    } else if (std::strcmp(icon,"rings")==0) {
        const int a[][2]={{17,16},{10,19},{6,27},{10,35},{17,38},{24,35},{28,27},{24,19},{17,16}}; poly(a,9);
        const int b[][2]={{31,16},{24,19},{20,27},{24,35},{31,38},{38,35},{42,27},{38,19},{31,16}}; poly(b,9);
        line(11,17,17,10);line(17,10,23,17);line(25,17,31,10);line(31,10,37,17);
    } else if (std::strcmp(icon,"calendar")==0) {
        const int p[][2]={{7,10},{41,10},{41,42},{7,42},{7,10}}; poly(p,5);
        line(15,6,15,15);line(33,6,33,15);line(7,20,41,20);line(15,27,20,27);line(27,27,32,27);line(15,34,20,34);line(27,34,32,34);
    } else {
        line(10,6,38,6);line(10,42,38,42);
        const int a[][2]={{13,8},{15,16},{24,24},{15,32},{13,40}};poly(a,5);
        const int b[][2]={{35,8},{33,16},{24,24},{33,32},{35,40}};poly(b,5);
    }
    return dashboard_canvas::add_field_region(canvas,component,FIELD_ICON,REV_HEADER,{11,15,16,16});
}
} // namespace

bool render(dashboard_canvas::Canvas &canvas,
            const dashboard_field_index::Component &component,
            const CountdownView &countdown, const dashboard_fonts::Catalog &fonts,
            bool draw_gray_number, bool draw_regular_fields) {
    const auto *title_font = dashboard_fonts::find(fonts, "noto16b");
    const auto *small_font = dashboard_fonts::find(fonts, "noto12");
    const auto *prefix_font = dashboard_fonts::find(fonts, countdown.english ? "noto13" : "noto15");
    const auto *month_font = dashboard_fonts::find(fonts, "noto11");
    const auto *digits_font = dashboard_fonts::find(fonts, "aldrich100");
    const auto *today_font = dashboard_fonts::find(fonts, "noto44b");
    if (!title_font || !small_font || !prefix_font || !month_font || !digits_font || !today_font ||
        component.pixels.w < 200 || component.pixels.h < reference_height) return false;
    const int width = component.pixels.w;
    const int height = component.pixels.h;
    const int vertical_shift = (height - reference_height) / 2;
    if (!draw_gray_number && !draw_regular_fields) return true;
    const char *title = countdown.valid ? countdown.title : "";
    const char *date = countdown.valid ? countdown.date_label : "";
    const char *prefix = countdown.valid ? countdown.prefix : "";
    const char *unit = countdown.valid ? countdown.unit : "";
    const char *side = countdown.valid ? countdown.side : "";
    const char *left = countdown.valid ? countdown.footer_left : "";
    const char *right = countdown.valid ? countdown.footer_right : "";

    const bool reverse=countdown.valid && countdown.reverse;
    if (reverse && !dashboard_canvas::protect_region(canvas, component.pixels)) return false;
    if (reverse) {
        constexpr uint16_t inset = 4;
        constexpr uint16_t radius = 4;
        const uint16_t x = component.pixels.x + inset;
        const uint16_t y = component.pixels.y + inset;
        const uint16_t w = component.pixels.w - 2 * inset;
        const uint16_t h = component.pixels.h - 2 * inset;
        if (!dashboard_raster::fill_gray2(canvas.gray2, canvas.gray2_bytes,
                x, y + radius, w, h - 2 * radius, 0)) return false;
        // Pixel-center samples of a 4 px quarter circle.
        constexpr uint16_t corner_inset[radius] = {2, 1, 0, 0};
        for (uint16_t row = 0; row < radius; ++row) {
            const uint16_t cut = corner_inset[row];
            if (!dashboard_raster::fill_gray2(canvas.gray2, canvas.gray2_bytes,
                    x + cut, y + row, w - 2 * cut, 1, 0) ||
                !dashboard_raster::fill_gray2(canvas.gray2, canvas.gray2_bytes,
                    x + cut, y + h - 1 - row, w - 2 * cut, 1, 0)) return false;
        }
        if (!dashboard_canvas::add_field_region(canvas, component, FIELD_PAPER, REV_TEXT,
                {inset, inset, w, h})) return false;
    }
    if (reverse && !draw_icon(canvas, component, countdown.icon, true)) return false;
    const int bar_y = 106 + vertical_shift;
    if (reverse && (bar_y < 0 || !draw_bar(canvas, component, FIELD_BAR, REV_TEXT,
            countdown.progress_percent, static_cast<uint16_t>(bar_y), true))) return false;
    const int date_width=measure(*small_font, nullptr, date);
    const int title_available=std::max(1,width-32-12-date_width-(date_width?5:0));
    if (!dashboard_canvas::draw_text_fit(canvas, component, FIELD_TITLE, REV_HEADER,
            *title_font, title, 32, 30, static_cast<uint16_t>(title_available), true, reverse) ||
        !dashboard_canvas::draw_text(canvas, component, FIELD_DATE, REV_HEADER,
            *small_font, nullptr, date, static_cast<int16_t>(width-12-date_width), 25, true, reverse)) return false;
    const auto *number = countdown.valid ? countdown.number : "";
    const double prefix_width_svg=double(codepoints(prefix))*(countdown.english?34.0*0.56:44.0);
    const double unit_width_svg=double(codepoints(unit))*(countdown.english?34.0*0.56:44.0);
    const size_t count=std::max<size_t>(1,codepoints(number));
    int width100=countdown.numeric_days
        ? dashboard_canvas::scaled_number_ink_width(*digits_font,number,100,0,true) : 1;
    if (countdown.numeric_days && width100 <= 0 && *number) return false;
    if (width100 <= 0) width100=1;
    const double svg_size=std::clamp((525.0-prefix_width_svg-unit_width_svg-25.0-
        8.0*double(count-1))/(double(width100)/100.0),66.0,174.0);
    const uint8_t number_size=static_cast<uint8_t>(std::lround(svg_size/3.0));
    const int number_x=int(std::lround((40.0+prefix_width_svg+16.0)/3.0));
    const int number_width=countdown.numeric_days
        ? dashboard_canvas::scaled_number_ink_width(*digits_font,number,number_size,8,true) : 0;
    if (countdown.numeric_days && number_width <= 0 && *number) return false;
    const int unit_x=int(std::min(620.0/3.0, double(number_x+number_width+5)));
    if (!dashboard_canvas::draw_text(canvas, component, FIELD_PREFIX, REV_PREFIX_UNIT,
            *prefix_font, nullptr, prefix, 13, 78 + vertical_shift, true, reverse) ||
        !dashboard_canvas::draw_text(canvas, component, FIELD_UNIT, REV_PREFIX_UNIT,
            *prefix_font, nullptr, unit, static_cast<int16_t>(unit_x), 79 + vertical_shift, true, reverse)) return false;
    unsigned duration_years = 0, duration_months = 0;
    const bool split_together = countdown.english && countdown.together_preset &&
                                together_duration(side, duration_years, duration_months);
    if (split_together) {
        char years[24]{}, months[24]{};
        const int years_len = std::snprintf(years, sizeof(years), "%u years", duration_years);
        const int months_len = std::snprintf(months, sizeof(months), "%u months", duration_months);
        if (years_len < 0 || size_t(years_len) >= sizeof(years) || months_len < 0 ||
            size_t(months_len) >= sizeof(months) ||
            !dashboard_canvas::draw_text(canvas, component, FIELD_SIDE, REV_SIDE,
                *title_font, nullptr, years,
                static_cast<int16_t>(width-12-measure(*title_font,nullptr,years)),47 + vertical_shift,true,reverse) ||
            !dashboard_canvas::draw_text(canvas, component, FIELD_SIDE, REV_SIDE,
                *month_font, nullptr, months,
                static_cast<int16_t>(width-12-measure(*month_font,nullptr,months)),65 + vertical_shift,true,reverse)) return false;
    } else if (countdown.english && countdown.wedding_preset && wedding_year(side)) {
        if (!dashboard_canvas::draw_text(canvas, component, FIELD_SIDE, REV_SIDE,
                *title_font, nullptr, side,
                static_cast<int16_t>(width-12-measure(*title_font,nullptr,side)),47 + vertical_shift,true,reverse)) return false;
    } else if (!dashboard_canvas::draw_text(canvas, component, FIELD_SIDE, REV_SIDE,
            *small_font, nullptr, side,
            static_cast<int16_t>(width-12-measure(*small_font,nullptr,side)),48 + vertical_shift,true,reverse)) return false;
    if (!dashboard_canvas::draw_text(canvas, component, FIELD_FOOTER_LEFT, REV_TEXT,
            *small_font, nullptr, left, 13, height - 19, true, reverse) ||
        !dashboard_canvas::draw_text(canvas, component, FIELD_FOOTER_RIGHT, REV_TEXT,
            *small_font, nullptr, right,
            static_cast<int16_t>(width-14-measure(*small_font,nullptr,right)),height - 19,true,reverse)) return false;
    if (countdown.numeric_days) {
        if (number_x < 0 || number_x >= width-8 || !dashboard_canvas::draw_scaled_number(canvas, component,
                FIELD_NUMBER, REV_NUMBER, *digits_font, number, static_cast<int16_t>(number_x), 85 + vertical_shift,
                number_size, 8,
                static_cast<uint16_t>(width-number_x-8), true, reverse, true)) return false;
    } else if (!dashboard_canvas::draw_text(canvas, component, FIELD_NUMBER, REV_NUMBER,
            *today_font, nullptr, number, 13, 79 + vertical_shift, true, reverse)) return false;
    if (!draw_regular_fields) return true;
    if (!reverse && !draw_icon(canvas, component, countdown.icon, false)) return false;
    if (!reverse && (bar_y < 0 || !draw_bar(canvas, component, FIELD_BAR, REV_TEXT,
                  countdown.valid ? countdown.progress_percent : 0,
                  static_cast<uint16_t>(bar_y)))) return false;
    return true;
}

bool render_active(dashboard_canvas::Canvas &canvas,
                   const dashboard_field_index::Component *components,
                   size_t component_count, const CountdownView *countdowns,
                   size_t countdown_count, const dashboard_fonts::Catalog &fonts,
                   bool draw_gray_numbers, bool draw_regular_fields) {
    if ((component_count && !components) || (countdown_count && !countdowns)) return false;
    size_t active_count = 0;
    for (size_t i = 0; i < component_count; ++i)
        active_count += std::strcmp(components[i].kind, "countdown_anniversary") == 0 ? 1U : 0U;
    for (size_t i = 0; i < component_count; ++i) {
        if (std::strcmp(components[i].kind, "countdown_anniversary") != 0) continue;
        const CountdownView *match = nullptr;
        for (size_t c = 0; c < countdown_count; ++c)
            if (dashboard_layout::stable_instance_key(countdowns[c].id) == components[i].instance_key) {
                if (match) return false;
                match = &countdowns[c];
            }
        if (!match || !render(canvas, components[i], *match, fonts,
                              draw_gray_numbers, draw_regular_fields)) return false;
    }
    return active_count <= dashboard_layout::max_instances;
}
} // namespace dashboard_countdown_renderer
