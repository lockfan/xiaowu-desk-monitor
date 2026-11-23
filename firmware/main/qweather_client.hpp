#pragma once

#include <cstddef>
#include <cstdint>
#include "esp_err.h"
#include "weather_data.hpp"

namespace qweather {

constexpr size_t GEO_MAX_RESULTS = 5;

struct CityCandidate {
    char name[49]{};
    char id[21]{};
    char adm2[37]{};
    char adm1[37]{};
    char country[25]{};
    double latitude = 0;
    double longitude = 0;
};

bool configured();

// Shared bounded HTTPS GET for QWeather services. Decodes gzip/identity before JSON use.
// Call only from the shared
// network-scheduler worker, never from BLE, Wi-Fi callbacks, component ticks,
// or HTTP request handlers. deadline_us is an absolute esp_timer timestamp.
esp_err_t get_json(const char *path, const char *query, char *body,
                   size_t body_capacity, size_t &body_length, int &http_status,
                   int64_t deadline_us);

esp_err_t lookup_cities(const char *query, bool english, CityCandidate *results,
                        size_t result_capacity, size_t &result_count,
                        char *error_code, size_t error_capacity,
                        int64_t deadline_us);

// Fetches the bounded field set used by the weather panel. Must run on the
// shared network-scheduler worker, just like lookup_cities().
esp_err_t fetch_display_weather(double latitude, double longitude,
                                bool mainland, bool english,
                                WeatherData &data,
                                char *error_code, size_t error_capacity,
                                int64_t deadline_us);

}  // namespace qweather
