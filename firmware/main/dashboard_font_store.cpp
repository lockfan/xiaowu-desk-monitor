#include "dashboard_font_store.hpp"

#include "dashboard_font_bundle_hash.h"
#include "esp_partition.h"
#include "mbedtls/sha256.h"

#include <cstring>

namespace dashboard_font_store {
namespace {
static_assert(MSP_DASHBOARD_FONT_OFFSET >= 21U * 0x2C000U,
              "Dashboard fonts must start after every physical image-gallery slot");
static_assert(MSP_DASHBOARD_FONT_OFFSET + MSP_DASHBOARD_FONT_BYTES <= 0x5DF000U,
              "Dashboard fonts must stay below the gallery format marker");
const esp_partition_t *partition = nullptr;
const void *mapped = nullptr;
esp_partition_mmap_handle_t map_handle = 0;
dashboard_fonts::Catalog font_catalog{};
bool initialized = false;
esp_err_t init_result = ESP_ERR_INVALID_STATE;
}

esp_err_t initialize() {
    if (initialized) return init_result;
    initialized = true;
    partition = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY, "assets");
    if (!partition || MSP_DASHBOARD_FONT_OFFSET > partition->size ||
        MSP_DASHBOARD_FONT_BYTES > partition->size - MSP_DASHBOARD_FONT_OFFSET) {
        init_result = ESP_ERR_NOT_FOUND;
        return init_result;
    }
    const esp_err_t map_result = esp_partition_mmap(partition, MSP_DASHBOARD_FONT_OFFSET,
        MSP_DASHBOARD_FONT_BYTES, ESP_PARTITION_MMAP_DATA, &mapped, &map_handle);
    if (map_result != ESP_OK) {
        init_result = map_result;
        return init_result;
    }
    uint8_t digest[32]{};
    const int hash_result = mbedtls_sha256(static_cast<const unsigned char *>(mapped),
        MSP_DASHBOARD_FONT_BYTES, digest, 0);
    if (hash_result != 0 || std::memcmp(digest, MSP_DASHBOARD_FONT_SHA256, sizeof(digest)) != 0) {
        esp_partition_munmap(map_handle);
        mapped = nullptr;
        map_handle = 0;
        init_result = ESP_ERR_INVALID_CRC;
        return init_result;
    }
    if (!dashboard_fonts::open(static_cast<const uint8_t *>(mapped), MSP_DASHBOARD_FONT_BYTES, font_catalog)) {
        esp_partition_munmap(map_handle);
        mapped = nullptr;
        map_handle = 0;
        init_result = ESP_ERR_INVALID_SIZE;
        return init_result;
    }
    init_result = ESP_OK;
    return init_result;
}

bool ready() { return initialized && init_result == ESP_OK; }

const dashboard_fonts::Catalog *catalog() {
    return ready() ? &font_catalog : nullptr;
}

const uint8_t *fusion_t12_data(size_t &bytes) {
    bytes = 0;
    if (!ready() || MSP_NATIVE_ASSET_FUSION12_U8G2_OFFSET > MSP_DASHBOARD_FONT_BYTES ||
        MSP_NATIVE_ASSET_FUSION12_U8G2_BYTES >
            MSP_DASHBOARD_FONT_BYTES - MSP_NATIVE_ASSET_FUSION12_U8G2_OFFSET) return nullptr;
    const auto *data = static_cast<const uint8_t *>(mapped) + MSP_NATIVE_ASSET_FUSION12_U8G2_OFFSET;
    if (std::memcmp(data, "UF12", 4) != 0) return nullptr;
    bytes = MSP_NATIVE_ASSET_FUSION12_U8G2_BYTES;
    return data;
}
} // namespace dashboard_font_store
