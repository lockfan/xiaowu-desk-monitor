#pragma once

#include "dashboard_canvas.hpp"
#include "dashboard_fonts.hpp"

namespace dashboard_quote_renderer {
#ifdef MSP_DASHBOARD_TEST
struct LayoutTrace { int size = 0; unsigned count = 0; char lines[5][193]{}; int baselines[5]{}; };
const LayoutTrace &last_test_layout();
#endif
struct QuoteView {
    char id[65]{};
    bool valid = false;
    bool synchronized = false;
    bool current_day = false;
    bool english = false;
    char text[321]{};
    char author[64]{};
    uint16_t catalog_index = UINT16_MAX;
};

// Renders the quote into the component's current grid-derived pixel bounds.
// The quote body is part of the protected gray layer. The signature stamp is
// ordinary MONO1 content and is deliberately deferred until the complete pass.
bool render(dashboard_canvas::Canvas &canvas,
            const dashboard_field_index::Component &component,
            const QuoteView &quote,
            const dashboard_fonts::Catalog &fonts,
            bool protected_only = false);
// Dispatches only active daily_quote layout instances. Stable instance IDs
// bind data to components; layout order and pixel origins are never identity.
bool render_active(dashboard_canvas::Canvas &canvas,
                   const dashboard_field_index::Component *components,
                   size_t component_count, const QuoteView *quotes,
                   size_t quote_count, const dashboard_fonts::Catalog &fonts,
                   bool protected_only = false);
} // namespace dashboard_quote_renderer
