#pragma once

#include "dashboard_canvas.hpp"
#include "dashboard_fonts.hpp"

namespace dashboard_agenda_renderer {
struct ItemView {
    char title[49]{};
    char time[6]{};
    bool completed = false;
    bool overdue = false;
    bool high_priority = false;
};
struct AgendaView {
    char id[33]{};
    ItemView items[5]{};
    uint8_t item_count = 0;
    uint16_t completed_count = 0;
    uint16_t total_count = 0;
    uint16_t pending_count = 0;
    bool english = false;
    bool valid = false;
    bool dynamic_ready = true;
};

bool render_active(dashboard_canvas::Canvas &canvas,
                   const dashboard_field_index::Component *components,
                   size_t component_count, const AgendaView *agenda,
                   size_t agenda_count, const dashboard_fonts::Catalog &fonts,
                   bool protected_gray_only);
} // namespace dashboard_agenda_renderer
