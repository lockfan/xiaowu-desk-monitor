#pragma once

#include "dashboard_canvas.hpp"
#include "dashboard_fonts.hpp"

namespace dashboard_printer_renderer {
struct PrinterView {
    char id[49]{};
    char name[33]{};
    bool english = false;
    bool state_known = false;
    bool running = false;
    bool metrics_known = false;
    bool bed_temperature_known = false;
    bool last_terminal_event_known = false;
    uint8_t percent = 0;
    uint16_t current_layer = 0;
    uint16_t total_layers = 0;
    uint16_t remaining_minutes = 0;
    uint16_t bed_temperature_deci_c = 0;
    uint32_t last_terminal_event_age_seconds = 0;
    bool stale = false;
    bool dynamic_ready = true;
};

bool render(dashboard_canvas::Canvas &canvas,
            const dashboard_field_index::Component &component,
            const PrinterView &printer, const dashboard_fonts::Catalog &fonts,
            bool draw_gray_title = true, bool draw_regular_fields = true);
bool render_active(dashboard_canvas::Canvas &canvas,
                   const dashboard_field_index::Component *components,
                   size_t component_count, const PrinterView *printers,
                   size_t printer_count, const dashboard_fonts::Catalog &fonts,
                   bool draw_gray_titles = true, bool draw_regular_fields = true);
} // namespace dashboard_printer_renderer
