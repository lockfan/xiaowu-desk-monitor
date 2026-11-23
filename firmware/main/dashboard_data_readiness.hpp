#pragma once
#include "dashboard_scene_renderer.hpp"
#include <cstring>

namespace dashboard_data_readiness {
template<typename T, typename Predicate>
bool matching(const T *items, size_t count, const char *id, Predicate ready) {
    for(size_t i=0;i<count;++i)
        if(std::strcmp(items[i].id,id)==0) return ready(items[i]);
    return false;
}
template<typename T, typename Predicate>
bool matching_singleton(const T *items, size_t count, Predicate ready) {
    return items && count == 1 && ready(items[0]);
}
// Preserve the existing first-frame gate: every enabled component's original
// protected inputs must be captured before the first display transaction.
inline bool protected_frame_ready(const dashboard_layout::Snapshot &layout,
                                 const dashboard_scene_renderer::Views &views,
                                 bool time_synchronized) {
    if (!time_synchronized) return false;
    for(size_t i=0;i<layout.count;++i) {
        const auto &item=layout.items[i];
        if(!item.enabled) continue;
        bool ready=false;
        const auto valid=[](const auto &v){return v.valid;};
        const auto present=[](const auto &){return true;};
        if(!std::strcmp(item.kind,"clock")) ready=matching(views.clocks,views.clock_count,item.id,[](const auto &v){return v.valid && v.synchronized && v.current_day;});
        else if(!std::strcmp(item.kind,"countdown_anniversary")) ready=matching(views.countdowns,views.countdown_count,item.id,[](const auto &v){return v.valid && v.synchronized && v.current_day;});
        else if(!std::strcmp(item.kind,"daily_quote")) ready=matching(views.quotes,views.quote_count,item.id,[](const auto &v){return v.valid && v.synchronized && v.current_day && v.text[0];});
        else if(!std::strcmp(item.kind,"bambu")) ready=matching(views.printers,views.printer_count,item.id,present);
        else if(!std::strcmp(item.kind,"gmail_unread")) ready=matching(views.gmail,views.gmail_count,item.id,present);
        else if(!std::strcmp(item.kind,"ai_usage")) ready=matching(views.ai_usage,views.ai_usage_count,item.id,present);
        else if(!std::strcmp(item.kind,"weather")) ready=matching(views.weather,views.weather_count,item.id,present);
        else if(!std::strcmp(item.kind,"agenda_today")) ready=true;
        else if(!std::strcmp(item.kind,"calendar")) ready=matching(views.calendars,views.calendar_count,item.id,valid);
        else if(!std::strcmp(item.kind,"lunar_almanac")) ready=matching(views.lunar,views.lunar_count,item.id,[](const auto &v){return v.protected_valid;});
        else if(!std::strcmp(item.kind,"note")) ready=true;
        if(!ready) return false;
    }
    return true;
}

// Apply existing component data-validity rules to one instance. A missing or
// stale source skips that instance without suppressing unrelated components.
inline bool dynamic_item_ready(const dashboard_layout::Item &item,
                               const dashboard_scene_renderer::Views &views) {
    if(!item.enabled) return true;
    const auto valid=[](const auto &v){return v.valid;};
    if(!std::strcmp(item.kind,"clock")) return matching(views.clocks,views.clock_count,item.id,[](const auto &v){return v.valid && v.synchronized && v.current_day;});
    if(!std::strcmp(item.kind,"countdown_anniversary")) return matching(views.countdowns,views.countdown_count,item.id,[](const auto &v){return v.valid && v.synchronized && v.current_day;});
    if(!std::strcmp(item.kind,"daily_quote")) return matching(views.quotes,views.quote_count,item.id,[](const auto &v){return v.valid && v.synchronized && v.current_day && v.text[0];});
    if(!std::strcmp(item.kind,"bambu")) return matching(views.printers,views.printer_count,item.id,[](const auto &v){return v.state_known && !v.stale && v.dynamic_ready;});
    if(!std::strcmp(item.kind,"gmail_unread")) return matching(views.gmail,views.gmail_count,item.id,[](const auto &v){return v.valid && v.dynamic_ready;});
    if(!std::strcmp(item.kind,"ai_usage")) return matching(views.ai_usage,views.ai_usage_count,item.id,[](const auto &v){return v.has_data && v.dynamic_ready;});
    if(!std::strcmp(item.kind,"weather")) return matching(views.weather,views.weather_count,item.id,[](const auto &v){return v.valid && v.dynamic_ready;});
    if(!std::strcmp(item.kind,"agenda_today")) return matching_singleton(views.agenda,views.agenda_count,[](const auto &v){return v.valid && v.dynamic_ready;});
    if(!std::strcmp(item.kind,"calendar")) return matching(views.calendars,views.calendar_count,item.id,valid);
    if(!std::strcmp(item.kind,"lunar_almanac")) return matching(views.lunar,views.lunar_count,item.id,valid);
    return !std::strcmp(item.kind,"note");
}

inline bool dynamic_update_ready(const dashboard_layout::Snapshot &layout,
                                const dashboard_scene_renderer::Views &views) {
    for(size_t i=0;i<layout.count;++i) {
        const auto &item=layout.items[i];
        if(!item.enabled) continue;
        bool ready=false;
        const auto valid=[](const auto &v){return v.valid;};
        if(!std::strcmp(item.kind,"clock")) ready=matching(views.clocks,views.clock_count,item.id,[](const auto &v){return v.valid && v.synchronized && v.current_day;});
        else if(!std::strcmp(item.kind,"countdown_anniversary")) ready=matching(views.countdowns,views.countdown_count,item.id,[](const auto &v){return v.valid && v.synchronized && v.current_day;});
        else if(!std::strcmp(item.kind,"daily_quote")) ready=matching(views.quotes,views.quote_count,item.id,[](const auto &v){return v.valid && v.synchronized && v.current_day && v.text[0];});
        else if(!std::strcmp(item.kind,"bambu")) ready=matching(views.printers,views.printer_count,item.id,[](const auto &v){return v.state_known && !v.stale;});
        else if(!std::strcmp(item.kind,"gmail_unread")) ready=matching(views.gmail,views.gmail_count,item.id,valid);
        else if(!std::strcmp(item.kind,"ai_usage")) ready=matching(views.ai_usage,views.ai_usage_count,item.id,[](const auto &v){return v.has_data;});
        else if(!std::strcmp(item.kind,"weather")) ready=matching(views.weather,views.weather_count,item.id,valid);
        else if(!std::strcmp(item.kind,"agenda_today")) ready=matching_singleton(views.agenda,views.agenda_count,valid);
        else if(!std::strcmp(item.kind,"calendar")) ready=matching(views.calendars,views.calendar_count,item.id,valid);
        else if(!std::strcmp(item.kind,"lunar_almanac")) ready=matching(views.lunar,views.lunar_count,item.id,valid);
        else if(!std::strcmp(item.kind,"note")) ready=true;
        if(!ready) return false;
    }
    return true;
}
} // namespace dashboard_data_readiness
