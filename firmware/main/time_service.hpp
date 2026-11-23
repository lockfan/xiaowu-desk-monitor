#pragma once

#include <cstdint>
#include <ctime>
#include "esp_err.h"

esp_err_t time_service_init();
esp_err_t time_service_start();
bool time_service_is_synchronized();
bool time_service_get_utc(time_t &utc, int32_t &microseconds);
esp_err_t time_service_to_local(time_t utc, const char *iana_zone, struct tm &local);
bool time_service_timezone_supported(const char *iana_zone);
