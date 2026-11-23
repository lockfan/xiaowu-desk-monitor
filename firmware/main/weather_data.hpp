#pragma once

#include <cstddef>
#include <cstdint>

constexpr size_t WEATHER_DISPLAY_HOURS = 4;

struct WeatherForecastHour {
    char time[6]{};
    char temperature[8]{};
    char icon[4]{};
};

// Compact, fixed-size snapshot consumed later by the dashboard renderer.
// Raw provider JSON is never retained in RAM or persisted to NVS.
struct WeatherData {
    char temperature[8]{};
    char condition[32]{};
    char icon[4]{};
    char humidity[8]{};
    char windScale[8]{};
    char aqi[8]{};
    char aqiCategory[24]{};
    char aqiStandard[20]{};
    uint8_t forecastCount = 0;
    WeatherForecastHour forecast[WEATHER_DISPLAY_HOURS]{};
    int64_t fetchedAtUtc = 0;
};
