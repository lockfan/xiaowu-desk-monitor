#pragma once

#include <cstddef>
#include <cstdint>
#include "esp_err.h"
#include "weather_data.hpp"
#include "component_storage.hpp"

constexpr size_t WEATHER_MAX_INSTANCES = 18;
constexpr size_t WEATHER_ID_MAX_BYTES = 64;
constexpr size_t WEATHER_CITY_MAX_BYTES = 80;

enum class WeatherCoordinateSystem : uint8_t { Wgs84 = 0, Gcj02 = 1 };
enum class WeatherLanguage : uint8_t { Default = 0, Chinese = 1, English = 2 };
enum class WeatherTemperatureUnit : uint8_t { Celsius = 0, Fahrenheit = 1 };

struct WeatherConfig {
    char id[WEATHER_ID_MAX_BYTES + 1]{};
    char city[WEATHER_CITY_MAX_BYTES + 1]{};
    int32_t latitude_e7 = 0;
    int32_t longitude_e7 = 0;
    WeatherCoordinateSystem coordinate_system = WeatherCoordinateSystem::Wgs84;
    WeatherLanguage language = WeatherLanguage::Default;
    WeatherTemperatureUnit temperature_unit = WeatherTemperatureUnit::Celsius;
};

struct WeatherComponentView {
    WeatherConfig config{};
    WeatherData data{};
    component::DataMeta meta{};
    bool hasData = false;
    bool refreshing = false;
    char lastError[40]{};
};

esp_err_t weather_component_init();
esp_err_t weather_component_replace_begin();
esp_err_t weather_component_replace_put(const WeatherConfig &config);
esp_err_t weather_component_replace_commit();
void weather_component_replace_abort();
bool weather_component_get_refresh_config(uint8_t slot, uint32_t revision,
                                          WeatherConfig &config);
// Publishes successful data while the scheduled job remains in flight; the
// scheduler completion hook owns the final in-flight cleanup.
void weather_component_publish_refresh_data(uint8_t slot, uint32_t revision,
                                            uint32_t job_id, const WeatherData &data);
void weather_component_refresh_finished(uint8_t slot, uint32_t revision,
                                        uint32_t job_id, const char *error);
esp_err_t weather_component_get_view(const char *id, WeatherComponentView &view,
                                     bool &found);
// Passing nullptr/0 queries the active count. A later copy returns INVALID_SIZE if the list grew.
esp_err_t weather_component_copy_views(WeatherComponentView *views, size_t capacity,
                                       size_t &count);
// One-time legacy export. `configs` is caller-owned storage for up to
// WEATHER_MAX_INSTANCES records; nullptr/0 queries the count. Copies only
// persisted settings under the store read mutex; no snapshot data, NVS writes,
// allocation, or task-stack record array. Use caller-owned PSRAM; no internal
// fallback is performed.
esp_err_t weather_component_export_legacy_configs(WeatherConfig *configs, size_t capacity,
                                                   size_t &count);
esp_err_t register_weather_config_endpoint();
