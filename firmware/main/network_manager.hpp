#pragma once
#include <cstdint>
#include "esp_event.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "image_receiver.hpp"
#include "provisioning_identity.hpp"

class NetworkManager {
public:
    void run();
private:
    struct Event { esp_event_base_t base; int32_t id; };
    static void on_event(void *context, esp_event_base_t base, int32_t id, void *data);
    void start_ble();
    void handle(const Event &event);
    void schedule_reconnect();
    QueueHandle_t events_ = nullptr;
    ProvisioningIdentity identity_;
    ImageReceiver image_receiver_;
    bool identity_ready_ = false;
    bool ble_running_ = false;
    bool manager_ready_ = false;
    bool saved_network_ = false;
    bool provisioning_controls_wifi_ = false;
    bool authenticated_ = false;
    unsigned retry_ = 0;
    int64_t reconnect_at_ = 0;
    int64_t ble_retry_at_ = 0;
    int64_t identity_reload_at_ = 0;
};
