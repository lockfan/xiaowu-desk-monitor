#pragma once
#include <array>
#include <atomic>
#include <cstdint>
#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "wifi_provisioning/manager.h"

class ProvisioningIdentity {
public:
    esp_err_t load();
    esp_err_t register_endpoint();
    esp_err_t process_claim();
    esp_err_t revoke();
    bool business_allowed() const;
    bool reload_pending() const { return pending_reload_; }
    const wifi_prov_security2_params_t *parameters() const { return &parameters_; }
private:
    struct Claim { uint8_t kind; char username[33]; char password[65]; };
    static esp_err_t owner_handler(uint32_t, const uint8_t *, ssize_t, uint8_t **, ssize_t *, void *);
    esp_err_t load_owner();
    esp_err_t save(bool bound, const char *salt, const char *verifier);
    QueueHandle_t claims_ = nullptr;
    std::atomic<bool> owner_active_{false};
    std::atomic<bool> pending_reload_{false};
    std::atomic<bool> claiming_{false};
    std::atomic<int> claim_error_{0};
    std::atomic<uint32_t> generation_{0};
    std::array<char, 16> salt_{};
    std::array<char, 384> verifier_{};
    wifi_prov_security2_params_t parameters_{};
};
