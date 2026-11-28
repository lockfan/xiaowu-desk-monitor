#include "dashboard_status_renderer.hpp"

#include "dashboard_layout_schema.hpp"
#include "dashboard_raster.hpp"
#include "dashboard_h5_pixel_font.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>

#ifdef ESP_PLATFORM
#include "esp_log.h"
#else
#define ESP_LOGE(tag, format, ...) std::fprintf(stderr, "%s: " format "\n", tag, ##__VA_ARGS__)
#endif

namespace dashboard_status_renderer {
namespace {
constexpr char TAG[] = "dashboard-status";
constexpr uint32_t REV_AI = 0x41490006U;
constexpr uint32_t AI_TITLE = 0x4149544CU;
constexpr uint32_t AI_LOGO = 0x41494C4FU;
constexpr uint32_t AI_TAG = 0x41495447U;
constexpr uint32_t AI_FIVE_LABEL = 0x414C3548U;
constexpr uint32_t AI_SEVEN_LABEL = 0x414C3744U;
constexpr uint32_t AI_FIVE_SEPARATOR = 0x41533548U;
constexpr uint32_t AI_SEVEN_SEPARATOR = 0x41533744U;
constexpr uint32_t AI_FIVE = 0x41493548U;
constexpr uint32_t AI_SEVEN = 0x41493744U;
constexpr uint32_t AI_RESET_FIVE = 0x41495235U;
constexpr uint32_t AI_RESET_SEVEN = 0x41495237U;
constexpr int COUNT_PERCENT_GAP = 2;
constexpr int RESET_TEXT_GAP = 2;
constexpr const char *CLOCK_DIGITS[12] = {
    "01111110", "11111111", "11000011", "11000011", "11000111", "11001011",
    "11010011", "11100011", "11000011", "11000011", "11111111", "01111110"
};
constexpr const char *CLOCK_ONE[12] = {
    "00111000", "01111000", "00011000", "00011000", "00011000", "00011000",
    "00011000", "00011000", "00011000", "00011000", "01111110", "01111110"
};
constexpr const char *CLOCK_TWO[12] = {
    "01111110", "01111111", "00000011", "00000011", "00000011", "01111111",
    "11111111", "11000000", "11000000", "11000000", "11111111", "01111111"
};
constexpr const char *CLOCK_THREE[12] = {
    "01111110", "01111111", "00000011", "00000011", "00000011", "00111111",
    "00111111", "00000011", "00000011", "00000011", "01111111", "01111110"
};
constexpr const char *CLOCK_FOUR[12] = {
    "11000011", "11000011", "11000011", "11000011", "11000011", "11111111",
    "11111111", "00000011", "00000011", "00000011", "00000011", "00000011"
};
constexpr const char *CLOCK_FIVE[12] = {
    "11111110", "11111110", "11000000", "11000000", "11000000", "11111110",
    "01111111", "00000011", "00000011", "00000011", "11111111", "11111110"
};
constexpr const char *CLOCK_SIX[12] = {
    "01111110", "11111110", "11000000", "11000000", "11000000", "11111110",
    "11111111", "11000011", "11000011", "11000011", "11111111", "01111110"
};
constexpr const char *CLOCK_SEVEN[12] = {
    "11111111", "11111111", "00000011", "00000011", "00000110", "00001100",
    "00011000", "00011000", "00011000", "00011000", "00011000", "00011000"
};
constexpr const char *CLOCK_EIGHT[12] = {
    "01111110", "11111111", "11000011", "11000011", "11000011", "01111110",
    "01111110", "11000011", "11000011", "11000011", "11111111", "01111110"
};
constexpr const char *CLOCK_NINE[12] = {
    "01111110", "11111111", "11000011", "11000011", "11000011", "11111111",
    "01111111", "00000011", "00000011", "00000011", "01111111", "01111110"
};
constexpr const char *CLOCK_DOT[12] = {
    "00000000", "00000000", "00000000", "00000000", "00000000", "00000000",
    "00000000", "00000000", "00000000", "00000000", "00011000", "00011000"
};
constexpr const char *CLOCK_MINUS[12] = {
    "00000000", "00000000", "00000000", "00000000", "00000000", "01111110",
    "01111110", "00000000", "00000000", "00000000", "00000000", "00000000"
};
const char *const *clock_glyph(char c) {
    switch (c) {
    case '0': return CLOCK_DIGITS;
    case '1': return CLOCK_ONE;
    case '2': return CLOCK_TWO;
    case '3': return CLOCK_THREE;
    case '4': return CLOCK_FOUR;
    case '5': return CLOCK_FIVE;
    case '6': return CLOCK_SIX;
    case '7': return CLOCK_SEVEN;
    case '8': return CLOCK_EIGHT;
    case '9': return CLOCK_NINE;
    case '.': return CLOCK_DOT;
    case '-': return CLOCK_MINUS;
    default: return nullptr;
    }
}

int measure(const dashboard_fonts::FontView &font,
            const dashboard_fonts::FontView *fallback, const char *text) {
    const auto sink = [](void *, int16_t, int16_t, uint8_t) {};
    return dashboard_fonts::draw_utf8(font, fallback, text, 0, font.nominal, sink, nullptr);
}

bool draw_clock_count(dashboard_canvas::Canvas &canvas,
                      const dashboard_field_index::Component &component, const char *text,
                      uint32_t field_id, uint32_t render_revision, int x, int baseline) {
    if (!text || !*text || x < 0 || baseline < 10 || baseline >= int(component.pixels.h)) return false;
    int left = int(component.pixels.w), top = int(component.pixels.h), right = 0, bottom = 0;
    int cursor = x;
    for (const char *p = text; *p; ++p, cursor += 9) {
        const auto *glyph = clock_glyph(*p);
        if (!glyph) return false;
        for (int y = 0; y < 12; ++y) {
            for (int gx = 0; gx < 8; ++gx) {
                if (glyph[y][gx] != '1') continue;
                const int px = cursor + gx, py = baseline - 12 + y;
                if (px < 0 || py < 0 || px >= int(component.pixels.w) || py >= int(component.pixels.h)) return false;
                u8g2_DrawPixel(&canvas.u8g2, int(component.pixels.x) + px, int(component.pixels.y) + py);
                left = std::min(left, px); top = std::min(top, py);
                right = std::max(right, px + 1); bottom = std::max(bottom, py + 1);
            }
        }
    }
    if (right <= left || bottom <= top) return false;
    return dashboard_canvas::add_field_region(canvas, component, field_id, render_revision,
        {static_cast<uint16_t>(left), static_cast<uint16_t>(top),
         static_cast<uint16_t>(right - left), static_cast<uint16_t>(bottom - top)});
}

int reset_clock_width(const char *text, const dashboard_fonts::FontView &pixel_font) {
    int width = 0;
    bool previous_digit = false;
    for (const char *p = text; *p;) {
        const bool digit = *p >= '0' && *p <= '9';
        const char *start = p;
        while (*p && ((*p >= '0' && *p <= '9') == digit)) ++p;
        if (previous_digit || width) width += RESET_TEXT_GAP;
        if (digit) width += int(p - start) * 9;
        else {
            char run[64]{};
            const size_t length = static_cast<size_t>(p - start);
            std::memcpy(run, start, length);
            width += measure(pixel_font, nullptr, run);
        }
        previous_digit = digit;
    }
    return width;
}

struct ResetDrawContext {
    dashboard_canvas::Canvas *canvas;
    const dashboard_field_index::Component *component;
    int left, top, right, bottom;
};

void reset_pixel(void *opaque, int16_t x, int16_t y, uint8_t) {
    auto &ctx = *static_cast<ResetDrawContext *>(opaque);
    const int local_x = int(x) - int(ctx.component->pixels.x);
    const int local_y = int(y) - int(ctx.component->pixels.y);
    if (local_x < 0 || local_y < 0 || local_x >= int(ctx.component->pixels.w) ||
        local_y >= int(ctx.component->pixels.h)) return;
    u8g2_DrawPixel(&ctx.canvas->u8g2, x, y);
    ctx.left = std::min(ctx.left, local_x); ctx.top = std::min(ctx.top, local_y);
    ctx.right = std::max(ctx.right, local_x + 1); ctx.bottom = std::max(ctx.bottom, local_y + 1);
}

bool draw_reset_mixed(dashboard_canvas::Canvas &canvas,
                      const dashboard_field_index::Component &component,
                      const dashboard_fonts::FontView &pixel_font, const char *text,
                      uint32_t field_id, int right_edge, int baseline) {
    const int width = reset_clock_width(text, pixel_font);
    int cursor = right_edge - width;
    if (cursor < 0) return false;
    ResetDrawContext ctx{&canvas, &component, int(component.pixels.w), int(component.pixels.h), 0, 0};
    for (const char *p = text; *p;) {
        const bool digit = *p >= '0' && *p <= '9';
        const char *start = p;
        while (*p && ((*p >= '0' && *p <= '9') == digit)) ++p;
        if (digit) {
            for (const char *d = start; d < p; ++d, cursor += 9) {
                const auto *glyph = clock_glyph(*d);
                if (!glyph) return false;
                for (int y = 0; y < 12; ++y) for (int x = 0; x < 8; ++x) {
                    if (glyph[y][x] != '1') continue;
                    reset_pixel(&ctx, int16_t(component.pixels.x + cursor + x),
                                int16_t(component.pixels.y + baseline - 10 + y), 0);
                }
            }
        } else {
            char run[64]{};
            const size_t length = static_cast<size_t>(p - start);
            if (length >= sizeof(run)) return false;
            std::memcpy(run, start, length);
            dashboard_fonts::Bounds ink{};
            dashboard_fonts::draw_utf8(pixel_font, nullptr, run,
                int16_t(component.pixels.x + cursor), int16_t(component.pixels.y + baseline),
                reset_pixel, &ctx, &ink);
            if (!ink.valid) return false;
            cursor += measure(pixel_font, nullptr, run);
        }
        if (*p) cursor += RESET_TEXT_GAP;
    }
    if (ctx.right <= ctx.left || ctx.bottom <= ctx.top) return false;
    return dashboard_canvas::add_field_region(canvas, component, field_id, REV_AI,
        {static_cast<uint16_t>(ctx.left), static_cast<uint16_t>(ctx.top),
         static_cast<uint16_t>(ctx.right - ctx.left), static_cast<uint16_t>(ctx.bottom - ctx.top)});
}

bool draw_bar(dashboard_canvas::Canvas &canvas,
              const dashboard_field_index::Component &component, uint32_t field_id,
              uint32_t revision, int x, int y, int width, float percent) {
    if (percent < 0 || percent > 100 || x < 0 || y < 0 || width < 20 || y + 14 > component.pixels.h ||
        x + width > component.pixels.w) return false;
    const uint16_t sx = uint16_t(component.pixels.x + x), sy = uint16_t(component.pixels.y + y);
    const uint16_t w = static_cast<uint16_t>(width), h = 14;
    if (!dashboard_raster::fill_gray2(canvas.gray2, canvas.gray2_bytes, sx, sy, w, h, 3) ||
        !dashboard_raster::fill_gray2(canvas.gray2, canvas.gray2_bytes, sx, sy, w, 1, 0) ||
        !dashboard_raster::fill_gray2(canvas.gray2, canvas.gray2_bytes, sx, uint16_t(sy + h - 1), w, 1, 0) ||
        !dashboard_raster::fill_gray2(canvas.gray2, canvas.gray2_bytes, sx, sy, 1, h, 0) ||
        !dashboard_raster::fill_gray2(canvas.gray2, canvas.gray2_bytes, uint16_t(sx + w - 1), sy, 1, h, 0)) return false;
    const unsigned fill = static_cast<unsigned>(std::lround(float(w - 4) * percent / 100.0f));
    if (fill && !dashboard_raster::fill_gray2(canvas.gray2, canvas.gray2_bytes,
            uint16_t(sx + 2), uint16_t(sy + 2), static_cast<uint16_t>(fill), h - 4, 0)) return false;
    return dashboard_canvas::add_field_region(canvas, component, field_id, revision,
        {static_cast<uint16_t>(x), static_cast<uint16_t>(y), w, h});
}

float remaining_percent_of(float used_percent) {
    // The provider snapshot already stores used_percent in the range 0..100.
    return std::clamp(100.0f - used_percent, 0.0f, 100.0f);
}

void reset_label(int64_t reset_at, bool english, char out[64]) {
    const time_t now = std::time(nullptr);
    if (reset_at <= 0 || now <= 0) {
        std::strcpy(out, english ? "Reset unknown" : "重置时间未知");
        return;
    }
    const int64_t seconds = std::max<int64_t>(0, reset_at - static_cast<int64_t>(now));
    const auto total_minutes = static_cast<unsigned>((seconds + 59) / 60);
    const unsigned days = total_minutes / 1440, hours = total_minutes % 1440 / 60, minutes = total_minutes % 60;
    if (!total_minutes) std::strcpy(out, english ? "Reset due" : "等待重置");
    else if (days) {
        if (english) std::snprintf(out, 64, "Resets in %ud %uh", days, hours);
        else std::snprintf(out, 64, "%u天%u小时后重置", days, hours);
    } else if (english) std::snprintf(out, 64, "Resets in %uh %um", hours, minutes);
    else std::snprintf(out, 64, "%u小时%u分后重置", hours, minutes);
}

void compact_reset_label(int64_t reset_at, bool english, char out[64]) {
    const time_t now = std::time(nullptr);
    if (reset_at <= 0 || now <= 0) {
        std::strcpy(out, english ? "Reset unknown" : "重置未知");
        return;
    }
    const int64_t seconds = std::max<int64_t>(0, reset_at - static_cast<int64_t>(now));
    const auto total_minutes = static_cast<unsigned>((seconds + 59) / 60);
    const unsigned days = total_minutes / 1440, hours = total_minutes % 1440 / 60;
    if (!total_minutes) std::strcpy(out, english ? "Reset due" : "等待重置");
    else if (days) {
        if (english) std::snprintf(out, 64, "%ud left", days);
        else std::snprintf(out, 64, "%u天后重置", days);
    } else if (!hours) {
        if (english) std::snprintf(out, 64, "%um left", total_minutes);
        else std::snprintf(out, 64, "%u分钟后重置", total_minutes);
    } else if (english) std::snprintf(out, 64, "%uh left", hours);
    else std::snprintf(out, 64, "%u小时后重置", hours);
}

bool draw_ai_separator(dashboard_canvas::Canvas &canvas,
                       const dashboard_field_index::Component &component,
                       const dashboard_fonts::FontView &label_font,
                       const dashboard_fonts::FontView &pixel_font,
                       bool english, unsigned row) {
    const char *label = english ? (row == 0 ? "5H REM" : "7D REM") :
                                  (row == 0 ? "5 小时剩余" : "7 天剩余");
    const int x = 13 + measure(label_font, nullptr, label) + (english ? 9 : 0);
    return dashboard_canvas::draw_text(canvas, component,
        row == 0 ? AI_FIVE_SEPARATOR : AI_SEVEN_SEPARATOR, REV_AI,
        pixel_font, nullptr, english ? "·" : "：", int16_t(x), int16_t(65 + row * 50),
        true);
}

bool draw_ai(dashboard_canvas::Canvas &canvas,
             const dashboard_field_index::Component &component,
             const AiUsageView &view, const dashboard_fonts::Catalog &fonts,
             bool protected_only) {
    const auto *noto13 = dashboard_fonts::find(fonts, "noto13");
    const auto *title_font = dashboard_fonts::find(fonts, "noto16b");
    const auto *clfn16 = dashboard_fonts::find(fonts, "clfn16-bold");
    const auto *noto17b = dashboard_fonts::find(fonts, "noto17b");
    dashboard_h5_pixel_font::State pixel_state{};
    dashboard_fonts::FontView pixel_font{};
    if (!dashboard_h5_pixel_font::open(pixel_state, pixel_font, canvas.h5_pixel_font, canvas.h5_pixel_font_bytes,
            canvas.mono_overlay, canvas.mono_overlay_bytes)) return false;
    if (!noto13 || !title_font || !clfn16 || !noto17b || component.pixels.w < 160 || component.pixels.h < 116)
        return false;
    const bool english = view.language == Language::English;
    const char *title = view.claude ? "Claude Code" : "ChatGPT Codex";
    const char *tag = english ? "AI USAGE" : "AI 使用量";
    if (!dashboard_canvas::draw_text(canvas, component, AI_TITLE, REV_AI,
            *noto17b, nullptr, title, 27, 30, true)) return false;
    const int tag_width = measure(*title_font, nullptr, tag);
    const int tag_x = 253 - tag_width;
    if (tag_x < 28 || tag_x + tag_width > int(component.pixels.w) - 12 ||
        !dashboard_canvas::draw_text(canvas, component, AI_TAG, REV_AI,
            *title_font, nullptr, tag, static_cast<int16_t>(tag_x), 30, true)) return false;
    if (!protected_only) {
        for (unsigned y = 0; y < 2; ++y) for (unsigned x = 0; x < 2; ++x)
            if (!dashboard_canvas::fill_rect(canvas, component, AI_LOGO, REV_AI,
                    {static_cast<uint16_t>(13 + x * 5), static_cast<uint16_t>(19 + y * 5), 4, 4}, 0)) return false;
    }

    const int inner_w = int(component.pixels.w) - 25;
    for (unsigned row = 0; row < 2; ++row) {
        const bool available = view.has_data && (row == 0 ? view.data.has_five_hour : view.data.has_seven_day);
        const float use = row == 0 ? view.data.five_hour_used : view.data.seven_day_used;
        const int64_t reset_at = row == 0 ? view.data.five_hour_reset_at : view.data.seven_day_reset_at;
        const char *label = english ? (row == 0 ? "5H REM" : "7D REM") :
                                      (row == 0 ? "5 小时剩余" : "7 天剩余");
        const uint32_t label_field_id = row == 0 ? AI_FIVE_LABEL : AI_SEVEN_LABEL;
        const uint32_t field_id = row == 0 ? AI_FIVE : AI_SEVEN;
        const int baseline = 65 + int(row) * 50;
        char percent_number[8]{};
        if (available) {
            const float remaining = remaining_percent_of(use);
            if (remaining == std::floor(remaining))
                std::snprintf(percent_number, sizeof(percent_number), "%.0f", double(remaining));
            else std::snprintf(percent_number, sizeof(percent_number), "%.1f", double(remaining));
        }
        else std::strcpy(percent_number, "-");
        const int label_width = measure(*noto13, nullptr, label);
        const size_t number_chars = std::strlen(percent_number);
        const int number_width = static_cast<int>(number_chars) * 9;
        const int percent_sign_width = available ? measure(*clfn16, nullptr, "%") : 0;
        const int percent_width = number_width + (available ? COUNT_PERCENT_GAP + percent_sign_width : 0);
        // The percentage changes with usage snapshots, so it is an ordinary
        // field. Keep its start after the existing native pixel-font separator.
        const int label_x = 13;
        const int separator_width = english ? measure(pixel_font, nullptr, " · ") + 6 : measure(pixel_font, nullptr, "：");
        const int percent_x = label_x + label_width + separator_width;
        if (baseline < 0 || baseline >= int(component.pixels.h) ||
            percent_x + percent_width > int(component.pixels.w) ||
            !dashboard_canvas::draw_text(canvas, component, label_field_id, REV_AI,
                *noto13, nullptr, label, static_cast<int16_t>(label_x), static_cast<int16_t>(baseline), true)) return false;
        if (!draw_ai_separator(canvas, component, *noto13, pixel_font, english, row)) return false;
        if (protected_only) continue;
        if (!draw_clock_count(canvas, component, percent_number,
                field_id, REV_AI, percent_x, baseline)) return false;
        if (available && !dashboard_canvas::draw_text(canvas, component, field_id, REV_AI,
                *clfn16, nullptr, "%", static_cast<int16_t>(percent_x + number_width + COUNT_PERCENT_GAP),
                static_cast<int16_t>(baseline + 1))) return false;

        char reset[64]{};
        reset_label(reset_at, english, reset);
        int reset_width = reset_clock_width(reset, pixel_font);
        int reset_x = int(component.pixels.w) - 12 - reset_width;
        if (reset_x < percent_x + percent_width + 5) {
            compact_reset_label(reset_at, english, reset);
            reset_width = reset_clock_width(reset, pixel_font);
            reset_x = int(component.pixels.w) - 12 - reset_width;
        }
        // Keep a tight reset caption from suppressing the whole live AI row
        // (for example, when 100% needs one more digit than 99%).
        if (reset_x >= percent_x + percent_width + 5 &&
            !draw_reset_mixed(canvas, component, pixel_font, reset,
                row == 0 ? AI_RESET_FIVE : AI_RESET_SEVEN,
                int(component.pixels.w) - 12, baseline)) return false;
        if (!draw_bar(canvas, component, field_id, REV_AI, 13, baseline + 7,
                      inner_w, available ? remaining_percent_of(use) : 0)) return false;
    }
    return true;
}
} // namespace

bool render_static_core(dashboard_canvas::Canvas &canvas,
                        const dashboard_field_index::Component *components, size_t component_count,
                        const AiUsageView *ai, size_t ai_count, const dashboard_fonts::Catalog &fonts) {
    if ((component_count && !components) || (ai_count && !ai)) return false;
    const auto *label_font = dashboard_fonts::find(fonts, "noto13");
    if (!label_font) return false;
    dashboard_h5_pixel_font::State state{};
    dashboard_fonts::FontView pixel_font{};
    if (!dashboard_h5_pixel_font::open(state, pixel_font, canvas.h5_pixel_font, canvas.h5_pixel_font_bytes,
            canvas.mono_overlay, canvas.mono_overlay_bytes)) return false;
    for (size_t i = 0; i < component_count; ++i) {
        if (std::strcmp(components[i].kind, "ai_usage")) continue;
        const AiUsageView *match = nullptr;
        for (size_t a = 0; a < ai_count; ++a)
            if (dashboard_layout::stable_instance_key(ai[a].id) == components[i].instance_key) {
                if (match) return false;
                match = &ai[a];
            }
        if (!match) return false;
        const bool english = match->language == Language::English;
        for (unsigned row = 0; row < 2; ++row)
            if (!draw_ai_separator(canvas, components[i], *label_font, pixel_font, english, row)) return false;
    }
    return true;
}

bool render_ai_active(dashboard_canvas::Canvas &canvas, const dashboard_field_index::Component &component,
                      const AiUsageView *ai, size_t ai_count,
                      const dashboard_fonts::Catalog &fonts, bool protected_gray_only) {
    if (ai_count && !ai) return false;
    const AiUsageView *match=nullptr;
    for (size_t a=0;a<ai_count;++a) if (dashboard_layout::stable_instance_key(ai[a].id)==component.instance_key) {
        if (match) { ESP_LOGE(TAG,"code=AI_SNAPSHOT_DUPLICATE instance=%llu",static_cast<unsigned long long>(component.instance_key)); return false; }
        match=&ai[a];
    }
    if (!match) { ESP_LOGE(TAG,"code=AI_SNAPSHOT_MISSING instance=%llu",static_cast<unsigned long long>(component.instance_key)); return false; }
    if (!draw_ai(canvas,component,*match,fonts,protected_gray_only)) {
        ESP_LOGE(TAG,"code=AI_RENDER_FAILED instance=%llu",static_cast<unsigned long long>(component.instance_key)); return false;
    }
    return true;
}

} // namespace dashboard_status_renderer
