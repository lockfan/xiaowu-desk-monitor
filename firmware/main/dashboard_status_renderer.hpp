#pragma once

#include "dashboard_canvas.hpp"
#include "dashboard_fonts.hpp"
#include "dashboard_field_index.hpp"

namespace dashboard_status_renderer {
constexpr size_t ai_id_max_bytes = 64;
enum class Language : uint8_t { Default = 0, Chinese = 1, English = 2 };

struct AiUsageDataView {
    int64_t five_hour_reset_at = 0;
    int64_t seven_day_reset_at = 0;
    float five_hour_used = 0;
    float seven_day_used = 0;
    bool has_five_hour = false;
    bool has_seven_day = false;
};
struct AiUsageView {
    char id[ai_id_max_bytes + 1]{};
    Language language = Language::Default;
    bool has_data = false;
    bool dynamic_ready = true;
    bool claude = false;
    AiUsageDataView data{};
};

bool render_ai_active(dashboard_canvas::Canvas &canvas, const dashboard_field_index::Component &component,
                      const AiUsageView *ai, size_t ai_count,
                      const dashboard_fonts::Catalog &fonts, bool protected_gray_only);

// Black-only first-appearance marks that share a hardware byte with protected gray.
bool render_static_core(dashboard_canvas::Canvas &canvas,
                        const dashboard_field_index::Component *components, size_t component_count,
                        const AiUsageView *ai, size_t ai_count, const dashboard_fonts::Catalog &fonts);
} // namespace dashboard_status_renderer
