#pragma once

#include "dashboard_layout_schema.hpp"
#include "display_diff.hpp"

namespace dashboard_field_index {
constexpr size_t max_components = dashboard_layout::max_instances;

struct Component {
    uint64_t instance_key = 0;
    char kind[dashboard_layout::kind_capacity]{};
    uint32_t layout_revision = 0;
    display_diff::ComponentPosition grid{}; // zero-based for display_diff
    display_diff::Rect pixels{};             // exact screen-space component bounds
};
static_assert(sizeof(Component) == 48, "component index resource budget changed");

inline bool component_bounds(const dashboard_layout::Item &item, display_diff::Rect &out) {
    if (!dashboard_layout::valid_item(item)) return false;
    const unsigned left = (unsigned(item.column - 1) * display_diff::width + dashboard_layout::grid_columns / 2) / dashboard_layout::grid_columns;
    const unsigned right = (unsigned(item.column - 1 + item.columns) * display_diff::width + dashboard_layout::grid_columns / 2) / dashboard_layout::grid_columns;
    const unsigned top = unsigned(item.row - 1) * display_diff::height / dashboard_layout::grid_rows;
    const unsigned bottom = unsigned(item.row - 1 + item.rows) * display_diff::height / dashboard_layout::grid_rows;
    out = {uint16_t(left), uint16_t(top), uint16_t(right - left), uint16_t(bottom - top)};
    return !out.empty() && right <= display_diff::width && bottom <= display_diff::height;
}

// The generic mapping knows only the current grid placement. Per-component
// renderers append field-local pixel rectangles using their active font metrics.
// A future grid or panel size remains a single mapping change, not per-widget edits.
inline bool build(const dashboard_layout::Snapshot &layout, Component *out,
                  size_t capacity, size_t &count) {
    count = 0;
    if (!dashboard_layout::valid_snapshot(layout) || (layout.count && !out)) return false;
    for (size_t i = 0; i < layout.count; ++i) {
        const auto &item = layout.items[i];
        if (!item.enabled) continue;
        if (count >= capacity) { count = 0; return false; }
        Component entry{};
        entry.instance_key = dashboard_layout::stable_instance_key(item.id);
        std::memcpy(entry.kind, item.kind, sizeof(entry.kind));
        entry.layout_revision = layout.revision;
        entry.grid = {uint8_t(item.column - 1), uint8_t(item.row - 1), item.columns, item.rows};
        if (!component_bounds(item, entry.pixels)) { count = 0; return false; }
        out[count++] = entry;
    }
    return true;
}

inline display_diff::Rect screen_region(const Component &component, display_diff::Rect local) {
    display_diff::Field field{};
    field.instance_id = component.instance_key;
    field.layout_revision = component.layout_revision;
    field.component = component.grid;
    return display_diff::screen_region(field, local);
}
} // namespace dashboard_field_index
