#pragma once

#include "dashboard_clock_renderer.hpp"
#include "dashboard_countdown_renderer.hpp"
#include "dashboard_printer_renderer.hpp"
#include "dashboard_quote_renderer.hpp"
#include "dashboard_status_renderer.hpp"
#include "dashboard_gmail_renderer.hpp"
#include "dashboard_weather_renderer.hpp"
#include "dashboard_agenda_renderer.hpp"
#include "dashboard_calendar_renderer.hpp"
#include "dashboard_lunar_renderer.hpp"
#include "dashboard_layout_schema.hpp"

namespace dashboard_scene_renderer {
enum class Layer : uint8_t { ProtectedStatic = 0, Complete = 1 };

struct Views {
    const dashboard_clock_renderer::ClockView *clocks = nullptr;
    size_t clock_count = 0;
    const dashboard_countdown_renderer::CountdownView *countdowns = nullptr;
    size_t countdown_count = 0;
    const dashboard_printer_renderer::PrinterView *printers = nullptr;
    size_t printer_count = 0;
    const dashboard_quote_renderer::QuoteView *quotes = nullptr;
    size_t quote_count = 0;
    const dashboard_gmail_renderer::GmailView *gmail = nullptr;
    size_t gmail_count = 0;
    const dashboard_status_renderer::AiUsageView *ai_usage = nullptr;
    size_t ai_usage_count = 0;
    const dashboard_weather_renderer::WeatherView *weather = nullptr;
    size_t weather_count = 0;
    const dashboard_agenda_renderer::AgendaView *agenda = nullptr;
    size_t agenda_count = 0;
    const dashboard_calendar_renderer::CalendarView *calendars = nullptr;
    size_t calendar_count = 0;
    const dashboard_lunar_renderer::LunarView *lunar = nullptr;
    size_t lunar_count = 0;
};

// Rebuilds the scene geometry from the supplied current 3x6 snapshot on every
// call. ProtectedStatic draws only the fixed monochrome layer. Complete draws all
// supported widgets and registers their current field and protected bounds.
// Unsupported active widget kinds fail closed until their painter is added.
bool render(dashboard_canvas::Canvas &canvas, const dashboard_layout::Snapshot &layout,
            const Views &views, const dashboard_fonts::Catalog &fonts, Layer layer);
} // namespace dashboard_scene_renderer
