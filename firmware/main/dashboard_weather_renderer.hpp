#pragma once

#include "dashboard_canvas.hpp"
#include "dashboard_fonts.hpp"

namespace dashboard_weather_renderer {
struct HourView { char time[6]{}; char temperature[8]{}; char icon[4]{}; };
struct WeatherView {
    char id[65]{};
    char city[81]{};
    char temperature[8]{};
    char condition[32]{};
    char humidity[8]{};
    char wind[8]{};
    char aqi[8]{};
    char aqi_category[24]{};
    char icon[4]{};
    HourView hours[4]{};
    uint8_t hour_count = 0;
    bool english = false;
    bool valid = false;
    bool dynamic_ready = true;
    bool fahrenheit = false;
};

bool render_active(dashboard_canvas::Canvas &canvas,
                   const dashboard_field_index::Component *components,
                   size_t component_count, const WeatherView *weather,
                   size_t weather_count, const dashboard_fonts::Catalog &fonts, bool protected_only=false,
                   const char **failure_stage=nullptr);
} // namespace dashboard_weather_renderer
