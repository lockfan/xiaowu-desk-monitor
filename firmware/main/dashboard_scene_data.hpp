#pragma once

#include "dashboard_scene_renderer.hpp"
#include "dashboard_layout.hpp"

namespace dashboard_scene_data {
// One immutable per-render snapshot. Storage is one explicitly PSRAM-backed
// block; release it after the frame/index transaction reaches a terminal state.
struct Capture {
    void *storage = nullptr;
    size_t storage_bytes = 0;
    dashboard_scene_renderer::Views views{};
};

esp_err_t capture(const dashboard_layout::Snapshot &layout, Capture &out, bool isolate_component_errors = false);
void release(Capture &capture);
} // namespace dashboard_scene_data
