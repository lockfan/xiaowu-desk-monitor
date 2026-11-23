#include "dashboard_gmail_renderer.hpp"
#include "dashboard_layout_schema.hpp"
#include "dashboard_raster.hpp"
#include "dashboard_gmail_icon.hpp"
#include <algorithm>
#include <cstdio>
#include <cstring>
#ifdef ESP_PLATFORM
#include "esp_log.h"
#else
#define ESP_LOGE(tag, format, ...) std::fprintf(stderr, "%s: " format "\n", tag, ##__VA_ARGS__)
#endif

namespace dashboard_gmail_renderer {
namespace {
constexpr char TAG[] = "dashboard-gmail";
constexpr uint32_t REV_GMAIL = 0x474D0005U;
constexpr uint32_t GMAIL_ICON = 0x474D4943U;
constexpr uint32_t GMAIL_LABEL = 0x474D4C42U;
constexpr uint32_t GMAIL_VALUE = 0x474D564CU;
constexpr int LABEL_LETTER_TRACKING = -1;
int measure(const dashboard_fonts::FontView &font,
            const dashboard_fonts::FontView *fallback, const char *text) {
    const auto sink = [](void *, int16_t, int16_t, uint8_t) {};
    return dashboard_fonts::draw_utf8(font, fallback, text, 0, font.nominal, sink, nullptr);
}

int tracked_label_width(const dashboard_fonts::FontView &font, const char *text) {
    int width = measure(font, nullptr, text);
    const auto *p = reinterpret_cast<const unsigned char *>(text);
    while (*p) {
        if (((*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z')) &&
            ((p[1] >= 'A' && p[1] <= 'Z') || (p[1] >= 'a' && p[1] <= 'z'))) {
            width += LABEL_LETTER_TRACKING;
        }
        ++p;
    }
    return width;
}

bool draw_gmail(dashboard_canvas::Canvas &canvas,
                const dashboard_field_index::Component &component,
                const GmailView &view, const dashboard_fonts::Catalog &fonts,
                bool protected_only) {
    const auto *noto20b = dashboard_fonts::find(fonts, "noto20b");
    const auto *aldrich80 = dashboard_fonts::find(fonts, "aldrich80");
    if (!noto20b || !aldrich80 || component.pixels.w < 130 || component.pixels.h < 36)
        return false;
    const char *label = "Unread Inbox:";
    const int label_x = 50;
    const int baseline = 49;
    const int label_width = tracked_label_width(*noto20b, label);
    if (label_width + label_x > int(component.pixels.w) - 24 ||
        !dashboard_canvas::draw_text(canvas, component, GMAIL_LABEL, REV_GMAIL,
            *noto20b, nullptr, label, static_cast<int16_t>(label_x),
            static_cast<int16_t>(baseline), true, false, LABEL_LETTER_TRACKING)) return false;
    if (protected_only) return true;

    // The icon is ordinary MONO1 content. Keep the value field independent so
    // a count update never clears the protected label or envelope.
    if ((component.pixels.w != 266 && component.pixels.w != 267) || component.pixels.h != 80) return false;
    const auto &icon = dashboard_gmail_icon::masks[component.pixels.w == 267];
    for (int y = 0; y < dashboard_gmail_icon::height; ++y) for (int x = 0; x < dashboard_gmail_icon::width; ++x) {
        const unsigned bit = unsigned(y * dashboard_gmail_icon::width + x);
        if ((icon[bit >> 3] & (0x80U >> (bit & 7U))) &&
            !dashboard_raster::fill_gray2(canvas.gray2, canvas.gray2_bytes,
                uint16_t(component.pixels.x + dashboard_gmail_icon::x + x),
                uint16_t(component.pixels.y + dashboard_gmail_icon::y + y), 1, 1, 0)) return false;
    }
    if (!dashboard_canvas::add_field_region(canvas, component, GMAIL_ICON, REV_GMAIL,
            {dashboard_gmail_icon::x, dashboard_gmail_icon::y,
             dashboard_gmail_icon::width, dashboard_gmail_icon::height})) return false;
    char value[12]{};
    if (!view.valid) std::strcpy(value, "--");
    else std::snprintf(value, sizeof(value), "%u", unsigned(view.unread_count));
    constexpr int LABEL_TO_COUNT_GAP = 10;
    const int value_x = label_x + label_width + LABEL_TO_COUNT_GAP;
    if (value_x >= int(component.pixels.w)) return false;
    return dashboard_canvas::draw_scaled_number(canvas, component, GMAIL_VALUE, REV_GMAIL,
        *aldrich80, value, static_cast<int16_t>(value_x), static_cast<int16_t>(baseline),
        22, 3, static_cast<uint16_t>(component.pixels.w - value_x), false, false, true);
}

} // namespace
bool render_one(dashboard_canvas::Canvas &canvas, const dashboard_field_index::Component &component,
                const GmailView &view, const dashboard_fonts::Catalog &fonts, bool protected_only) {
    return draw_gmail(canvas, component, view, fonts, protected_only);
}
bool render_active(dashboard_canvas::Canvas &canvas, const dashboard_field_index::Component &component,
                   const GmailView *views, size_t count,
                   const dashboard_fonts::Catalog &fonts, bool protected_only) {
    if (count && !views) return false;
    const GmailView *match=nullptr;
    for (size_t i=0;i<count;++i) if (dashboard_layout::stable_instance_key(views[i].id)==component.instance_key) {
        if (match) { ESP_LOGE(TAG,"code=GMAIL_SNAPSHOT_DUPLICATE instance=%llu",static_cast<unsigned long long>(component.instance_key)); return false; }
        match=&views[i];
    }
    if (!match) { ESP_LOGE(TAG,"code=GMAIL_SNAPSHOT_MISSING instance=%llu",static_cast<unsigned long long>(component.instance_key)); return false; }
    if (!render_one(canvas,component,*match,fonts,protected_only)) {
        ESP_LOGE(TAG,"code=GMAIL_RENDER_FAILED instance=%llu",static_cast<unsigned long long>(component.instance_key)); return false;
    }
    return true;
}
} // namespace dashboard_gmail_renderer
