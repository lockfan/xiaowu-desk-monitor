#pragma once

#include "dashboard_canvas.hpp"
#include "dashboard_fonts.hpp"

namespace dashboard_countdown_renderer {
struct CountdownView {
    char id[65]{};
    bool valid = false;
    bool synchronized = false;
    bool current_day = false;
    bool english = false;
    bool together_preset = false;
    bool wedding_preset = false;
    bool numeric_days = true;
    bool reverse = false;
    char icon[16]{};
    char title[49]{};
    char date_label[11]{};
    char prefix[16]{};
    char number[16]{};
    char unit[12]{};
    char side[32]{};
    char footer_left[40]{};
    char footer_right[32]{};
    uint8_t progress_percent = 0;
};

bool render(dashboard_canvas::Canvas &canvas,
            const dashboard_field_index::Component &component,
            const CountdownView &countdown, const dashboard_fonts::Catalog &fonts,
            bool draw_gray_number = true, bool draw_regular_fields = true);
bool render_active(dashboard_canvas::Canvas &canvas,
                   const dashboard_field_index::Component *components,
                   size_t component_count, const CountdownView *countdowns,
                   size_t countdown_count, const dashboard_fonts::Catalog &fonts,
                   bool draw_gray_numbers = true, bool draw_regular_fields = true);
} // namespace dashboard_countdown_renderer
