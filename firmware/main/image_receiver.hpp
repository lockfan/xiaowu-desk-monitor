#pragma once
#include <array>
#include <atomic>
#include <cstdint>
#include "esp_err.h"
#include "esp_partition.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "protocomm.h"
#include "display_driver.hpp"
#include "esp_http_server.h"
#include "fault_injection.hpp"

namespace dashboard_layout { struct Snapshot; }
namespace dashboard_scene_renderer { struct Views; }

class ImageReceiver {
public:
    esp_err_t init();
    bool ready() const { return buffer_ && mutex_ && commits_ && worker_ready_; }
#if CONFIG_MSP_ENABLE_FAULT_INJECTION_SELFTEST
    bool fault_test_resources_clean() const {
        return partition_ == nullptr && buffer_ == nullptr && commits_ == nullptr &&
               mutex_ == nullptr && screensaver_builtin_mapped_ == nullptr && !worker_ready_;
    }
#endif
    esp_err_t create_endpoints();
    esp_err_t register_endpoints();
    void abort_incomplete();
    esp_err_t start_preview_server();
    esp_err_t start_dashboard_refresh_schedule();
    esp_err_t set_dashboard_refresh_enabled(bool enabled);
private:
    static constexpr size_t CAPACITY = 20, PHYSICAL_SLOTS = 21;
    struct Entry {
        bool occupied = false, live = false;
        uint32_t id = 0, sequence = 0, bytes = 0;
        uint16_t width = 0, height = 0, format = 0;
        char name[64]{};
        uint8_t digest[32]{};
    };
    struct Job {
        uint8_t operation;
        bool dashboard_first_frame = false;
        uint32_t id, sequence, bytes;
        uint16_t width, height, format;
        uint8_t digest[32];
        char name[64];
    };
    static esp_err_t control_handler(uint32_t, const uint8_t *, ssize_t, uint8_t **, ssize_t *, void *);
    static esp_err_t data_handler(uint32_t, const uint8_t *, ssize_t, uint8_t **, ssize_t *, void *);
    static esp_err_t library_handler(uint32_t, const uint8_t *, ssize_t, uint8_t **, ssize_t *, void *);
    static void worker_entry(void *);
    static uint32_t dashboard_schedule_callback(void *, uint32_t);
    static esp_err_t preview_handler(httpd_req_t *);
    static esp_err_t upload_handler(httpd_req_t *);
    esp_err_t preview_ticket(uint32_t, uint8_t **, ssize_t *);
    void worker();
    esp_err_t load_gallery();
    esp_err_t save_image(const Job &, int forced_slot = -1);
    esp_err_t delete_image(uint32_t id);
    esp_err_t show_image(uint32_t id, DisplayTiming &timing);
    size_t count_locked() const;
    int find_locked(uint32_t id) const;
    uint32_t allocate_id_locked() const;
    bool busy_locked() const;
    esp_err_t initialize_builtin_screensaver_assets();
    esp_err_t show_builtin_screensaver(DisplayTiming &timing);
    const esp_partition_t *partition_ = nullptr;
    uint8_t *buffer_ = nullptr;
    const uint8_t *screensaver_builtin_mapped_ = nullptr;
    esp_partition_mmap_handle_t screensaver_builtin_map_handle_ = 0;
    bool screensaver_builtin_ready_ = false;
    QueueHandle_t commits_ = nullptr;
    SemaphoreHandle_t mutex_ = nullptr;
    std::array<Entry, PHYSICAL_SLOTS> entries_{};
    uint32_t received_ = 0, sequence_ = 0, revision_ = 0;
    uint32_t expected_bytes_ = 0, upload_bytes_ = 0;
    uint16_t expected_width_ = 0, expected_height_ = 0, expected_format_ = 0;
    uint16_t upload_width_ = 0, upload_height_ = 0, upload_format_ = 0;
    uint8_t expected_digest_[32]{};
    char pending_name_[64]{};
    uint8_t state_ = 0, error_ = 0, operation_ = 0;
    uint32_t job_id_ = 0, displayed_id_ = 0;
    uint32_t applied_id_ = 0;
    uint8_t applied_result_ = 0;
    httpd_handle_t preview_server_ = nullptr;
    char upload_token_[33]{};
    uint8_t upload_digest_[32]{};
    int64_t upload_expires_ = 0;
    bool wifi_upload_active_ = false;
    char preview_token_[33]{};
    uint8_t preview_key_[32]{}, preview_iv_[12]{};
    uint32_t preview_id_ = 0;
    int64_t preview_expires_ = 0;
    DisplayTiming timing_{};
    bool worker_ready_ = false;
    esp_err_t run_dashboard_refresh(const Job &job);
    void mark_dashboard_display_in_progress();
    bool ensure_dashboard_workset();
    void release_dashboard_workset();
    esp_err_t render_dashboard_frame(const dashboard_layout::Snapshot &layout,
                                     const dashboard_scene_renderer::Views &views,
                                     bool protected_only, size_t &field_count,
                                     size_t &protected_count, uint32_t &layout_revision);
    esp_err_t apply_dashboard_pages(size_t old_count, size_t new_count,
                                    const display_diff::Rect *protected_rects,
                                    size_t protected_count,
                                    uint32_t expected_layout_revision,
                                    DisplayTiming &total_timing);
    uint8_t *dashboard_ink_overlay_ = nullptr; // Separate U8g2 MONO1 plane during GRAY2 staging.
    uint8_t *dashboard_baseline_ = nullptr; // MONO1, last confirmed panel image
    display_diff::Field *dashboard_fields_ = nullptr;
    display_diff::Field *dashboard_work_fields_ = nullptr;
    display_diff::Rect *dashboard_protected_ = nullptr;
    display_diff::Rect *dashboard_confirmed_protected_ = nullptr;
    size_t dashboard_field_capacity_ = 0;
    size_t dashboard_field_count_ = 0;
    size_t dashboard_protected_count_ = 0;
    uint32_t dashboard_generation_ = 0;
    uint32_t dashboard_layout_revision_ = 0;
    bool dashboard_valid_ = false;
    // RAM-only opt-in. Reboot always returns to the no-panel-I/O state.
    bool dashboard_schedule_active_ = false;
    bool dashboard_boot_pending_ = false;
    bool dashboard_frame_confirmed_ = false;
    std::atomic<bool> dashboard_config_stop_pending_{false};
    bool dashboard_display_in_progress_ = false;
    int32_t dashboard_schedule_day_ = -1;
    char dashboard_schedule_zone_[81]{};
    int64_t dashboard_next_due_us_ = 0;
    bool screensaver_active_ = false;
    bool screensaver_enabled_ = true;
    uint16_t screensaver_start_minute_ = 60;
    uint16_t screensaver_end_minute_ = 360;
    uint32_t screensaver_image_id_ = 0;
};
