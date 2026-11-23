#include "dashboard_scene_renderer.hpp"

#include "dashboard_canvas.hpp"
#include "dashboard_field_index.hpp"
#include "dashboard_raster.hpp"
#include "dashboard_dividers.hpp"
#include "dashboard_data_readiness.hpp"
#include "dashboard_gmail_renderer.hpp"
#ifdef ESP_PLATFORM
#include "esp_log.h"
#else
#include <cstdio>
#define ESP_LOGE(tag, format, ...) std::fprintf(stderr, "%s: " format "\n", tag, ##__VA_ARGS__)
#endif
#include <cstring>

namespace dashboard_scene_renderer {
namespace {
constexpr char TAG[] = "dashboard-render";
constexpr uint32_t FIELD_LEGACY_NOTE = 0x4E4F5445U; // NOTE
constexpr uint32_t REV_LEGACY_NOTE = 0x4E4F0101U;
bool is_supported(const char *kind) {
    return std::strcmp(kind, "daily_quote") == 0 || std::strcmp(kind, "clock") == 0 ||
           std::strcmp(kind, "countdown_anniversary") == 0 || std::strcmp(kind, "bambu") == 0 ||
           std::strcmp(kind, "gmail_unread") == 0 || std::strcmp(kind, "ai_usage") == 0 ||
           std::strcmp(kind, "weather") == 0 || std::strcmp(kind, "agenda_today") == 0 ||
           std::strcmp(kind, "calendar") == 0 || std::strcmp(kind, "lunar_almanac") == 0 ||
           std::strcmp(kind, "note") == 0;
}

bool render_legacy_note(dashboard_canvas::Canvas &canvas,
                        const dashboard_field_index::Component &component,
                        const dashboard_fonts::Catalog &fonts) {
    const auto *primary = dashboard_fonts::find(fonts, "ark12");
    const auto *fallback = dashboard_fonts::find(fonts, "fusion12");
    if (!primary || !fallback || component.pixels.w < 128 || component.pixels.h < 48) return false;
    // Match the H5 legacy preview. This is a static compatibility message;
    // old note content has no device data schema or active source anymore.
    return dashboard_canvas::draw_text(canvas, component, FIELD_LEGACY_NOTE,
               REV_LEGACY_NOTE, *primary, fallback, "旧版备忘", 8, 25) &&
           dashboard_canvas::draw_text(canvas, component, FIELD_LEGACY_NOTE,
               REV_LEGACY_NOTE, *primary, fallback, "请替换为预设组件", 8, 45);
}

bool paint_dividers(dashboard_canvas::Canvas &canvas, const dashboard_layout::Snapshot &layout) {
    const auto plan=dashboard_dividers::build(layout);
    if(!plan.valid) return false;
    dashboard_field_index::Component owner{};
    owner.instance_key=0xD17D000000000001ULL;
    owner.layout_revision=layout.revision;
    owner.grid={0,0,3,6}; owner.pixels={0,0,800,480};
    for(size_t i=0;i<plan.count;++i) {
        const auto &s=plan.segments[i]; const bool vertical=s.x1==s.x2;
        const unsigned length=vertical?s.y2-s.y1:s.x2-s.x1;
        const display_diff::Rect bounds{uint16_t(s.x1-(vertical?1:0)),
            uint16_t(s.y1-(vertical?0:1)),uint16_t(vertical?2:length),uint16_t(vertical?length:2)};
        const uint32_t field=0xD0000000U|uint32_t(i+1);
        for(unsigned p=0;p<length;++p) {
            const uint8_t level=dashboard_dividers::level(p,length);
            if(!dashboard_raster::fill_gray2(canvas.gray2,canvas.gray2_bytes,
                uint16_t(bounds.x+(vertical?0:p)),uint16_t(bounds.y+(vertical?p:0)),
                vertical?2:1,vertical?1:2,level)) return false;
        }
        if(!dashboard_canvas::add_field_region(canvas,owner,field,0xD17D0003U,bounds) ||
           !dashboard_canvas::protect_region(canvas,bounds)) return false;
    }
    return true;
}

const char *render_status_components(dashboard_canvas::Canvas &canvas,
        const dashboard_field_index::Component *components, size_t count,
        const Views &views, const dashboard_fonts::Catalog &fonts, bool protected_only) {
    for (size_t i=0;i<count;++i) {
        const auto &component=components[i];
        if (!std::strcmp(component.kind,"gmail_unread") &&
            !dashboard_gmail_renderer::render_active(canvas,component,views.gmail,views.gmail_count,fonts,protected_only))
            return "gmail_unread";
        if (!std::strcmp(component.kind,"ai_usage") &&
            !dashboard_status_renderer::render_ai_active(canvas,component,views.ai_usage,views.ai_usage_count,fonts,protected_only))
            return "ai_usage";
    }
    return nullptr;
}

// Minute updates retain the last accepted pixels and field index for a single
// unavailable component. Other components remain independently renderable.
bool render_dynamic(dashboard_canvas::Canvas &canvas, const dashboard_layout::Snapshot &layout,
                    const Views &views, const dashboard_fonts::Catalog &fonts,
                    const dashboard_field_index::Component *components, size_t count) {
    if (!canvas.previous_mono || (canvas.previous_field_count && !canvas.previous_fields)) return false;
    bool deferred[dashboard_layout::max_instances]{};
    static constexpr const char *order[] = {"daily_quote", "clock", "countdown_anniversary", "bambu",
        "status", "agenda_today", "calendar", "lunar_almanac", "weather", "note"};
    for (const char *stage : order) for (size_t i = 0; i < count; ++i) {
        const auto &c = components[i];
        const bool status = !std::strcmp(stage, "status") &&
            (!std::strcmp(c.kind, "gmail_unread") || !std::strcmp(c.kind, "ai_usage"));
        if (!status && std::strcmp(stage, c.kind)) continue;
        const dashboard_layout::Item *item = nullptr;
        for (size_t n = 0; n < layout.count; ++n)
            if (layout.items[n].enabled && dashboard_layout::stable_instance_key(layout.items[n].id) == c.instance_key) {
                item = &layout.items[n]; break;
            }
        if (!item) return false;
        const size_t field_before = canvas.field_count, protected_before = canvas.protected_count;
        bool ready = dashboard_data_readiness::dynamic_item_ready(*item, views);
        bool ok = false;
        const char *weather_failure_stage = "not-started";
        if (ready) {
            if (!std::strcmp(c.kind, "daily_quote")) ok=dashboard_quote_renderer::render_active(canvas,&c,1,views.quotes,views.quote_count,fonts,false);
            else if (!std::strcmp(c.kind, "clock")) ok=dashboard_clock_renderer::render_active(canvas,&c,1,views.clocks,views.clock_count,fonts,true,true);
            else if (!std::strcmp(c.kind, "countdown_anniversary")) ok=dashboard_countdown_renderer::render_active(canvas,&c,1,views.countdowns,views.countdown_count,fonts,true,true);
            else if (!std::strcmp(c.kind, "bambu")) ok=dashboard_printer_renderer::render_active(canvas,&c,1,views.printers,views.printer_count,fonts,true,true);
            else if (!std::strcmp(c.kind, "gmail_unread")) ok=dashboard_gmail_renderer::render_active(canvas,c,views.gmail,views.gmail_count,fonts,false);
            else if (!std::strcmp(c.kind, "ai_usage")) ok=dashboard_status_renderer::render_ai_active(canvas,c,views.ai_usage,views.ai_usage_count,fonts,false);
            else if (!std::strcmp(c.kind, "agenda_today")) ok=dashboard_agenda_renderer::render_active(canvas,&c,1,views.agenda,views.agenda_count,fonts,false);
            else if (!std::strcmp(c.kind, "calendar")) ok=dashboard_calendar_renderer::render_active(canvas,&c,1,views.calendars,views.calendar_count,fonts,false);
            else if (!std::strcmp(c.kind, "lunar_almanac")) ok=dashboard_lunar_renderer::render_active(canvas,&c,1,views.lunar,views.lunar_count,fonts,false);
            else if (!std::strcmp(c.kind, "weather")) ok=dashboard_weather_renderer::render_active(canvas,&c,1,views.weather,views.weather_count,fonts,false,&weather_failure_stage);
            else if (!std::strcmp(c.kind, "note")) ok=render_legacy_note(canvas,c,fonts);
        }
        if (!ready || !ok) {
            canvas.field_count=field_before; canvas.protected_count=protected_before;
            deferred[i]=true;
            if (ready && !std::strcmp(c.kind, "weather"))
                ESP_LOGE(TAG, "code=RENDER_weather_FAILED stage=%s instance=%llu", weather_failure_stage,
                         static_cast<unsigned long long>(c.instance_key));
            else
                ESP_LOGE(TAG, "code=%s_%s_%s kind=%s instance=%llu", ready ? "RENDER" : "DATA", c.kind, ready ? "FAILED" : "NOT_READY", c.kind,
                         static_cast<unsigned long long>(c.instance_key));
        }
    }
    if (!canvas.mono_overlay || canvas.mono_overlay_bytes != dashboard_raster::mono1_bytes ||
        !msp_raster_export(&canvas.u8g2, canvas.mono_overlay, canvas.mono_overlay_bytes)) return false;
    for (size_t i=0;i<count;++i) if (deferred[i]) {
        const auto &c=components[i];
        if (!dashboard_raster::fill_gray2(canvas.gray2,canvas.gray2_bytes,c.pixels.x,c.pixels.y,c.pixels.w,c.pixels.h,3)) return false;
        for (unsigned y=c.pixels.y;y<unsigned(c.pixels.y)+c.pixels.h;++y)
            for (unsigned x=c.pixels.x;x<unsigned(c.pixels.x)+c.pixels.w;++x) {
                const size_t off=size_t(y)*(dashboard_raster::width/8)+x/8;
                const uint8_t mask=uint8_t(0x80U>>(x&7U));
                canvas.mono_overlay[off]=uint8_t((canvas.mono_overlay[off]&~mask)|(canvas.previous_mono[off]&mask));
            }
        for (size_t f=0;f<canvas.previous_field_count;++f) if (canvas.previous_fields[f].instance_id==c.instance_key) {
            if (canvas.field_count>=canvas.field_capacity) return false;
            canvas.fields[canvas.field_count++]=canvas.previous_fields[f];
        }
    }
    return true;
}
} // namespace

bool render(dashboard_canvas::Canvas &canvas, const dashboard_layout::Snapshot &layout,
            const Views &views, const dashboard_fonts::Catalog &fonts, Layer layer) {
    if (layer != Layer::ProtectedStatic && layer != Layer::Complete) {
        ESP_LOGE(TAG, "render stage=layer invalid=%u", unsigned(layer)); return false;
    }
    if (!dashboard_raster::begin_gray2(canvas.gray2, canvas.gray2_bytes)) {
        ESP_LOGE(TAG, "render stage=begin-gray2 bytes=%u", unsigned(canvas.gray2_bytes)); return false;
    }
    if (!dashboard_canvas::begin_frame(canvas)) {
        ESP_LOGE(TAG, "render stage=begin-frame mono-bytes=%u", unsigned(canvas.u8g2_tile_bytes)); return false;
    }
    dashboard_field_index::Component components[dashboard_layout::max_instances]{};
    size_t component_count = 0;
    if (!dashboard_field_index::build(layout, components,
            dashboard_layout::max_instances, component_count)) {
        ESP_LOGE(TAG, "render stage=field-index layout-count=%u revision=%lu",
                 unsigned(layout.count), static_cast<unsigned long>(layout.revision)); return false;
    }
    for (size_t i = 0; i < component_count; ++i) {
        if (!is_supported(components[i].kind)) {
            ESP_LOGE(TAG, "render stage=unsupported index=%u kind=%s id=%llu", unsigned(i),
                     components[i].kind, static_cast<unsigned long long>(components[i].instance_key)); return false;
        }
    }

    if (canvas.dynamic_only) return render_dynamic(canvas, layout, views, fonts, components, component_count);

    const bool protected_only = layer == Layer::ProtectedStatic;
    const char *failed = nullptr;
    if (!dashboard_quote_renderer::render_active(canvas, components, component_count,
            views.quotes, views.quote_count, fonts, protected_only)) failed = "quote";
    else if (!dashboard_clock_renderer::render_active(canvas, components, component_count,
            views.clocks, views.clock_count, fonts, true, !protected_only)) failed = "clock";
    else if (!dashboard_countdown_renderer::render_active(canvas, components, component_count,
            views.countdowns, views.countdown_count, fonts, true, !protected_only)) failed = "countdown";
    else if (!dashboard_printer_renderer::render_active(canvas, components, component_count,
            views.printers, views.printer_count, fonts, true, !protected_only)) failed = "printer";
    else if ((failed=render_status_components(canvas,components,component_count,views,fonts,protected_only)) != nullptr) {}
    else if (!dashboard_agenda_renderer::render_active(canvas, components, component_count,
            views.agenda, views.agenda_count, fonts, protected_only)) failed = "agenda";
    else if (!dashboard_calendar_renderer::render_active(canvas, components, component_count,
            views.calendars, views.calendar_count, fonts, protected_only)) failed = "calendar";
    else if (!dashboard_lunar_renderer::render_active(canvas, components, component_count,
            views.lunar, views.lunar_count, fonts, protected_only)) failed = "lunar";
    if (failed) {
        ESP_LOGE(TAG, "code=RENDER_%s_FAILED render stage=component kind=%s layer=%s count=%u fields=%u protected=%u",
                 failed, failed, protected_only ? "gray" : "complete", unsigned(component_count),
                 unsigned(canvas.field_count), unsigned(canvas.protected_count)); return false;
    }
    const char *weather_failure_stage = "not-started";
    if (!dashboard_weather_renderer::render_active(canvas, components, component_count,
            views.weather, views.weather_count, fonts, protected_only, &weather_failure_stage)) {
        ESP_LOGE(TAG, "code=RENDER_weather_FAILED stage=%s layer=%s count=%u fields=%u",
                 weather_failure_stage, protected_only ? "gray" : "complete",
                 unsigned(component_count), unsigned(canvas.field_count)); return false;
    }
    if (!protected_only) {
        for (size_t i = 0; i < component_count; ++i) {
            if (std::strcmp(components[i].kind, "note") == 0 &&
                !render_legacy_note(canvas, components[i], fonts)) {
                ESP_LOGE(TAG, "code=RENDER_note_FAILED render stage=component kind=note index=%u fields=%u",
                         unsigned(i), unsigned(canvas.field_count));
                return false;
            }
        }
    }
    if (!canvas.dynamic_only && !paint_dividers(canvas, layout)) {
        ESP_LOGE(TAG, "render stage=dividers count=%u", unsigned(component_count)); return false;
    }
    // Black-only marks may share an aligned byte with a protected gray glyph.
    // Composite gray cores first, then add those marks only to the ink pass.
    if (protected_only) {
        if (!msp_raster_composite_gray2(&canvas.u8g2, canvas.gray2, canvas.gray2_bytes)) {
            ESP_LOGE(TAG, "code=GRAY_COMPOSITE_FAILED"); return false;
        }
        if (!dashboard_status_renderer::render_static_core(canvas, components, component_count,
                views.ai_usage, views.ai_usage_count, fonts)) {
            ESP_LOGE(TAG, "code=RENDER_ai_usage_STATIC_FAILED"); return false;
        }
    }
    if (!canvas.mono_overlay || canvas.mono_overlay_bytes != dashboard_raster::mono1_bytes ||
        !msp_raster_export(&canvas.u8g2, canvas.mono_overlay, canvas.mono_overlay_bytes)) {
        ESP_LOGE(TAG, "render stage=ink-export fields=%u", unsigned(canvas.field_count)); return false;
    }
    // The accepted mixed demo displays complete gray glyphs first, including
    // their black cores. The independent overlay is retained for direct ink.
    return true;
}
} // namespace dashboard_scene_renderer
