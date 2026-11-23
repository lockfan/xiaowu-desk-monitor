#pragma once
#include "dashboard_canvas.hpp"
#include "dashboard_fonts.hpp"
#include "dashboard_field_index.hpp"
namespace dashboard_gmail_renderer {
constexpr size_t gmail_id_max_bytes = 32;
struct GmailView {
    char id[gmail_id_max_bytes + 1]{};
    bool english = false;
    bool valid = false;
    bool dynamic_ready = true;
    uint32_t unread_count = 0;
};
bool render_one(dashboard_canvas::Canvas &canvas, const dashboard_field_index::Component &component,
                const GmailView &view, const dashboard_fonts::Catalog &fonts, bool protected_only);
bool render_active(dashboard_canvas::Canvas &canvas, const dashboard_field_index::Component &component,
                   const GmailView *views, size_t count,
                   const dashboard_fonts::Catalog &fonts, bool protected_only);
}
