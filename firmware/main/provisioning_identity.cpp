#include "provisioning_identity.hpp"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include "esp_mac.h"
#include "esp_srp.h"
#include "nvs_flash.h"

esp_err_t ProvisioningIdentity::load() {
    auto result = nvs_flash_init_partition("identity");
    if (result != ESP_OK) return result;
    parameters_.salt = salt_.data();
    parameters_.salt_len = salt_.size();
    parameters_.verifier = verifier_.data();
    parameters_.verifier_len = verifier_.size();

    result = load_owner();
    if (result != ESP_OK || owner_active_) return result;

    // The advertised name is public enrollment input. Business endpoints
    // require a separately enrolled owner with browser-generated credentials.
    uint8_t mac[6]{};
    result = esp_read_mac(mac, ESP_MAC_WIFI_STA);
    if (result != ESP_OK) return result;
    char name[11]{};
    std::snprintf(name, sizeof(name), "MSP_%02X%02X%02X", mac[3], mac[4], mac[5]);
    char *salt = nullptr;
    char *verifier = nullptr;
    int length = 0;
    result = esp_srp_gen_salt_verifier(name, std::strlen(name), name, std::strlen(name),
                                      &salt, salt_.size(), &verifier, &length);
    if (result == ESP_OK) {
        if (length <= 0 || size_t(length) > verifier_.size()) {
            result = ESP_ERR_INVALID_SIZE;
        } else {
            std::memcpy(salt_.data(), salt, salt_.size());
            verifier_.fill(0);
            std::memcpy(verifier_.data() + verifier_.size() - length, verifier, length);
        }
    }
    free(salt);
    free(verifier);
    return result;
}
