set(MSP_MAIN_SRCS "app_main.cpp" "network_manager.cpp" "socks5_proxy.cpp" "provisioning_identity.cpp" "ownership.cpp" "image_receiver.cpp" "component_config_http.cpp" "component_config_manager.cpp" "component_config_json.cpp" "component_config_catalog.cpp" "component_config_store.cpp" "device_state.cpp" "display_config.cpp" "display_driver.cpp" "dashboard_fonts.cpp" "dashboard_font_store.cpp" "dashboard_raster.cpp" "dashboard_canvas.cpp" "dashboard_quote_renderer.cpp" "dashboard_clock_renderer.cpp" "dashboard_countdown_renderer.cpp" "dashboard_printer_renderer.cpp" "dashboard_status_renderer.cpp" "dashboard_gmail_renderer.cpp" "dashboard_weather_renderer.cpp" "dashboard_agenda_renderer.cpp" "dashboard_calendar_renderer.cpp" "dashboard_lunar_renderer.cpp" "dashboard_scene_data.cpp" "dashboard_scene_renderer.cpp" "dashboard_layout.cpp" "work_mode.cpp" "component_runtime.cpp" "component_storage.cpp" "network_scheduler.cpp" "resource_telemetry.cpp" "http_response_decoder.cpp" "time_service.cpp" "clock_date_component.cpp" "lunar_almanac_data.cpp" "countdown_component.cpp" "daily_quote_catalog.cpp" "daily_quote_component.cpp" "agenda_today_component.cpp" "gmail_unread_component.cpp" "ai_usage_component.cpp" "ai_usage_service.cpp" "qweather_client.cpp" "qweather_service.cpp" "weather_component.cpp" "bambu_component.cpp" "bambu_service.cpp" "bambu_presentation.cpp")
list(APPEND MSP_MAIN_SRCS "dashboard_h5_pixel_font.cpp" "provider_origin.cpp")
if(CONFIG_MSP_ENABLE_FAULT_INJECTION_SELFTEST)
    list(APPEND MSP_MAIN_SRCS "fault_injection_selftest.cpp")
endif()
idf_component_register(SRCS ${MSP_MAIN_SRCS}
    INCLUDE_DIRS "."
    EMBED_TXTFILES "bambu_ca.pem"
    EMBED_FILES "lunar_almanac_2026_2050.bin" "screensaver_builtin_gray4.bin"
    PRIV_REQUIRES esp_rom heap esp_app_format
    REQUIRES u8g2_raster esp_http_server esp_http_client esp-tls esp_wifi esp_event esp_netif nvs_flash wifi_provisioning protocomm esp_driver_gpio esp_driver_spi esp_timer esp_partition esp_hw_support mbedtls spi_flash json soc mqtt)
target_link_options(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=lwip_connect")
