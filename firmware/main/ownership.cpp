#include "provisioning_identity.hpp"
#include "provider_origin.hpp"
#include <cstdlib>
#include <cstring>
#include "cJSON.h"
#include "esp_mac.h"
#include "esp_app_desc.h"
#include "esp_log.h"
#include "esp_srp.h"
#include "mbedtls/platform_util.h"
#include "nvs.h"

namespace {
constexpr char TAG[] = "ownership";
// One committed blob keeps verifier and revocation generation atomic.
struct OwnerRecord {
    uint32_t magic, version, generation, bound;
    char salt[16];
    char verifier[384];
};
constexpr uint32_t MAGIC = 0x4d53504f;
constexpr uint8_t CLAIM_OWNER = 1;
ProvisioningIdentity *active_identity = nullptr;
bool hex_secret(const char *text, size_t size) {
    if (!text || strlen(text) != size) return false;
    for (size_t i = 0; i < size; ++i)
        if (!((text[i] >= '0' && text[i] <= '9') || (text[i] >= 'a' && text[i] <= 'f'))) return false;
    return true;
}
}

// Invoked by the opt-in SDK hook for every encrypted request, including the
// upstream Wi-Fi endpoints. Factory enrollment cannot control the device.
extern "C" bool msp_owner_endpoint_allowed(const char *name) {
    return active_identity && (strcmp(name, "owner") == 0 || active_identity->business_allowed());
}

esp_err_t ProvisioningIdentity::load_owner() {
    owner_active_ = false;
    if (!claims_) claims_ = xQueueCreate(1, sizeof(Claim));
    if (!claims_) return ESP_ERR_NO_MEM;
    nvs_handle_t handle;
    esp_err_t result = nvs_open_from_partition("identity", "ownership", NVS_READONLY, &handle);
    if (result != ESP_ERR_NVS_NOT_FOUND) {
        if (result != ESP_OK) return result;
        OwnerRecord record{};
        size_t size = sizeof(record);
        result = nvs_get_blob(handle, "record", &record, &size);
        nvs_close(handle);
        // Corruption or a missing owner record must never re-enable factory access.
        if (result != ESP_OK || size != sizeof(record) || record.magic != MAGIC ||
            record.version != 1 || record.bound > 1 || record.generation == 0) return ESP_ERR_INVALID_STATE;
        generation_ = record.generation;
        if (record.bound) {
            memcpy(salt_.data(), record.salt, sizeof(record.salt));
            memcpy(verifier_.data(), record.verifier, sizeof(record.verifier));
            owner_active_ = true;
        }
        mbedtls_platform_zeroize(&record, sizeof(record));
    }
    claiming_ = false;
    pending_reload_ = false;
    claim_error_ = ESP_OK;
    active_identity = this;
    return ESP_OK;
}

bool ProvisioningIdentity::business_allowed() const {
    return owner_active_ && !pending_reload_;
}

esp_err_t ProvisioningIdentity::save(bool bound, const char *salt, const char *verifier) {
    if (generation_ == UINT32_MAX) return ESP_ERR_INVALID_STATE;
    OwnerRecord record{};
    record.magic = MAGIC;
    record.version = 1;
    record.generation = generation_ + 1;
    record.bound = bound;
    if (bound) {
        memcpy(record.salt, salt, sizeof(record.salt));
        memcpy(record.verifier, verifier, sizeof(record.verifier));
    }
    nvs_handle_t handle;
    esp_err_t result = nvs_open_from_partition("identity", "ownership", NVS_READWRITE, &handle);
    if (result == ESP_OK) {
        result = nvs_set_blob(handle, "record", &record, sizeof(record));
        if (result == ESP_OK) result = nvs_commit(handle);
        nvs_close(handle);
    }
    if (result == ESP_OK) {
        generation_ = record.generation;
        pending_reload_ = true;
    }
    mbedtls_platform_zeroize(&record, sizeof(record));
    return result;
}

// Application task performs SRP generation and NVS writes. BLE only enqueues.
esp_err_t ProvisioningIdentity::process_claim() {
    Claim claim{};
    if (!claims_ || xQueueReceive(claims_, &claim, 0) != pdTRUE) return ESP_ERR_NOT_FOUND;
    char *salt = nullptr, *verifier = nullptr;
    int size = 0;
    esp_err_t result = ESP_ERR_INVALID_STATE;
    if (claim.kind == CLAIM_OWNER && !owner_active_ && !pending_reload_) {
        result = esp_srp_gen_salt_verifier(claim.username, strlen(claim.username),
            claim.password, strlen(claim.password), &salt, 16, &verifier, &size);
        if (result == ESP_OK) {
            char padded[384]{};
            if (size > 0 && size <= 384) {
                memcpy(padded + 384 - size, verifier, size);
                result = save(true, salt, padded);
            } else result = ESP_ERR_INVALID_SIZE;
            mbedtls_platform_zeroize(padded, sizeof(padded));
        }
    }
    mbedtls_platform_zeroize(&claim, sizeof(claim));
    if (salt) { mbedtls_platform_zeroize(salt, 16); free(salt); }
    if (verifier) { mbedtls_platform_zeroize(verifier, size); free(verifier); }
    claim_error_ = result;
    if (result != ESP_OK) claiming_ = false;
    return result;
}

esp_err_t ProvisioningIdentity::revoke() {
    Claim discarded{};
    while (claims_ && xQueueReceive(claims_, &discarded, 0) == pdTRUE)
        mbedtls_platform_zeroize(&discarded, sizeof(discarded));
    const esp_err_t result = save(false, nullptr, nullptr);
    if (result == ESP_OK) claiming_ = false;
    return result;
}

esp_err_t ProvisioningIdentity::owner_handler(uint32_t, const uint8_t *input, ssize_t length,
                                             uint8_t **output, ssize_t *output_len, void *context) {
    auto *self = static_cast<ProvisioningIdentity *>(context);
    if (!input || length < 1 || length > 320) {
        ESP_LOGW(TAG, "Owner request rejected: invalid length=%d", static_cast<int>(length));
        return ESP_ERR_INVALID_ARG;
    }
    cJSON *request = cJSON_ParseWithLength(reinterpret_cast<const char *>(input), length);
    if (!request) {
        ESP_LOGW(TAG, "Owner request rejected: invalid JSON length=%d", static_cast<int>(length));
        return ESP_ERR_INVALID_ARG;
    }
    auto *op = cJSON_GetObjectItemCaseSensitive(request, "op");
    const char *operation = !cJSON_IsString(op) ? "missing" :
        strcmp(op->valuestring, "status") == 0 ? "status" :
        strcmp(op->valuestring, "claim") == 0 ? "claim" : "unknown";
    esp_err_t result = ESP_OK;
    if (!cJSON_IsString(op)) result = ESP_ERR_INVALID_ARG;
    else if (strcmp(op->valuestring, "claim") == 0) {
        auto *username = cJSON_GetObjectItemCaseSensitive(request, "username");
        auto *password = cJSON_GetObjectItemCaseSensitive(request, "password");
        if (!cJSON_IsString(username) || !cJSON_IsString(password) ||
            !hex_secret(username->valuestring, 32) || !hex_secret(password->valuestring, 64)) result = ESP_ERR_INVALID_ARG;
        else if (self->owner_active_ || self->pending_reload_ || self->claiming_.exchange(true)) result = ESP_ERR_INVALID_STATE;
        else {
            Claim claim{};
            claim.kind = CLAIM_OWNER;
            strcpy(claim.username, username->valuestring);
            strcpy(claim.password, password->valuestring);
            self->claim_error_ = ESP_OK;
            if (xQueueSend(self->claims_, &claim, 0) != pdTRUE) {
                self->claiming_ = false;
                result = ESP_ERR_NO_MEM;
            }
            mbedtls_platform_zeroize(&claim, sizeof(claim));
        }
        if (cJSON_IsString(password)) mbedtls_platform_zeroize(password->valuestring, strlen(password->valuestring));
    } else if (strcmp(op->valuestring, "provider-origin") == 0) {
        const auto *origin = cJSON_GetObjectItemCaseSensitive(request, "origin");
        if (!self->business_allowed()) result = ESP_ERR_INVALID_STATE;
        else if (!cJSON_IsString(origin)) result = ESP_ERR_INVALID_ARG;
        else result = provider_origin::set_service_origin(origin->valuestring, strlen(origin->valuestring));
    } else if (strcmp(op->valuestring, "status") != 0) result = ESP_ERR_INVALID_ARG;
    if (result != ESP_OK) {
        ESP_LOGW(TAG, "Owner request rejected: operation=%s error=%s", operation, esp_err_to_name(result));
        cJSON_Delete(request);
        return result;
    }
    cJSON_Delete(request);
    cJSON *response = cJSON_CreateObject();
    if (!response) return ESP_ERR_NO_MEM;
    uint8_t factory_mac[6]{};
    char hardware_id[18]{};
    if (esp_efuse_mac_get_default(factory_mac) == ESP_OK)
        snprintf(hardware_id, sizeof(hardware_id), "%02X:%02X:%02X:%02X:%02X:%02X",
            factory_mac[0], factory_mac[1], factory_mac[2], factory_mac[3], factory_mac[4], factory_mac[5]);
    mbedtls_platform_zeroize(factory_mac, sizeof(factory_mac));
    const auto *application = esp_app_get_description();
    const bool ok = cJSON_AddNumberToObject(response, "version", 2) &&
        cJSON_AddStringToObject(response, "deviceId", hardware_id) &&
        cJSON_AddStringToObject(response, "firmwareVersion", application ? application->version : "") &&
        cJSON_AddBoolToObject(response, "bound", self->owner_active_.load()) &&
        cJSON_AddBoolToObject(response, "claimable", !self->owner_active_ && !self->claiming_ && !self->pending_reload_) &&
        cJSON_AddBoolToObject(response, "pending", self->claiming_ || self->pending_reload_) &&
        cJSON_AddNumberToObject(response, "generation", self->generation_.load()) &&
        cJSON_AddNumberToObject(response, "error", self->claim_error_.load());
    char *json = ok ? cJSON_PrintUnformatted(response) : nullptr;
    cJSON_Delete(response);
    if (!json) return ESP_ERR_NO_MEM;
    *output = reinterpret_cast<uint8_t *>(json);
    *output_len = strlen(json);
    return ESP_OK;
}

esp_err_t ProvisioningIdentity::register_endpoint() {
    return wifi_prov_mgr_endpoint_register("owner", owner_handler, this);
}
