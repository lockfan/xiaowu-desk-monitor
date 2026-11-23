#pragma once

#include "dashboard_canvas.hpp"
#include "dashboard_fonts.hpp"

namespace dashboard_lunar_renderer {
struct HourView {
    char branch[4]{};
    char luck[8]{};
    bool current = false;
};
struct LunarView {
    char id[33]{};
    char lunar_date[32]{};
    char zodiac[32]{};
    char gan_zhi[48]{};
    char day_category[16]{};
    char yi[10][24]{};
    char ji[10][24]{};
    uint8_t yi_count = 0;
    uint8_t ji_count = 0;
    char day_deity[16]{};
    char day_luck[12]{};
    char current_branch[4]{};
    char current_deity[16]{};
    char current_luck[12]{};
    char festival[32]{};
    char solar_term[24]{};
    HourView hours[12]{};
    bool protected_valid = false;
    bool valid = false;
};

bool render_active(dashboard_canvas::Canvas &canvas,
                   const dashboard_field_index::Component *components,
                   size_t component_count, const LunarView *lunar,
                   size_t lunar_count, const dashboard_fonts::Catalog &fonts,
                   bool protected_gray_only);
} // namespace dashboard_lunar_renderer
