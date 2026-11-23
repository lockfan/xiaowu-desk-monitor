#pragma once

#include "dashboard_canvas.hpp"
#include "dashboard_fonts.hpp"

namespace dashboard_calendar_renderer {
struct CalendarView {
    char id[33]{};
    int16_t year = 0;
    uint8_t month = 0;
    uint8_t today = 0;
    uint8_t weekday_first_monday = 0;
    uint8_t days_in_month = 0;
    bool english = false;
    bool valid = false;
};

bool render_active(dashboard_canvas::Canvas &canvas,
                   const dashboard_field_index::Component *components,
                   size_t component_count, const CalendarView *calendars,
                   size_t calendar_count, const dashboard_fonts::Catalog &fonts,
                   bool protected_gray_only);
} // namespace dashboard_calendar_renderer
