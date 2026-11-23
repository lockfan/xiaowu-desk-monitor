#include "dashboard_printer_renderer.hpp"

#include "dashboard_layout_schema.hpp"
#include "dashboard_raster.hpp"
#include "dashboard_h5_pixel_font.hpp"
#include "dashboard_bambu_progress.hpp"
#include "dashboard_bambu_logo.hpp"
#include <algorithm>
#include <cstdio>
#include <cstring>

namespace dashboard_printer_renderer {
namespace {
constexpr uint32_t FIELD_TITLE = 0x50525454; // PRTT
constexpr uint32_t FIELD_LOGO = 0x5052544F; // PRTO
constexpr uint32_t FIELD_STATUS = 0x50525453; // PRTS
constexpr uint32_t FIELD_MODEL = 0x5052544D; // PRTM
constexpr uint32_t FIELD_PROGRESS = 0x50525450; // PRTP
constexpr uint32_t FIELD_REMAINING = 0x50525452; // PRTR
constexpr uint32_t FIELD_LAYER = 0x5052544C; // PRTL
constexpr uint32_t FIELD_BED = 0x50525442; // PRTB
constexpr uint32_t FIELD_LAST = 0x50525445; // PRTE
constexpr uint32_t REV_NATIVE = 0x010C1901U;
constexpr uint32_t REV_PROGRESS = 0x010C1902U;
constexpr uint32_t REV_STATUS = 0x010C1903U;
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

struct PixelContext { dashboard_canvas::Canvas *canvas; bool ok = true; };
void put_detail_pixel(void *opaque, int16_t x, int16_t y, uint8_t level) {
    auto *context = static_cast<PixelContext *>(opaque);
    if (!context || !context->canvas || level > 3 || x < 0 || y < 0 ||
        x >= dashboard_raster::width || y >= dashboard_raster::height) {
        if (context) context->ok = false;
        return;
    }
    context->ok = dashboard_raster::fill_gray2(context->canvas->gray2,
        context->canvas->gray2_bytes, uint16_t(x), uint16_t(y), 1, 1, level);
    if (context->ok && level == 0 && context->canvas->u8g2_ready)
        u8g2_DrawPixel(&context->canvas->u8g2, uint16_t(x), uint16_t(y));
}

bool is_digit(char c) { return c >= '0' && c <= '9'; }
bool contains_cjk(const char *text) {
    for (const auto *p = reinterpret_cast<const uint8_t *>(text); *p; ++p)
        if (*p >= 0xE4 && *p <= 0xEF) return true;
    return false;
}

int native_number_width(const char *text) {
    const size_t length = std::strlen(text);
    if (!length || length > 32) return -1;
    return int(length) * 8 + (int(length) - 1);
}

int mixed_detail_width(const dashboard_fonts::FontView &font, const char *text, bool english_last = false) {
    int width = 0;
    bool previous_numeric = false;
    bool previous_cjk = false;
    for (size_t start = 0, length = std::strlen(text); start < length;) {
        const bool numeric = is_digit(text[start]);
        size_t end = start + 1;
        while (end < length && is_digit(text[end]) == numeric) ++end;
        char run[32]{};
        const size_t run_length = end - start;
        if (run_length >= sizeof(run)) return -1;
        std::memcpy(run, text + start, run_length);
        const bool cjk = !numeric && contains_cjk(run);
        if (width && previous_numeric != numeric)
            width += (previous_cjk || cjk) ? 3 : english_last ? 2 : 1;
        const auto sink = [](void *, int16_t, int16_t, uint8_t) {};
        const int run_width = numeric ? native_number_width(run)
            : dashboard_fonts::draw_utf8(font, nullptr, run, 0, font.nominal, sink, nullptr);
        if (run_width < 0) return -1;
        width += run_width;
        previous_numeric = numeric;
        previous_cjk = cjk;
        start = end;
    }
    return width;
}

bool draw_detail_row(dashboard_canvas::Canvas &canvas,
                     const dashboard_field_index::Component &component,
                     uint32_t field_id, const dashboard_fonts::FontView &font,
                     const char *label, const char *value, int label_x,
                     int value_right, int baseline, bool english_last = false) {
    if (!canvas.u8g2_ready || !label || !value) return false;
    const auto sink = [](void *, int16_t, int16_t, uint8_t) {};
    const int label_width = dashboard_fonts::draw_utf8(font, nullptr, label, 0,
        font.nominal, sink, nullptr);
    const int value_width = mixed_detail_width(font, value, english_last);
    const int value_x = value_right - value_width;
    if (label_width <= 0 || value_width < 0 ||
        value_x < label_x + label_width + 3 || value_x < 0 ||
        value_right > component.pixels.w) return false;

    PixelContext context{&canvas};
    dashboard_fonts::Bounds ink{};
    dashboard_fonts::draw_utf8(font, nullptr, label,
        int16_t(component.pixels.x + label_x), int16_t(component.pixels.y + baseline),
        put_detail_pixel, &context, &ink);
    if (!context.ok || !ink.valid) return false;
    int top = ink.y - int(component.pixels.y);
    int bottom = top + ink.h;

    int x = value_x;
    bool previous_numeric = false;
    bool previous_cjk = false;
    for (size_t start = 0, length = std::strlen(value); start < length;) {
        const bool numeric = is_digit(value[start]);
        size_t end = start + 1;
        while (end < length && is_digit(value[end]) == numeric) ++end;
        char run[32]{};
        const size_t run_length = end - start;
        if (run_length >= sizeof(run)) return false;
        std::memcpy(run, value + start, run_length);
        const bool cjk = !numeric && contains_cjk(run);
        if (x != value_x && previous_numeric != numeric)
            x += (previous_cjk || cjk) ? 3 : english_last ? 2 : 1;
        if (numeric) {
            bool next_cjk = false;
            if (end < length) {
                size_t next_end = end + 1;
                while (next_end < length && !is_digit(value[next_end])) ++next_end;
                char next_run[32]{};
                const size_t next_length = next_end - end;
                if (next_length < sizeof(next_run)) {
                    std::memcpy(next_run, value + end, next_length);
                    next_cjk = contains_cjk(next_run);
                }
            }
            const int top_digit = baseline - 12 + ((previous_cjk || next_cjk) ? 1 : 0);
            for (size_t i = 0; i < run_length; ++i) {
                const auto &pattern = native_digits[run[i] - '0'];
                const int digit_x = x + int(i) * 9;
                for (int row = 0; row < 12; ++row) for (int col = 0; col < 8; ++col) {
                    if (!(pattern[row] & (0x80U >> col))) continue;
                    const int px = int(component.pixels.x) + digit_x + col;
                    const int py = int(component.pixels.y) + top_digit + row;
                    put_detail_pixel(&context, int16_t(px), int16_t(py), 0);
                    if (!context.ok) return false;
                }
            }
            top = std::min(top, top_digit);
            bottom = std::max(bottom, top_digit + 12);
            x += native_number_width(run);
        } else {
            const int text_baseline = baseline - ((cjk && previous_numeric) ? 1 : 0);
            dashboard_fonts::Bounds run_ink{};
            dashboard_fonts::draw_utf8(font, nullptr, run,
                int16_t(component.pixels.x + x), int16_t(component.pixels.y + text_baseline),
                put_detail_pixel, &context, &run_ink);
            if (!context.ok || !run_ink.valid) return false;
            top = std::min(top, run_ink.y - int(component.pixels.y));
            bottom = std::max(bottom, run_ink.y + int(run_ink.h) - int(component.pixels.y));
            const int run_width = dashboard_fonts::draw_utf8(font, nullptr, run, 0,
                font.nominal, sink, nullptr);
            if (run_width <= 0) return false;
            x += run_width;
        }
        previous_numeric = numeric;
        previous_cjk = cjk;
        start = end;
    }
    if (bottom <= top || x > value_right) return false;
    return dashboard_canvas::add_field_region(canvas, component, field_id, REV_NATIVE,
        {uint16_t(label_x), uint16_t(top), uint16_t(value_right - label_x), uint16_t(bottom - top)});
}

bool draw_bar(dashboard_canvas::Canvas &canvas,
              const dashboard_field_index::Component &component, uint8_t percent,
              bool filled) {
    if (percent > 100 || component.pixels.w < 32 || component.pixels.h < 145) return false;
    const uint16_t x = 12;
    const uint16_t y = static_cast<uint16_t>(component.pixels.h - 30);
    const uint16_t w = component.pixels.h == 160 && component.pixels.w <= 267 ? 242 : uint16_t(component.pixels.w - 24), h = 12;
    const uint16_t sx = uint16_t(component.pixels.x + x), sy = uint16_t(component.pixels.y + y);
    if (!dashboard_raster::fill_gray2(canvas.gray2, canvas.gray2_bytes, sx, sy, w, h, 3)) return false;
    if (!filled) {
        for (uint16_t dx = 0; dx < w; ++dx) if (dx % 10 < 6) {
            if (!dashboard_raster::fill_gray2(canvas.gray2, canvas.gray2_bytes, uint16_t(sx + dx), sy, 1, 2, 0) ||
                !dashboard_raster::fill_gray2(canvas.gray2, canvas.gray2_bytes, uint16_t(sx + dx), uint16_t(sy + h - 2), 1, 2, 0)) return false;
        }
        if (!dashboard_raster::fill_gray2(canvas.gray2, canvas.gray2_bytes, sx, sy, 2, h, 0) ||
            !dashboard_raster::fill_gray2(canvas.gray2, canvas.gray2_bytes, uint16_t(sx + w - 2), sy, 2, h, 0)) return false;
    } else if (
        !dashboard_raster::fill_gray2(canvas.gray2, canvas.gray2_bytes, sx, sy, w, 2, 0) ||
        !dashboard_raster::fill_gray2(canvas.gray2, canvas.gray2_bytes, sx, uint16_t(sy + h - 2), w, 2, 0) ||
        !dashboard_raster::fill_gray2(canvas.gray2, canvas.gray2_bytes, sx, sy, 2, h, 0) ||
        !dashboard_raster::fill_gray2(canvas.gray2, canvas.gray2_bytes, uint16_t(sx + w - 2), sy, 2, h, 0)) return false;
    if (filled) {
        const unsigned fill_width = (unsigned(w - 4) * percent + 50U) / 100U;
        if (fill_width && !dashboard_raster::fill_gray2(canvas.gray2, canvas.gray2_bytes,
            uint16_t(sx + 2), uint16_t(sy + 2), static_cast<uint16_t>(fill_width),
            uint16_t(h - 4), 0)) return false;
    }
    return dashboard_canvas::add_field_region(canvas, component, FIELD_PROGRESS,
        REV_PROGRESS, {x, y, w, h});
}

bool draw_h5_progress(dashboard_canvas::Canvas &canvas,
                      const dashboard_field_index::Component &component,
                      const PrinterView &printer, bool display_running) {
    constexpr size_t progress_bytes = dashboard_bambu_progress::width * dashboard_bambu_progress::height / 8;
    if (!canvas.mono_overlay || canvas.mono_overlay_bytes < progress_bytes) return false;
    const unsigned state = !printer.state_known ? 102 : !display_running ? (printer.english ? 100 : 101) :
                           !printer.metrics_known ? 103 : std::min<unsigned>(printer.percent, 99);
    if (state >= dashboard_bambu_progress::states) return false;
    const auto span = dashboard_bambu_progress::spans[(component.pixels.w == 267 ? dashboard_bambu_progress::states : 0) + state];
    if (span.offset > sizeof(dashboard_bambu_progress::bytes) ||
        span.length > sizeof(dashboard_bambu_progress::bytes) - span.offset ||
        !dashboard_h5_pixel_font::unpack(dashboard_bambu_progress::bytes + span.offset, span.length,
                                       canvas.mono_overlay, progress_bytes)) return false;
    int left = dashboard_bambu_progress::width, top = dashboard_bambu_progress::height, right = 0, bottom = 0;
    for (int y = 0; y < dashboard_bambu_progress::height; ++y) for (int x = 0; x < dashboard_bambu_progress::width; ++x) {
        const unsigned bit = unsigned(y * dashboard_bambu_progress::width + x);
        if (canvas.mono_overlay[bit >> 3] & (0x80U >> (bit & 7U))) {
            if (!dashboard_raster::fill_gray2(canvas.gray2, canvas.gray2_bytes,
                uint16_t(component.pixels.x + dashboard_bambu_progress::x + x),
                uint16_t(component.pixels.y + dashboard_bambu_progress::y + y), 1, 1, 0)) return false;
            left = std::min(left,x); top = std::min(top,y); right = std::max(right,x+1); bottom = std::max(bottom,y+1);
        }
    }
    if (right <= left || bottom <= top) return false;
    return dashboard_canvas::add_field_region(canvas, component, FIELD_PROGRESS, REV_PROGRESS,
        {uint16_t(dashboard_bambu_progress::x + left), uint16_t(dashboard_bambu_progress::y + top),
         uint16_t(right-left), uint16_t(bottom-top)});
}

void format_remaining(uint16_t minutes, bool english, char output[24]) {
    const unsigned hours = minutes / 60U;
    const unsigned remainder = minutes % 60U;
    if (hours && remainder) std::snprintf(output, 24, english ? "%uh %um" : "%u时%u分", hours, remainder);
    else if (hours) std::snprintf(output, 24, english ? "%uh" : "%u时", hours);
    else std::snprintf(output, 24, english ? "%um" : "%u分", remainder);
}

void format_last(const PrinterView &p, char output[24]) {
    if (!p.last_terminal_event_known) { std::strcpy(output, "—"); return; }
    const uint32_t age = p.last_terminal_event_age_seconds;
    if (age < 3600U) std::snprintf(output, 24, p.english ? "%um ago" : "%u分钟前", unsigned((age / 60U) ? age / 60U : 1U));
    else if (age < 86400U) std::snprintf(output, 24, p.english ? "%uh ago" : "%u小时前", unsigned(age / 3600U));
    else {
        const unsigned days = age / 86400U;
        if (days <= 30U) std::snprintf(output, 24, p.english ? "%ud ago" : "%u天前", days);
        else if (days < 365U) {
            const unsigned months = std::min(11U, days / 30U);
            std::snprintf(output, 24, p.english ? "%umo ago" : "%u个月前", months);
        } else std::snprintf(output, 24, p.english ? "1 year ago" : "1年前");
    }
}
} // namespace

bool render(dashboard_canvas::Canvas &canvas,
            const dashboard_field_index::Component &component,
            const PrinterView &printer, const dashboard_fonts::Catalog &fonts,
            bool draw_gray_title, bool draw_regular_fields) {
    const auto *clfn24 = dashboard_fonts::find(fonts, "clfn24");
    const auto *status_font = dashboard_fonts::find(fonts, "clfn16-bold");
    const auto *n48 = dashboard_fonts::find(fonts, "n48");
    const auto *noto16 = dashboard_fonts::find(fonts, "noto16");
    const auto *noto11 = dashboard_fonts::find(fonts, "noto11");
    if (!clfn24 || !status_font || !n48 || !noto16 || !noto11 ||
        component.pixels.w < 200 || component.pixels.h < 145) return false;
    const int width = component.pixels.w;
    const bool display_running = printer.running && !(printer.metrics_known && printer.percent >= 100);
    const char *title = printer.english ? "PRINTER:" : "打印机：";
    const char *status = !printer.state_known ? (printer.english ? "UNKNOWN" : "未知") :
        display_running ? (printer.english ? "RUNNING" : "运行中") :
                          (printer.english ? "IDLE" : "空闲");
    const char *model = printer.name;
    const int title_x = 47;
    const auto sink = [](void *, int16_t, int16_t, uint8_t) {};
    dashboard_fonts::Bounds title_ink{}, status_ink{};
    dashboard_fonts::draw_utf8(*noto16, nullptr, title, 0, 0, sink, nullptr, &title_ink);
    dashboard_fonts::draw_utf8(*status_font, nullptr, status, 0, 0, sink, nullptr, &status_ink);
    if (!title_ink.valid || !status_ink.valid) return false;
    const int status_x = title_x + title_ink.x + title_ink.w + 8 - status_ink.x;
    const int status_baseline = 34 + (2 * int(title_ink.y) + int(title_ink.h)
        - 2 * int(status_ink.y) - int(status_ink.h)) / 2;
    if (draw_gray_title && !dashboard_canvas::draw_text(canvas, component,
            FIELD_TITLE, REV_NATIVE, *noto16, nullptr, title,
            static_cast<int16_t>(title_x), 34, true)) return false;
    if (draw_gray_title && !dashboard_canvas::draw_text_fit(canvas, component,
            FIELD_MODEL, REV_NATIVE, *noto11, model, static_cast<int16_t>(title_x), 48,
            static_cast<uint16_t>(width - title_x - 8), true)) return false;
    if (!draw_regular_fields) return true;

    // Bambu's four-part mark, at the same 1x2-card location as the H5 SVG.
    const unsigned ox=component.pixels.x, oy=component.pixels.y;
    if ((component.pixels.w == 266 || component.pixels.w == 267) && component.pixels.h == 160) {
        const auto &logo = dashboard_bambu_logo::masks[component.pixels.w == 267];
        for (int y=0; y<dashboard_bambu_logo::height; ++y) for (int x=0; x<dashboard_bambu_logo::width; ++x) {
            const unsigned bit = unsigned(y * dashboard_bambu_logo::width + x);
            if (logo[bit >> 3] & (0x80U >> (bit & 7U)))
                u8g2_DrawPixel(&canvas.u8g2, ox + dashboard_bambu_logo::x + x, oy + dashboard_bambu_logo::y + y);
        }
        if (!dashboard_canvas::add_field_region(canvas, component, FIELD_LOGO, REV_NATIVE,
                {dashboard_bambu_logo::x,dashboard_bambu_logo::y,dashboard_bambu_logo::width,dashboard_bambu_logo::height})) return false;
    } else {
        for (unsigned dx=0;dx<9;++dx) {
            const unsigned slope=(dx*4U+4U)/8U;
            u8g2_DrawVLine(&canvas.u8g2,ox+12+dx,oy+9,16U-slope);
            u8g2_DrawVLine(&canvas.u8g2,ox+12+dx,oy+26U-slope,9U+slope);
            u8g2_DrawVLine(&canvas.u8g2,ox+22+dx,oy+9,9U+slope);
            u8g2_DrawVLine(&canvas.u8g2,ox+22+dx,oy+19U+slope,16U-slope);
        }
        if (!dashboard_canvas::add_field_region(canvas, component, FIELD_LOGO, REV_NATIVE, {12,9,20,26})) return false;
    }

    const int vertical_shift = int(component.pixels.h) - 160;
    const bool has_progress = printer.state_known && display_running && printer.metrics_known;
    const char *main_text = has_progress ? "" :
        !printer.state_known ? (printer.english ? "UNKNOWN" : "未知") : (printer.english ? "READY" : "就绪");
    if (!dashboard_canvas::draw_text(canvas, component, FIELD_STATUS, REV_STATUS,
            *status_font, nullptr, status, static_cast<int16_t>(status_x),
            static_cast<int16_t>(status_baseline), false, false, printer.english ? 2 : 0)) return false;
    if (!draw_gray_title && !dashboard_canvas::draw_text_fit(canvas, component,
            FIELD_MODEL, REV_NATIVE, *noto11, model, static_cast<int16_t>(title_x), 48,
            static_cast<uint16_t>(width - title_x - 8), true)) return false;

    char percent_text[8]{};
    if (has_progress) std::snprintf(percent_text, sizeof(percent_text), "%u%%", printer.percent);
    if ((component.pixels.w == 266 || component.pixels.w == 267) && component.pixels.h == 160) {
        if (!draw_h5_progress(canvas, component, printer, display_running)) return false;
    } else if (has_progress) {
        if (!dashboard_canvas::draw_text(canvas, component, FIELD_PROGRESS, REV_PROGRESS,
                *n48, nullptr, percent_text, 12,
                static_cast<int16_t>(111 + vertical_shift))) return false;
    } else if (!dashboard_canvas::draw_text(canvas, component, FIELD_PROGRESS, REV_PROGRESS,
                *clfn24, nullptr, main_text, 12,
                static_cast<int16_t>(111 + vertical_shift))) return false;

    dashboard_h5_pixel_font::State details_state{};
    dashboard_fonts::FontView details_font{};
    if (!dashboard_h5_pixel_font::open(details_state, details_font, canvas.h5_pixel_font, canvas.h5_pixel_font_bytes,
            canvas.mono_overlay, canvas.mono_overlay_bytes)) return false;

    const int detail_x = (width * 470 + 400) / 800;
    const int value_right = width - 12;
    // Keep the established 1x2 layout at its current 160px height. If the
    // component changes height in the live grid, move the lower content and
    // bar with its bounds instead of leaving indexed fields behind.
    const char *label1 = printer.english ? "Rem" : "余";
    const char *label2 = printer.english ? "Layer" : "层";
    const char *label3 = printer.english ? "Bed" : "热床";
    char value1[24]{}, value2[16]{}, value3[16]{};
    bool show_last = !printer.state_known || !display_running;
    if (show_last) {
        label1 = printer.english ? "Last:" : "上次：";
        format_last(printer, value1);
        value2[0] = '\0';
    } else if (printer.metrics_known) {
        format_remaining(printer.remaining_minutes, printer.english, value1);
        std::snprintf(value2, sizeof(value2), "%u/%u", printer.current_layer, printer.total_layers);
    } else {
        std::strcpy(value1, "—"); std::strcpy(value2, "—/—");
    }
    if (printer.bed_temperature_known) {
        const unsigned rounded = (unsigned(printer.bed_temperature_deci_c) + 5U) / 10U;
        std::snprintf(value3, sizeof(value3), "%u", rounded);
    } else std::strcpy(value3, "—");

    const auto draw_pair = [&](uint32_t id, const char *label, const char *value, int baseline) {
        return draw_detail_row(canvas, component, id, details_font, label, value,
            detail_x, value_right, baseline, printer.english && id == FIELD_REMAINING);
    };
    if (show_last) {
        if (!draw_pair(FIELD_REMAINING, label1, value1, 82 + vertical_shift)) return false;
    } else if (!draw_pair(FIELD_REMAINING, label1, value1, 82 + vertical_shift) ||
               !draw_pair(FIELD_LAYER, label2, value2, 102 + vertical_shift)) return false;
    const int bed_baseline = (show_last ? 102 : 122) + vertical_shift;
    const char *bed_unit = printer.bed_temperature_known ? "°C" : "";
    char bed_value[24]{};
    std::snprintf(bed_value, sizeof(bed_value), "%s%s", value3, bed_unit);
    if (!draw_pair(FIELD_BED, label3, bed_value, bed_baseline)) return false;
    if (!draw_bar(canvas, component, printer.percent, has_progress)) return false;
    return true;
}

bool render_active(dashboard_canvas::Canvas &canvas,
                   const dashboard_field_index::Component *components,
                   size_t component_count, const PrinterView *printers,
                   size_t printer_count, const dashboard_fonts::Catalog &fonts,
                   bool draw_gray_titles, bool draw_regular_fields) {
    if ((component_count && !components) || (printer_count && !printers)) return false;
    size_t active_count = 0;
    for (size_t i = 0; i < component_count; ++i)
        active_count += std::strcmp(components[i].kind, "bambu") == 0 ? 1U : 0U;
    if (active_count > 9) return false;
    size_t rendered = 0;
    for (size_t i = 0; i < component_count; ++i) {
        if (std::strcmp(components[i].kind, "bambu") != 0) continue;
        const PrinterView *match = nullptr;
        for (size_t p = 0; p < printer_count; ++p)
            if (dashboard_layout::stable_instance_key(printers[p].id) == components[i].instance_key) {
                if (match) return false;
                match = &printers[p];
            }
        if (!match || !render(canvas, components[i], *match, fonts,
                              draw_gray_titles, draw_regular_fields)) return false;
        ++rendered;
    }
    return rendered == active_count;
}
} // namespace dashboard_printer_renderer
