#pragma once

#include "dashboard_canvas.hpp"
#include "dashboard_fonts.hpp"

namespace dashboard_clock_renderer {
struct ClockView {
    char id[65]{};
    bool valid = false;
    bool synchronized = false;
    bool current_day = false;
    bool english = false;
    char time[6]{};
    char date[64]{};
};

bool render(dashboard_canvas::Canvas &canvas,
            const dashboard_field_index::Component &component,
            const ClockView &clock, const dashboard_fonts::Catalog &fonts,
            bool draw_static_date = true, bool draw_dynamic_time = true);
bool render_active(dashboard_canvas::Canvas &canvas,
                   const dashboard_field_index::Component *components,
                   size_t component_count, const ClockView *clocks,
                   size_t clock_count, const dashboard_fonts::Catalog &fonts,
                   bool draw_static_date = true, bool draw_dynamic_time = true);
} // namespace dashboard_clock_renderer
