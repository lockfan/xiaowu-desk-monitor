#include "dashboard_lunar_renderer.hpp"

#include "dashboard_layout_schema.hpp"
#include "dashboard_raster.hpp"
#include "dashboard_h5_lunar_font.hpp"
#include "dashboard_h5_pixel_font.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace dashboard_lunar_renderer {
namespace {
constexpr uint32_t REV_LUNAR = 0x4C554E01U;
constexpr uint32_t FIELD_DATE = 0x4C554E44U;
constexpr uint32_t FIELD_ZODIAC = 0x4C555A4FU;
constexpr uint32_t FIELD_GANZHI = 0x4C55475AU;
constexpr uint32_t FIELD_DAY_MARK = 0x4C55444DU;
constexpr uint32_t FIELD_YI = 0x4C555949U;
constexpr uint32_t FIELD_JI = 0x4C554A49U;
constexpr uint32_t FIELD_DAY_DEITY = 0x4C554444U;
constexpr uint32_t FIELD_CURRENT_TIME = 0x4C554354U;
constexpr uint32_t FIELD_CURRENT_DEITY = 0x4C554344U;
constexpr uint32_t FIELD_HOUR_BRANCH = 0x4C554800U;
constexpr uint32_t FIELD_HOUR_LUCK = 0x4C554C00U;
constexpr uint32_t FIELD_HOUR_MARKER = 0x4C554D00U;
constexpr uint32_t FIELD_FESTIVAL = 0x4C554645U;

int measure(const dashboard_fonts::FontView &font, const char *text) {
    const auto sink = [](void *, int16_t, int16_t, uint8_t) {};
    return dashboard_fonts::draw_utf8(font, nullptr, text, 0, font.nominal, sink, nullptr);
}

bool copy_utf8_prefix(const dashboard_fonts::FontView &font, const char *source,
                      int maximum, char *output, size_t capacity) {
    if (!output || !capacity || maximum < 0) return false;
    output[0] = '\0';
    if (!source) return true;
    const size_t length = std::strlen(source);
    size_t cursor = 0, written = 0;
    while (cursor < length) {
        const size_t start = cursor;
        const uint8_t lead = static_cast<uint8_t>(source[cursor++]);
        size_t extra = lead < 0x80 ? 0 : (lead >= 0xC2 && lead <= 0xDF ? 1 :
            lead >= 0xE0 && lead <= 0xEF ? 2 : lead >= 0xF0 && lead <= 0xF4 ? 3 : 0);
        if (extra > length - cursor) extra = 0;
        cursor += extra;
        const size_t bytes = cursor - start;
        if (written + bytes >= capacity) break;
        std::memcpy(output + written, source + start, bytes);
        written += bytes; output[written] = '\0';
        if (measure(font, output) > maximum) { output[written - bytes] = '\0'; break; }
    }
    return true;
}

void append_utf8(char *output, size_t capacity, const char *source) {
    if (!output || !capacity || !source) return;
    size_t written = std::strlen(output), cursor = 0, length = std::strlen(source);
    while (cursor < length) {
        const size_t start = cursor;
        const uint8_t lead = static_cast<uint8_t>(source[cursor++]);
        size_t extra = lead < 0x80 ? 0 : (lead >= 0xC2 && lead <= 0xDF ? 1 :
            lead >= 0xE0 && lead <= 0xEF ? 2 : lead >= 0xF0 && lead <= 0xF4 ? 3 : 0);
        if (extra > length - cursor) extra = 0;
        cursor += extra;
        const size_t bytes = cursor - start;
        if (written + bytes >= capacity) break;
        std::memcpy(output + written, source + start, bytes);
        written += bytes;
        output[written] = '\0';
    }
}

unsigned action_units(const char *text) {
    unsigned units = 0;
    for (const auto *p = reinterpret_cast<const unsigned char *>(text); *p; ++p) {
        if ((*p & 0xC0U) == 0x80U) continue;
        units += *p == ' ' ? 28U : (*p < 0x80U ? 55U : 100U);
    }
    return units;
}

void action_line(const char actions[10][24], uint8_t count, char *out, size_t capacity) {
    out[0] = '\0';
    // Older test fixtures can omit counts, but real captures always set them.
    unsigned available = count;
    if (!available) while (available < 10 && actions[available][0]) ++available;
    unsigned used = 0;
    for (; used < available && used < 10; ++used) {
        char candidate[64]{};
        append_utf8(candidate, sizeof(candidate), out);
        if (used) append_utf8(candidate, sizeof(candidate), " ");
        append_utf8(candidate, sizeof(candidate), actions[used]);
        if (action_units(candidate) + (used + 1 < available ? 83U : 0U) > 1040U ||
            std::strlen(candidate) >= capacity) break;
        std::strcpy(out, candidate);
    }
    if (used < available) append_utf8(out, capacity, " …");
}

bool draw_rule(dashboard_canvas::Canvas &canvas,
               const dashboard_field_index::Component &component, uint32_t id, uint16_t x, uint16_t y, int width) {
    if (y >= component.pixels.h || width <= 0 || unsigned(x) + unsigned(width) > component.pixels.w) return false;
    if (!dashboard_raster::fill_gray2(canvas.gray2, canvas.gray2_bytes,
            uint16_t(component.pixels.x + x), uint16_t(component.pixels.y + y),
            static_cast<uint16_t>(width), 1, 0)) return false;
    return dashboard_canvas::add_field_region(canvas, component, id,
        REV_LUNAR, {x, y, static_cast<uint16_t>(width), 1});
}

bool draw_hour_frame(dashboard_canvas::Canvas &canvas,
                     const dashboard_field_index::Component &component,
                     uint32_t field_id, int left, int top, int right, int bottom) {
    if (left < 0 || top < 0 || right <= left || bottom <= top ||
        right > component.pixels.w || bottom > component.pixels.h) return false;
    const uint16_t x = uint16_t(component.pixels.x + left), y = uint16_t(component.pixels.y + top);
    const uint16_t w = uint16_t(right - left), h = uint16_t(bottom - top);
    if (!dashboard_raster::fill_gray2(canvas.gray2, canvas.gray2_bytes, x, y, w, 1, 0) ||
        !dashboard_raster::fill_gray2(canvas.gray2, canvas.gray2_bytes, x, uint16_t(y + h - 1), w, 1, 0) ||
        !dashboard_raster::fill_gray2(canvas.gray2, canvas.gray2_bytes, x, y, 1, h, 0) ||
        !dashboard_raster::fill_gray2(canvas.gray2, canvas.gray2_bytes, uint16_t(x + w - 1), y, 1, h, 0)) return false;
    return dashboard_canvas::add_field_region(canvas, component, field_id, REV_LUNAR,
        {uint16_t(left), uint16_t(top), w, h});
}

bool render_one(dashboard_canvas::Canvas &canvas,
                const dashboard_field_index::Component &component,
                const LunarView &view, const dashboard_fonts::Catalog &fonts,
                bool protected_only) {
    const auto *date_font = dashboard_fonts::find(fonts, "lunar23b");
    const auto *action_font = dashboard_fonts::find(fonts, "lunar14");
    const auto *year_font = dashboard_fonts::find(fonts, "lunar11");
    const auto *badge_font = dashboard_fonts::find(fonts, "lunar10b");
    const auto *clfn24 = dashboard_fonts::find(fonts, "clfn16-bold");
    dashboard_fonts::FontView h5_lunar{};
    if (!dashboard_fonts::open_pack(dashboard_h5_lunar_font::pack, sizeof(dashboard_h5_lunar_font::pack), h5_lunar)) return false;
    const auto *row_font = &h5_lunar;
    if (!date_font || !action_font || !year_font || !badge_font || !clfn24 || component.pixels.w < 224 || component.pixels.h < 150)
        return false;
    const int width = component.pixels.w;
    const int height = component.pixels.h;
    const int right = width - 8;
    const int top_baseline = 29;
    const char *main_date = view.protected_valid ? view.lunar_date : "黄历";
    const int main_width = measure(*date_font, main_date);
    if (main_width > width - 100 || !dashboard_canvas::draw_text(canvas, component,
            FIELD_DATE, REV_LUNAR, *date_font, nullptr, main_date, 12,
            static_cast<int16_t>(top_baseline), true)) return false;
    char zodiac[32]{};
    if (!copy_utf8_prefix(*year_font, view.zodiac, width - main_width - 30,
                         zodiac, sizeof(zodiac))) return false;
    const int zodiac_width = measure(*year_font, zodiac);
    if (*zodiac && !dashboard_canvas::draw_text(canvas, component, FIELD_ZODIAC,
            REV_LUNAR, *year_font, nullptr, zodiac,
            static_cast<int16_t>((width * 730 + 400) / 800 - zodiac_width), 24, true)) return false;

    const char *gan_zhi = view.protected_valid ? view.gan_zhi : "日期未同步";
    char clipped_gan_zhi[48]{};
    const int category_width = *view.day_category ? measure(*badge_font, view.day_category) + 8 : 0;
    const int category_x = right - category_width;
    if (!copy_utf8_prefix(*year_font, gan_zhi, category_width ? category_x - 16 : width - 16,
            clipped_gan_zhi, sizeof(clipped_gan_zhi)) ||
        !dashboard_canvas::draw_text(canvas, component, FIELD_GANZHI, REV_LUNAR,
            *year_font, nullptr, clipped_gan_zhi, 12, 51, true)) return false;
    if (category_width) {
        const uint16_t badge_y = 37;
        const bool dark_badge = std::strcmp(view.day_category, "黑道") == 0;
        if (category_width > 56 || badge_y + 16 > component.pixels.h || category_x < 8) return false;
        if (dark_badge && !dashboard_canvas::fill_rect(canvas, component, FIELD_DAY_MARK, REV_LUNAR,
                {static_cast<uint16_t>(category_x), badge_y, static_cast<uint16_t>(category_width), 16}, 0)) return false;
        if (!dashboard_canvas::draw_text(canvas, component, FIELD_DAY_MARK, REV_LUNAR,
                *badge_font, nullptr, view.day_category, static_cast<int16_t>(category_x + 4),
                static_cast<int16_t>(badge_y + 12), true, dark_badge)) return false;
    }
    const char *occasion = *view.festival ? view.festival : view.solar_term;
    if (*occasion) {
        const int bx = (width * 556 + 400) / 800;
        const int bw = (width * 142 + 400) / 800;
        const int text_width = measure(*badge_font, occasion);
        if (bx < 0 || bw < 1 || bx + bw > width ||
            !dashboard_canvas::fill_rect(canvas, component, FIELD_FESTIVAL, REV_LUNAR,
                {static_cast<uint16_t>(bx), 37, static_cast<uint16_t>(bw), 16}, 0) ||
            !dashboard_canvas::draw_text_fit(canvas, component, FIELD_FESTIVAL, REV_LUNAR,
                *badge_font, occasion, static_cast<int16_t>(bx + std::max(0, (bw - text_width) / 2)),
                49, static_cast<uint16_t>(bw), true, true)) return false;
    }
    const int column_right = width - 72;
    char yi[48]{}; char ji[48]{};
    action_line(view.yi, view.yi_count, yi, sizeof(yi));
    action_line(view.ji, view.ji_count, ji, sizeof(ji));
    char yi_clip[48]{}; char ji_clip[48]{};
    if (!copy_utf8_prefix(*action_font, yi, column_right - 36, yi_clip, sizeof(yi_clip)) ||
        !copy_utf8_prefix(*action_font, ji, column_right - 36, ji_clip, sizeof(ji_clip))) return false;
    const int yi_y = 78;
    const int ji_y = 100;
    if (!dashboard_canvas::draw_text(canvas, component, FIELD_YI, REV_LUNAR,
            *action_font, nullptr, yi_clip, 36, static_cast<int16_t>(yi_y), true) ||
        !dashboard_canvas::draw_text(canvas, component, FIELD_JI, REV_LUNAR,
            *action_font, nullptr, ji_clip, 36, static_cast<int16_t>(ji_y), true)) return false;
    for (int row = 0; row < 2; ++row) {
        const uint32_t id = row ? FIELD_JI : FIELD_YI;
        const uint16_t y = static_cast<uint16_t>(row ? 89 : 67);
        if (!dashboard_canvas::fill_rect(canvas, component, id, REV_LUNAR, {11, y, 18, 16}, 0) ||
            !dashboard_canvas::draw_text(canvas, component, id, REV_LUNAR, *badge_font, nullptr,
                row ? "忌" : "宜", 15, static_cast<int16_t>(y + 12), true, true)) return false;
    }
    if (protected_only) return true;
    const double rule_scale = std::min(width / 800.0, height / 480.0);
    const double rule_pad_x = (width - 800.0 * rule_scale) / 2;
    const double rule_pad_y = (height - 480.0 * rule_scale) / 2;
    const int rule_left = int(std::lround(rule_pad_x + 64 * rule_scale));
    const int rule_right = int(std::lround(rule_pad_x + 736 * rule_scale));
    const int first_rule_y = int(std::lround(rule_pad_y + (192 - 18) * rule_scale));
    const int second_rule_y = int(std::lround(rule_pad_y + (350 - 18) * rule_scale));
    if (!draw_rule(canvas, component, FIELD_DAY_MARK + 1, uint16_t(rule_left), uint16_t(first_rule_y), rule_right - rule_left + 1) ||
        !draw_rule(canvas, component, FIELD_DAY_MARK + 2, uint16_t(rule_left), uint16_t(second_rule_y), rule_right - rule_left + 1)) return false;

    char current_time[24]{};
    if (view.current_branch[0]) std::snprintf(current_time, sizeof(current_time), "%s时", view.current_branch);
    else std::strcpy(current_time, "—");
    const int time_width = measure(*clfn24, current_time);
    const int hour_right = int(std::lround(rule_pad_x + 766 * rule_scale));
    const int hour_baseline = int(std::lround(rule_pad_y + (286 - 18) * rule_scale));
    const int detail_baseline = int(std::lround(rule_pad_y + (337 - 18) * rule_scale));
    if (time_width > width - column_right || !dashboard_canvas::draw_text(canvas, component,
            FIELD_CURRENT_TIME, REV_LUNAR, *clfn24, nullptr, current_time,
            static_cast<int16_t>(hour_right - time_width), static_cast<int16_t>(hour_baseline))) return false;
    char deity[32]{};
    std::snprintf(deity, sizeof(deity), "%s %s", view.current_deity, view.current_luck);
    char deity_clip[32]{};
    dashboard_h5_pixel_font::State pixel_state{};
    dashboard_fonts::FontView pixel_font{};
    if (!dashboard_h5_pixel_font::open(pixel_state, pixel_font, canvas.h5_pixel_font, canvas.h5_pixel_font_bytes,
            canvas.mono_overlay, canvas.mono_overlay_bytes)) return false;
    if ((view.current_deity[0] || view.current_luck[0]) &&
        (!copy_utf8_prefix(pixel_font, deity, width - column_right, deity_clip, sizeof(deity_clip)) ||
         !dashboard_canvas::draw_text(canvas, component, FIELD_CURRENT_DEITY, REV_LUNAR,
            pixel_font, nullptr, deity_clip, static_cast<int16_t>(hour_right - measure(pixel_font, deity_clip)),
            static_cast<int16_t>(detail_baseline)))) return false;

    // H5 cardSvg: viewBox 800x480, enclosing group translate(0,-18).
    const double scale = std::min(width / 800.0, height / 480.0);
    const double pad_x = (width - 800.0 * scale) / 2;
    const double pad_y = (height - 480.0 * scale) / 2;
    const auto px = [&](int x) { return int(std::lround(pad_x + x * scale)); };
    const auto py = [&](int y) { return int(std::lround(pad_y + (y - 18) * scale)); };
    const int branch_baseline = py(408);
    const int luck_baseline = py(452) + 4; // Fusion Pixel 12px, middle baseline.
    for (unsigned i = 0; i < 12; ++i) {
        const int source_x = 70 + int(i) * 60;
        const int cx = px(source_x);
        const int branch_width = measure(*row_font, view.hours[i].branch);
        const int luck_width = measure(*row_font, view.hours[i].luck);
        const int branch_x = cx - branch_width / 2;
        const int luck_x = cx - luck_width / 2;
        const uint32_t branch_id = FIELD_HOUR_BRANCH + i;
        if (*view.hours[i].branch && !dashboard_canvas::draw_text(canvas, component,
                branch_id, REV_LUNAR, *row_font, nullptr, view.hours[i].branch,
                static_cast<int16_t>(branch_x), static_cast<int16_t>(branch_baseline))) return false;
        const int line_left = px(source_x - 24), line_right = px(source_x + 24);
        if (!dashboard_canvas::fill_rect(canvas, component, FIELD_HOUR_LUCK + i, REV_LUNAR,
                {uint16_t(line_left), uint16_t(py(425)), uint16_t(line_right - line_left), 1}, 0)) return false;
        const bool unlucky = std::strcmp(view.hours[i].luck, "凶") == 0;
        if (unlucky) {
            const int left = px(source_x - 26), right_edge = px(source_x + 26);
            const int top = py(429), bottom = py(475);
            if (!dashboard_canvas::fill_rect(canvas, component, FIELD_HOUR_LUCK + i, REV_LUNAR,
                    {uint16_t(left), uint16_t(top), uint16_t(right_edge - left), uint16_t(bottom - top)}, 0)) return false;
        }
        if (*view.hours[i].luck && !dashboard_canvas::draw_text(canvas, component,
                FIELD_HOUR_LUCK + i, REV_LUNAR, *row_font, nullptr, view.hours[i].luck,
                static_cast<int16_t>(luck_x), static_cast<int16_t>(luck_baseline), false, unlucky)) return false;
        // H5 export replaces the preview circle with a one-pixel frame that
        // encloses both the branch and luck cells.
        if (view.hours[i].current && !draw_hour_frame(canvas, component, FIELD_HOUR_MARKER + i,
                px(source_x - 28), py(366), px(source_x + 28), py(478))) return false;
    }
    return true;
}
} // namespace

bool render_active(dashboard_canvas::Canvas &canvas,
                   const dashboard_field_index::Component *components, size_t component_count,
                   const LunarView *lunar, size_t lunar_count,
                   const dashboard_fonts::Catalog &fonts, bool protected_gray_only) {
    if ((component_count && !components) || (lunar_count && !lunar)) return false;
    size_t active = 0;
    for (size_t i = 0; i < component_count; ++i) {
        if (std::strcmp(components[i].kind, "lunar_almanac") != 0) continue;
        ++active;
        const LunarView *match = nullptr;
        for (size_t a = 0; a < lunar_count; ++a)
            if (dashboard_layout::stable_instance_key(lunar[a].id) == components[i].instance_key) {
                if (match) return false;
                match = &lunar[a];
            }
        if (!match || !render_one(canvas, components[i], *match, fonts, protected_gray_only)) return false;
    }
    return active <= dashboard_layout::max_instances;
}
} // namespace dashboard_lunar_renderer
