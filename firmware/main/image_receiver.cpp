#include "image_receiver.hpp"
#include "qweather_service.hpp"
#include "ai_usage_service.hpp"
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cmath>
#include <inttypes.h>
#include <new>
#include "cJSON.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "esp_netif.h"
#include "nvs.h"
#include "mbedtls/gcm.h"
#include "mbedtls/platform_util.h"
#include "mbedtls/sha256.h"
#include "miniz.h"
#include "display_config.hpp"
#include "wifi_provisioning/manager.h"
#include "raster.h"
#include "component_runtime.hpp"
#include "dashboard_font_store.hpp"
#include "dashboard_canvas.hpp"
#include <atomic>
#include "dashboard_layout.hpp"
#include "dashboard_scene_data.hpp"
#include "component_config_http.hpp"
#include "component_config_manager.hpp"
#include "dashboard_data_readiness.hpp"
#include "clock_date_component.hpp"
#include "dashboard_scene_renderer.hpp"
#include "dashboard_refresh_schedule.hpp"
#include "dashboard_mono_protection.hpp"
#include "dashboard_raster.hpp"
#include "work_mode.hpp"
#include "time_service.hpp"
#include "mbedtls/sha256.h"


namespace {
extern const uint8_t screensaver_builtin_start[] asm("_binary_screensaver_builtin_gray4_bin_start");
extern const uint8_t screensaver_builtin_end[] asm("_binary_screensaver_builtin_gray4_bin_end");
constexpr char TAG[] = "image";
constexpr size_t IMAGE_PREVIEW_HTTP_URI_HANDLER_COUNT = 2;
constexpr size_t PREVIEW_HTTP_URI_HANDLER_CAPACITY = 17;
static_assert(IMAGE_PREVIEW_HTTP_URI_HANDLER_COUNT + QWEATHER_HTTP_URI_HANDLER_COUNT +
              AI_USAGE_HTTP_URI_HANDLER_COUNT + COMPONENT_CONFIG_HTTP_URI_HANDLER_COUNT ==
              PREVIEW_HTTP_URI_HANDLER_CAPACITY,
              "Shared preview HTTP route budget exceeded");
#if CONFIG_MSP_ENABLE_FAULT_INJECTION_SELFTEST
ImageReceiverInitFailPoint init_fail_point = ImageReceiverInitFailPoint::None;
bool consume_init_fail_point(ImageReceiverInitFailPoint expected) {
    if (init_fail_point != expected) return false;
    init_fail_point = ImageReceiverInitFailPoint::None;
    return true;
}
#endif
constexpr uint16_t E6_WIDTH=720, E6_HEIGHT=480, E6_FORMAT=1;
constexpr uint32_t E6_IMAGE_BYTES=172800;
constexpr uint16_t GDEY_WIDTH=800, GDEY_HEIGHT=480, GDEY_FORMAT=2;
constexpr uint32_t GDEY_IMAGE_BYTES=96000;
constexpr uint32_t SCREENSAVER_DEFAULT_ID=0xFFFFFFFFU;
constexpr uint32_t MAX_IMAGE_BYTES=E6_IMAGE_BYTES, SLOT_BYTES=0x2C000, HEADER_BYTES=0x1000;
constexpr uint32_t MAX_SLOT_PAYLOAD=SLOT_BYTES-HEADER_BYTES;
constexpr uint32_t MAGIC=0x4D534732, COMMITTED=0xC04717ED, FORMAT=0x4D534746;
constexpr uint32_t FORMAT_OFFSET=0x5DF000, COMMIT_OFFSET=HEADER_BYTES-4;
constexpr uint32_t SCREENSAVER_ASSET_OFFSET=0x5A9000, SCREENSAVER_ASSET_HEADER_BYTES=0x1000;
constexpr uint32_t SCREENSAVER_FRAME_BYTES=GDEY_IMAGE_BYTES, SCREENSAVER_ASSET_MAGIC=0x4250534D;
constexpr uint16_t SCREENSAVER_ASSET_VERSION=1, SCREENSAVER_FRAME_COUNT=5;
constexpr size_t FLASH_SECTOR_BYTES=4096;
constexpr uint8_t IDLE=0, RECEIVING=1, WORKING=2, COMPLETE=3, FAILED=4, SHOWING=5;
constexpr uint8_t RESULT_OK=0, RESULT_INVALID=1, RESULT_BUSY=2, RESULT_STORAGE=3, RESULT_DIGEST=4, RESULT_FULL=5, RESULT_NOT_FOUND=6, RESULT_DISPLAY=7;
constexpr uint8_t RESULT_DISPLAY_UNVERIFIED=8;
constexpr uint8_t RESULT_WIFI=9;
constexpr uint8_t RESULT_PROFILE=10;
constexpr size_t CHUNK=1024, MAX_PACKET=400;
constexpr size_t DASHBOARD_FIELDS_PER_COMPONENT=48;
constexpr size_t DASHBOARD_FIELD_CAPACITY=dashboard_layout::max_instances*DASHBOARD_FIELDS_PER_COMPONENT;
constexpr size_t DASHBOARD_PROTECTED_CAPACITY=display_diff::max_protected_rects;
constexpr size_t DASHBOARD_MONO_OFFSET=GDEY_IMAGE_BYTES;
constexpr uint32_t DASHBOARD_REFRESH_MS=60U*1000U;
constexpr uint32_t DASHBOARD_BUSY_RETRY_MS=1000U;
constexpr uint32_t DASHBOARD_PROTECTED_PHASE_TOTAL_MS=10000U;
static_assert(21*SLOT_BYTES<FORMAT_OFFSET);
static_assert(HEADER_BYTES+MAX_IMAGE_BYTES<=SLOT_BYTES);
static_assert(MAX_IMAGE_BYTES<=MAX_SLOT_PAYLOAD);
#pragma pack(push,1)
struct BuiltinScreensaverFrame { uint32_t offset, compressed_bytes; uint8_t frame_sha256[32]; };
struct BuiltinScreensaverHeader {
    uint32_t magic;
    uint16_t version, count, width, height, format, header_bytes;
    uint32_t payload_bytes;
    BuiltinScreensaverFrame frames[SCREENSAVER_FRAME_COUNT];
    uint8_t payload_sha256[32];
    uint32_t header_crc32;
};
#pragma pack(pop)
static_assert(sizeof(BuiltinScreensaverHeader)==256);
static_assert(sizeof(tinfl_decompressor)<=20U*1024U,
              "Built-in night-saver decoder state must stay within its PSRAM budget");
#pragma pack(push,1)
struct Header {
    uint32_t magic;
    uint16_t version,width,height,format;
    uint32_t id,sequence,bytes;
    uint8_t digest[32];
    char name[64];
    uint32_t crc,deleted;
};
struct LegacyHeader {
    uint32_t magic; uint16_t version; uint32_t sequence;
    uint16_t width,height,format; uint32_t bytes; uint8_t digest[32];
};
struct AppliedRecord { uint32_t id; uint8_t result; };
struct ScreenSaverRecord { uint16_t start_minute, end_minute; uint32_t image_id; uint8_t enabled; };
#pragma pack(pop)
static_assert(sizeof(Header)==128 && sizeof(LegacyHeader)==52);
uint32_t crc32(const void *source,size_t length) {
    auto *p=static_cast<const uint8_t *>(source);
    uint32_t crc=0xFFFFFFFF;
    while(length--) { crc^=*p++; for(unsigned i=0;i<8;++i) crc=(crc>>1)^(0xEDB88320U&(0U-(crc&1U))); }
    return ~crc;
}
uint32_t u32(const uint8_t *v) { return uint32_t(v[0])<<24|uint32_t(v[1])<<16|uint32_t(v[2])<<8|v[3]; }
uint16_t u16(const uint8_t *v) { return uint16_t(v[0])<<8|v[1]; }
void put32(uint8_t *v,uint32_t n) { v[0]=n>>24; v[1]=n>>16; v[2]=n>>8; v[3]=n; }
void response(uint8_t code,uint8_t state,uint32_t offset,uint8_t **out,ssize_t *length) {
    *out=static_cast<uint8_t *>(malloc(8)); *length=*out?8:0;
    if(*out) { (*out)[0]=code; (*out)[1]=state; put32(*out+2,offset); (*out)[6]=static_cast<uint8_t>(MAX_PACKET>>8); (*out)[7]=static_cast<uint8_t>(MAX_PACKET); }
}
bool hash_frame(const esp_partition_t *partition,uint32_t offset,size_t bytes,const uint8_t *buffer,uint8_t digest[32]) {
    mbedtls_sha256_context hash;
    mbedtls_sha256_init(&hash);
    bool ok=mbedtls_sha256_starts(&hash,0)==0;
    std::array<uint8_t,CHUNK> scratch{};
    for(uint32_t done=0;ok && done<bytes;) {
        const size_t count=std::min<size_t>(scratch.size(),bytes-done);
        if(buffer) memcpy(scratch.data(),buffer+done,count);
        else if(esp_partition_read(partition,offset+done,scratch.data(),count)!=ESP_OK) { ok=false; break; }
        ok=mbedtls_sha256_update(&hash,scratch.data(),count)==0;
        done+=count;
    }
    if(ok) ok=mbedtls_sha256_finish(&hash,digest)==0;
    mbedtls_sha256_free(&hash);
    return ok;
}
bool legacy_valid(const esp_partition_t *p,uint32_t base,LegacyHeader &h) {
    uint8_t digest[32];
    return esp_partition_read(p,base,&h,sizeof(h))==ESP_OK && h.magic==0x4D535049 && h.version==1 &&
        h.width==E6_WIDTH && h.height==E6_HEIGHT && h.format==E6_FORMAT && h.bytes==E6_IMAGE_BYTES &&
        hash_frame(p,base+HEADER_BYTES,h.bytes,nullptr,digest) && memcmp(digest,h.digest,32)==0;
}
bool json_id(const cJSON *value,uint32_t &id) {
    if(!cJSON_IsNumber(value) || !std::isfinite(value->valuedouble) || value->valuedouble<1 ||
       value->valuedouble>UINT32_MAX || std::floor(value->valuedouble)!=value->valuedouble) return false;
    id=static_cast<uint32_t>(value->valuedouble); return true;
}
bool json_digest(const cJSON *value,uint8_t output[32]) {
    if(!cJSON_IsString(value) || strlen(value->valuestring)!=64) return false;
    for(size_t i=0;i<32;++i) {
        const char a=value->valuestring[i*2],b=value->valuestring[i*2+1];
        const auto nibble=[](char c)->int { if(c>='0'&&c<='9') return c-'0'; if(c>='a'&&c<='f') return c-'a'+10; return -1; };
        const int high=nibble(a),low=nibble(b); if(high<0 || low<0) return false;
        output[i]=static_cast<uint8_t>((high<<4)|low);
    }
    return true;
}
bool valid_image_spec(uint16_t width,uint16_t height,uint16_t format,uint32_t bytes) {
    if(format==E6_FORMAT) return width==E6_WIDTH && height==E6_HEIGHT && bytes==E6_IMAGE_BYTES;
    if(format==GDEY_FORMAT) return width==GDEY_WIDTH && height==GDEY_HEIGHT && bytes==GDEY_IMAGE_BYTES;
    return false;
}
bool valid_stored_image_header(const Header &header) {
    // Keep bounded future/unknown formats visible and deletable. Upload and show
    // remain restricted to the exact formats supported by this firmware.
    return header.width>0 && header.height>0 && header.format>0 &&
        header.bytes>0 && header.bytes<=MAX_SLOT_PAYLOAD;
}
bool image_format_matches_selection(uint16_t format) {
    const auto selected=get_display_profile_selection();
    return (selected==DisplayProfileSelection::Epd037E6 && format==E6_FORMAT) ||
        (selected==DisplayProfileSelection::Gdey075T7 && format==GDEY_FORMAT);
}
bool json_u16(const cJSON *value,uint16_t &out) {
    if(!cJSON_IsNumber(value) || !std::isfinite(value->valuedouble) || value->valuedouble<0 ||
       value->valuedouble>UINT16_MAX || std::floor(value->valuedouble)!=value->valuedouble) return false;
    out=static_cast<uint16_t>(value->valuedouble); return true;
}
bool json_upload_spec(const cJSON *request,uint16_t &width,uint16_t &height,uint16_t &format,uint32_t &bytes) {
    const cJSON *profile=cJSON_GetObjectItemCaseSensitive(request,"profile");
    const cJSON *format_name=cJSON_GetObjectItemCaseSensitive(request,"format");
    if(!cJSON_IsString(profile) || !cJSON_IsString(format_name) ||
       !json_u16(cJSON_GetObjectItemCaseSensitive(request,"width"),width) ||
       !json_u16(cJSON_GetObjectItemCaseSensitive(request,"height"),height)) return false;
    if(strcmp(profile->valuestring,"epd037-e6")==0 && strcmp(format_name->valuestring,"six-color-4bpp")==0) {
        format=E6_FORMAT; bytes=E6_IMAGE_BYTES;
    } else if(strcmp(profile->valuestring,"gdey075t7-gray4")==0 && strcmp(format_name->valuestring,"gray4-2bpp-msb")==0) {
        format=GDEY_FORMAT; bytes=GDEY_IMAGE_BYTES;
    } else return false;
    return valid_image_spec(width,height,format,bytes);
}
}

size_t ImageReceiver::count_locked() const { size_t n=0; for(const auto&e:entries_) if(e.live) ++n; return n; }
int ImageReceiver::find_locked(uint32_t id) const { for(size_t i=0;i<entries_.size();++i) if(entries_[i].live && entries_[i].id==id) return i; return -1; }
bool ImageReceiver::busy_locked() const { return state_==RECEIVING || state_==WORKING || state_==SHOWING; }
uint32_t ImageReceiver::allocate_id_locked() const {
    for(;;) { const uint32_t id=esp_random(); if(!id || id==SCREENSAVER_DEFAULT_ID) continue; bool used=false; for(const auto&e:entries_) if(e.occupied && e.id==id) used=true; if(!used) return id; }
}

esp_err_t ImageReceiver::load_gallery() {
    bool found=false;
    for(size_t slot=0;slot<entries_.size();++slot) {
        Header h{}; uint32_t marker=0; const uint32_t base=slot*SLOT_BYTES;
        if(esp_partition_read(partition_,base,&h,sizeof(h))!=ESP_OK ||
           esp_partition_read(partition_,base+COMMIT_OFFSET,&marker,4)!=ESP_OK) return ESP_FAIL;
        if(marker!=COMMITTED || h.magic!=MAGIC || h.version!=2 || !valid_stored_image_header(h) ||
           !h.id || !memchr(h.name,0,sizeof(h.name)) ||
           h.crc!=crc32(&h,offsetof(Header,crc))) continue;
        found=true;
        if(static_cast<int32_t>(h.sequence-sequence_)>0) sequence_=h.sequence;
        auto&e=entries_[slot]; e.occupied=true; e.id=h.id; e.sequence=h.sequence; e.bytes=h.bytes;
        e.width=h.width; e.height=h.height; e.format=h.format;
        memcpy(e.name,h.name,sizeof(e.name)); memcpy(e.digest,h.digest,32);
        if(h.deleted==0xFFFFFFFF) {
            uint8_t digest[32]; e.live=hash_frame(partition_,base+HEADER_BYTES,h.bytes,nullptr,digest) && memcmp(digest,h.digest,32)==0;
        }
    }
    if(count_locked()>CAPACITY) return ESP_ERR_INVALID_STATE;
    uint32_t format=0;
    esp_err_t result=esp_partition_read(partition_,FORMAT_OFFSET,&format,4);
    if(result!=ESP_OK) return result;
    if(!found && format!=FORMAT) {
        LegacyHeader first{},second{};
        const bool a=legacy_valid(partition_,0,first),b=legacy_valid(partition_,0x300000,second);
        if(a || b) {
            const bool choose_b=b && (!a || static_cast<int32_t>(second.sequence-first.sequence)>0);
            const auto&old=choose_b?second:first;
            result=esp_partition_read(partition_,(choose_b?0x300000:0)+HEADER_BYTES,buffer_,E6_IMAGE_BYTES);
            if(result!=ESP_OK) return result;
            Job migration{}; migration.operation=1; migration.id=allocate_id_locked(); migration.sequence=1;
            migration.width=E6_WIDTH; migration.height=E6_HEIGHT; migration.format=E6_FORMAT; migration.bytes=E6_IMAGE_BYTES;
            memcpy(migration.digest,old.digest,32); strcpy(migration.name,"历史图片");
            // Slot 1 overlaps neither legacy copy. Publish before marking migration.
            result=save_image(migration,1);
            if(result!=ESP_OK) return result;
            ESP_LOGI(TAG,"Legacy image migrated without erasing either old copy");
        }
    }
    if(format!=FORMAT) {
        const uint32_t format_marker=FORMAT;
        result=esp_partition_erase_range(partition_,FORMAT_OFFSET,4096);
        if(result==ESP_OK) result=esp_partition_write(partition_,FORMAT_OFFSET,&format_marker,4);
    }
    revision_=sequence_;
    return result;
}

esp_err_t ImageReceiver::initialize_builtin_screensaver_assets() {
    constexpr uint32_t embedded_header_bytes=sizeof(BuiltinScreensaverHeader);
    const size_t embedded_bytes=size_t(screensaver_builtin_end-screensaver_builtin_start);
    if(!partition_ || !buffer_ || embedded_bytes<embedded_header_bytes) return ESP_ERR_INVALID_SIZE;
    const auto *source_header=reinterpret_cast<const BuiltinScreensaverHeader *>(screensaver_builtin_start);
    if(source_header->magic!=SCREENSAVER_ASSET_MAGIC || source_header->version!=SCREENSAVER_ASSET_VERSION ||
       source_header->count!=SCREENSAVER_FRAME_COUNT || source_header->width!=GDEY_WIDTH ||
       source_header->height!=GDEY_HEIGHT || source_header->format!=GDEY_FORMAT ||
       source_header->header_bytes!=embedded_header_bytes || !source_header->payload_bytes ||
       source_header->header_crc32!=crc32(source_header,offsetof(BuiltinScreensaverHeader,header_crc32)))
        return ESP_ERR_INVALID_CRC;
    const uint32_t padded_payload_bytes=(source_header->payload_bytes+3U)&~3U;
    if(embedded_bytes!=embedded_header_bytes+padded_payload_bytes) return ESP_ERR_INVALID_SIZE;
    uint32_t expected_offset=0;
    for(const auto &frame:source_header->frames) {
        if(frame.offset!=expected_offset || !frame.compressed_bytes ||
           frame.compressed_bytes>source_header->payload_bytes-expected_offset) return ESP_ERR_INVALID_SIZE;
        expected_offset+=frame.compressed_bytes;
    }
    if(expected_offset!=source_header->payload_bytes) return ESP_ERR_INVALID_SIZE;
    uint8_t digest[32]{};
    if(mbedtls_sha256(screensaver_builtin_start+embedded_header_bytes,
        source_header->payload_bytes,digest,0)!=0 ||
       memcmp(digest,source_header->payload_sha256,sizeof(digest))!=0) return ESP_ERR_INVALID_CRC;

    const uint32_t raw_asset_bytes=SCREENSAVER_ASSET_HEADER_BYTES+padded_payload_bytes;
    const uint32_t erase_bytes=(raw_asset_bytes+FLASH_SECTOR_BYTES-1)&~(FLASH_SECTOR_BYTES-1);
    if(SCREENSAVER_ASSET_OFFSET>FORMAT_OFFSET || erase_bytes>FORMAT_OFFSET-SCREENSAVER_ASSET_OFFSET)
        return ESP_ERR_INVALID_SIZE;
    BuiltinScreensaverHeader stored_header{};
    bool installed=esp_partition_read(partition_,SCREENSAVER_ASSET_OFFSET,&stored_header,sizeof(stored_header))==ESP_OK &&
        memcmp(&stored_header,source_header,sizeof(stored_header))==0 &&
        hash_frame(partition_,SCREENSAVER_ASSET_OFFSET+SCREENSAVER_ASSET_HEADER_BYTES,
            source_header->payload_bytes,nullptr,digest) &&
        memcmp(digest,source_header->payload_sha256,sizeof(digest))==0;
    if(!installed) {
        esp_err_t result=esp_partition_erase_range(partition_,SCREENSAVER_ASSET_OFFSET,erase_bytes);
        if(result!=ESP_OK) return result;
        std::array<uint8_t,CHUNK> scratch{};
        for(uint32_t done=0;done<padded_payload_bytes;) {
            const size_t count=std::min<size_t>(scratch.size(),padded_payload_bytes-done);
            memcpy(scratch.data(),screensaver_builtin_start+embedded_header_bytes+done,count);
            result=esp_partition_write(partition_,SCREENSAVER_ASSET_OFFSET+SCREENSAVER_ASSET_HEADER_BYTES+done,
                scratch.data(),count);
            if(result!=ESP_OK) return result;
            done+=count;
        }
        if(!hash_frame(partition_,SCREENSAVER_ASSET_OFFSET+SCREENSAVER_ASSET_HEADER_BYTES,
            source_header->payload_bytes,nullptr,digest) ||
           memcmp(digest,source_header->payload_sha256,sizeof(digest))!=0) return ESP_ERR_INVALID_CRC;
        BuiltinScreensaverHeader commit_header=*source_header;
        result=esp_partition_write(partition_,SCREENSAVER_ASSET_OFFSET,&commit_header,sizeof(commit_header));
        if(result!=ESP_OK) return result;
        if(esp_partition_read(partition_,SCREENSAVER_ASSET_OFFSET,&stored_header,sizeof(stored_header))!=ESP_OK ||
           memcmp(&stored_header,source_header,sizeof(stored_header))!=0) return ESP_FAIL;
    }

    const void *mapped_asset=nullptr;
    const esp_err_t map_result=esp_partition_mmap(partition_,SCREENSAVER_ASSET_OFFSET,
        SCREENSAVER_ASSET_HEADER_BYTES+source_header->payload_bytes,ESP_PARTITION_MMAP_DATA,
        &mapped_asset,&screensaver_builtin_map_handle_);
    if(map_result!=ESP_OK) {
        screensaver_builtin_mapped_=nullptr;
        screensaver_builtin_map_handle_=0;
        return map_result;
    }
    screensaver_builtin_mapped_=static_cast<const uint8_t *>(mapped_asset);
    const auto *mapped_header=reinterpret_cast<const BuiltinScreensaverHeader *>(screensaver_builtin_mapped_);
    if(memcmp(mapped_header,source_header,sizeof(*source_header))!=0) {
        esp_partition_munmap(screensaver_builtin_map_handle_);
        screensaver_builtin_mapped_=nullptr;
        screensaver_builtin_map_handle_=0;
        return ESP_ERR_INVALID_CRC;
    }
    screensaver_builtin_ready_=true;
    return ESP_OK;
}

esp_err_t ImageReceiver::init() {
    partition_=esp_partition_find_first(ESP_PARTITION_TYPE_DATA,ESP_PARTITION_SUBTYPE_ANY,"assets");
    if(!partition_ || partition_->size<FORMAT_OFFSET+4096) return ESP_ERR_NOT_FOUND;
    const auto release_partial_init=[this]() {
        if(screensaver_builtin_mapped_) {
            esp_partition_munmap(screensaver_builtin_map_handle_);
            screensaver_builtin_mapped_=nullptr; screensaver_builtin_map_handle_=0;
        }
        screensaver_builtin_ready_=false;
        if(commits_) { vQueueDelete(commits_); commits_=nullptr; }
        if(mutex_) { vSemaphoreDelete(mutex_); mutex_=nullptr; }
        if(buffer_) { heap_caps_free(buffer_); buffer_=nullptr; }
        partition_=nullptr;
        entries_={};
        received_=sequence_=revision_=expected_bytes_=upload_bytes_=0;
        applied_id_=0; applied_result_=0;
        state_=IDLE; error_=0; operation_=0; job_id_=displayed_id_=0;
        worker_ready_=false;
    };
#if CONFIG_MSP_ENABLE_FAULT_INJECTION_SELFTEST
    if (!consume_init_fail_point(ImageReceiverInitFailPoint::Buffer))
#endif
        buffer_=static_cast<uint8_t *>(heap_caps_malloc(MAX_IMAGE_BYTES,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT));
    if(!buffer_) { release_partial_init(); return ESP_ERR_NO_MEM; }
#if CONFIG_MSP_ENABLE_FAULT_INJECTION_SELFTEST
    if (consume_init_fail_point(ImageReceiverInitFailPoint::Mutex)) {
        mutex_ = nullptr;
    } else
#endif
    mutex_=xSemaphoreCreateMutex();
    if(!mutex_) { release_partial_init(); return ESP_ERR_NO_MEM; }
#if CONFIG_MSP_ENABLE_FAULT_INJECTION_SELFTEST
    if (consume_init_fail_point(ImageReceiverInitFailPoint::Queue)) {
        commits_ = nullptr;
    } else
#endif
    commits_=xQueueCreate(1,sizeof(Job));
    if(!commits_) { release_partial_init(); return ESP_ERR_NO_MEM; }
    const esp_err_t result=load_gallery();
    if(result!=ESP_OK) { release_partial_init(); return result; }
    const esp_err_t builtin_result=initialize_builtin_screensaver_assets();
    if(builtin_result!=ESP_OK) ESP_LOGW(TAG,"Built-in night saver unavailable: %s",esp_err_to_name(builtin_result));

    nvs_handle_t record;
    if(nvs_open("display",NVS_READONLY,&record)==ESP_OK) {
        AppliedRecord saved{}; size_t length=sizeof(saved);
        if(nvs_get_blob(record,"record",&saved,&length)==ESP_OK && length==sizeof(saved) && saved.result<=2) {
            applied_id_=saved.id; applied_result_=saved.result;
        }
        ScreenSaverRecord saver{}; length=sizeof(saver);
        if(nvs_get_blob(record,"screensaver",&saver,&length)==ESP_OK && length==sizeof(saver) &&
           saver.enabled<=1 && saver.start_minute<1440 && saver.end_minute<1440 &&
           saver.start_minute!=saver.end_minute) {
            screensaver_enabled_=saver.enabled!=0;
            screensaver_start_minute_=saver.start_minute;
            screensaver_end_minute_=saver.end_minute;
            screensaver_image_id_=saver.image_id;
        }
        nvs_close(record);
    }
    if(xTaskCreate(worker_entry,"image_store",10240,this,4,nullptr)!=pdPASS) {
        release_partial_init();
        return ESP_ERR_NO_MEM;
    }
    worker_ready_=true;
    ESP_LOGI(TAG,"Gallery ready: %u/%u images, %u physical slots",unsigned(count_locked()),unsigned(CAPACITY),unsigned(PHYSICAL_SLOTS));
    return ESP_OK;
}

namespace {
struct DashboardClockBoundary {
    int32_t day=-1;
    int minute=-1;
    bool clock_configured=false;
    uint32_t delay_ms=DASHBOARD_REFRESH_MS;
    char zone[81]{};
};
DashboardClockBoundary dashboard_clock_boundary() {
    DashboardClockBoundary out{};
    char id[dashboard_layout::id_capacity]{};
    if(dashboard_layout::copy_clock_id(id)!=ESP_OK || !id[0]) return out;
    ClockDateConfig config{}; ClockDateSnapshot snapshot{}; bool found=false;
    const esp_err_t clock_result=clock_date_component_get(id,config,snapshot,found);
    if(!found || (clock_result!=ESP_OK && clock_result!=ESP_ERR_NOT_FINISHED) || !config.time_zone[0]) return out;
    out.clock_configured=true;
    std::strncpy(out.zone,config.time_zone,sizeof(out.zone)-1);
    time_t utc=0; int32_t micros=0; tm local{};
    if(!time_service_is_synchronized() || !time_service_get_utc(utc,micros) ||
       time_service_to_local(utc,out.zone,local)!=ESP_OK) return out;
    out.day=(local.tm_year+1900)*10000+(local.tm_mon+1)*100+local.tm_mday;
    out.minute=local.tm_hour*60+local.tm_min;
    out.delay_ms=dashboard_refresh_schedule::next_delay_ms(true,local.tm_hour,local.tm_min,local.tm_sec,
        micros,DASHBOARD_REFRESH_MS,DASHBOARD_BUSY_RETRY_MS);
    return out;
}
}

uint32_t ImageReceiver::dashboard_schedule_callback(void *context, uint32_t events) {
    auto *self=static_cast<ImageReceiver *>(context);
    if(!self) return DASHBOARD_REFRESH_MS;
    if(events & COMPONENT_EVENT_COMPONENT_CONFIG_COMMITTED) self->dashboard_config_stop_pending_.store(true,std::memory_order_release);
    if(self->dashboard_config_stop_pending_.load(std::memory_order_acquire)) {
        if(xSemaphoreTake(self->mutex_,0)!=pdTRUE) return DASHBOARD_BUSY_RETRY_MS;
        const bool was_active=self->dashboard_schedule_active_;
        self->dashboard_schedule_active_=false;
        self->dashboard_boot_pending_=false;
        self->dashboard_frame_confirmed_=false;
        self->dashboard_config_stop_pending_.store(false,std::memory_order_release);
        xSemaphoreGive(self->mutex_);
        if(was_active) ESP_LOGI(TAG,"Dashboard live rendering stopped after a semantic component config commit; current display transaction, if any, may finish");
        return COMPONENT_RUNTIME_NO_RESCHEDULE;
    }
    const auto clock=dashboard_clock_boundary();
    if(xSemaphoreTake(self->mutex_,0)!=pdTRUE) return DASHBOARD_BUSY_RETRY_MS;
    if(!self->dashboard_schedule_active_) {
        xSemaphoreGive(self->mutex_); return COMPONENT_RUNTIME_NO_RESCHEDULE;
    }
    if(get_work_mode_selection()!=WorkMode::Dashboard ||
       get_display_profile_selection()!=DisplayProfileSelection::Gdey075T7) {
        self->dashboard_schedule_active_=false; self->dashboard_boot_pending_=false;
        xSemaphoreGive(self->mutex_); return COMPONENT_RUNTIME_NO_RESCHEDULE;
    }
    if(std::strcmp(clock.zone,self->dashboard_schedule_zone_)!=0) {
        std::strncpy(self->dashboard_schedule_zone_,clock.zone,sizeof(self->dashboard_schedule_zone_)-1);
        self->dashboard_schedule_day_=clock.day;
    }
    const bool in_screensaver=self->screensaver_enabled_ && clock.clock_configured && clock.minute>=0 &&
        (self->screensaver_start_minute_<self->screensaver_end_minute_
            ? clock.minute>=self->screensaver_start_minute_ && clock.minute<self->screensaver_end_minute_
            : clock.minute>=self->screensaver_start_minute_ || clock.minute<self->screensaver_end_minute_);
    if(in_screensaver && self->screensaver_image_id_==SCREENSAVER_DEFAULT_ID &&
       !self->screensaver_builtin_ready_ && !self->screensaver_active_) {
        self->screensaver_active_=true;
        self->dashboard_next_due_us_=0;
        xSemaphoreGive(self->mutex_);
        ESP_LOGW(TAG,"Screen saver window entered without ready built-in frames; dashboard minute refresh paused");
        return DASHBOARD_REFRESH_MS;
    }
    if(in_screensaver && self->screensaver_image_id_ && !self->screensaver_active_) {
        if(self->busy_locked()) { xSemaphoreGive(self->mutex_); return DASHBOARD_BUSY_RETRY_MS; }
        Job saver{}; saver.operation=3; saver.id=self->screensaver_image_id_;
        if(xQueueSend(self->commits_,&saver,0)!=pdTRUE) { xSemaphoreGive(self->mutex_); return DASHBOARD_BUSY_RETRY_MS; }
        self->screensaver_active_=true; self->state_=SHOWING; self->operation_=3; self->job_id_=saver.id; self->error_=0;
        xSemaphoreGive(self->mutex_);
        ESP_LOGI(TAG,"Screen saver entered; dashboard minute refresh paused");
        return DASHBOARD_REFRESH_MS;
    }
    if(in_screensaver) { xSemaphoreGive(self->mutex_); return DASHBOARD_REFRESH_MS; }
    if(self->screensaver_active_) {
        if(self->busy_locked()) { xSemaphoreGive(self->mutex_); return DASHBOARD_BUSY_RETRY_MS; }
        Job first{}; first.operation=5; first.dashboard_first_frame=true;
        if(xQueueSend(self->commits_,&first,0)!=pdTRUE) { xSemaphoreGive(self->mutex_); return DASHBOARD_BUSY_RETRY_MS; }
        self->screensaver_active_=false; self->dashboard_boot_pending_=true;
        self->dashboard_next_due_us_=0; self->state_=WORKING; self->operation_=5; self->job_id_=0; self->error_=0;
        xSemaphoreGive(self->mutex_);
        ESP_LOGI(TAG,"Screen saver exited; dashboard first frame queued");
        return DASHBOARD_BUSY_RETRY_MS;
    }
    if(self->dashboard_schedule_day_<0 && clock.day>=0) self->dashboard_schedule_day_=clock.day;
    const bool midnight=dashboard_refresh_schedule::should_initialize_daily_gray(clock.day,self->dashboard_schedule_day_);
    const int64_t now=esp_timer_get_time();
    if(!midnight && now<self->dashboard_next_due_us_) {
        const uint32_t delay=uint32_t((self->dashboard_next_due_us_-now+999)/1000);
        xSemaphoreGive(self->mutex_); return std::min(delay,clock.delay_ms);
    }
    if(self->busy_locked()) { xSemaphoreGive(self->mutex_); return DASHBOARD_BUSY_RETRY_MS; }
    if(!self->dashboard_boot_pending_ && !self->dashboard_valid_) {
        self->dashboard_schedule_active_=false;
        xSemaphoreGive(self->mutex_); return COMPONENT_RUNTIME_NO_RESCHEDULE;
    }
    Job job{}; job.operation=5;
    job.dashboard_first_frame=self->dashboard_boot_pending_ || midnight;
    const bool queued=xQueueSend(self->commits_,&job,0)==pdTRUE;
    uint32_t delay=DASHBOARD_BUSY_RETRY_MS;
    if(queued) {
        self->state_=WORKING; self->operation_=5; self->job_id_=0; self->error_=0;
        if(!self->dashboard_boot_pending_) {
            delay=std::min(DASHBOARD_REFRESH_MS,clock.delay_ms);
        }
    }
    xSemaphoreGive(self->mutex_);
    if(queued && midnight) ESP_LOGI(TAG,"Dashboard local midnight first frame queued: zone=%s day=%ld",clock.zone,long(clock.day));
    return delay;
}

esp_err_t ImageReceiver::start_dashboard_refresh_schedule() {
    if(!ready()) return ESP_ERR_INVALID_STATE;
    if(get_work_mode_selection()!=WorkMode::Dashboard ||
       get_display_profile_selection()!=DisplayProfileSelection::Gdey075T7) return ESP_OK;
    bool present=false;
    const esp_err_t result=dashboard_layout::has_items(present);
    if(result!=ESP_OK || !present) return result;
    if(xSemaphoreTake(mutex_,pdMS_TO_TICKS(100))!=pdTRUE) return ESP_ERR_TIMEOUT;
    dashboard_boot_pending_=true;
    dashboard_frame_confirmed_=false;
    dashboard_config_stop_pending_.store(false,std::memory_order_release);
    dashboard_display_in_progress_=false;
    dashboard_next_due_us_=esp_timer_get_time();
    dashboard_schedule_day_=-1;
    const esp_err_t scheduled=component_runtime_register(dashboard_schedule_callback,this,DASHBOARD_BUSY_RETRY_MS,
        COMPONENT_EVENT_CONFIG_CHANGED|COMPONENT_EVENT_COMPONENT_CONFIG_COMMITTED|COMPONENT_EVENT_TIME_SYNCED);
    dashboard_schedule_active_=scheduled==ESP_OK;
    if(scheduled!=ESP_OK) dashboard_boot_pending_=false;
    xSemaphoreGive(mutex_);
    ESP_LOGI(TAG,"Dashboard boot first frame armed: waits for layout, synchronized current-day protected content and font readiness; live fields wait for minute checks");
    return scheduled;
}

esp_err_t ImageReceiver::set_dashboard_refresh_enabled(bool enabled) {
    if(!ready()) return ESP_ERR_INVALID_STATE;
    if(enabled) {
        const auto clock=dashboard_clock_boundary();
        if(get_work_mode_selection()!=WorkMode::Dashboard ||
           get_display_profile_selection()!=DisplayProfileSelection::Gdey075T7)
            return ESP_ERR_INVALID_STATE;
        bool layout_present=false;
        const esp_err_t layout_result=dashboard_layout::has_items(layout_present);
        if(layout_result!=ESP_OK || !layout_present) return ESP_ERR_INVALID_STATE;
        if(xSemaphoreTake(mutex_,pdMS_TO_TICKS(100))!=pdTRUE) return ESP_ERR_TIMEOUT;
        if(busy_locked()) { xSemaphoreGive(mutex_); return ESP_ERR_INVALID_STATE; }
        const bool was_active=dashboard_schedule_active_;
        const esp_err_t scheduled=component_runtime_register(dashboard_schedule_callback,this,
            std::min(DASHBOARD_REFRESH_MS,clock.delay_ms),COMPONENT_EVENT_CONFIG_CHANGED|COMPONENT_EVENT_COMPONENT_CONFIG_COMMITTED|COMPONENT_EVENT_TIME_SYNCED);
        if(scheduled!=ESP_OK) { xSemaphoreGive(mutex_); return scheduled; }
        Job job{}; job.operation=5; job.dashboard_first_frame=true;
        if(xQueueSend(commits_,&job,0)!=pdTRUE) {
            if(!was_active) component_runtime_unregister(dashboard_schedule_callback,this);
            xSemaphoreGive(mutex_); return ESP_ERR_NO_MEM;
        }
        dashboard_schedule_active_=true;
        dashboard_frame_confirmed_=false;
        dashboard_config_stop_pending_.store(false,std::memory_order_release);
        dashboard_display_in_progress_=false;
        dashboard_schedule_day_=clock.day;
        std::strncpy(dashboard_schedule_zone_,clock.zone,sizeof(dashboard_schedule_zone_)-1);
        dashboard_next_due_us_=0;
        dashboard_boot_pending_=false;
        state_=WORKING; operation_=5; job_id_=0; error_=0;
        xSemaphoreGive(mutex_);
        ESP_LOGI(TAG,"Dashboard first frame queued; MONO1 field checks every 60000ms, local midnight first frame enabled");
        return ESP_OK;
    }
    if(xSemaphoreTake(mutex_,pdMS_TO_TICKS(100))!=pdTRUE) return ESP_ERR_TIMEOUT;
    const bool was_active=dashboard_schedule_active_;
    dashboard_schedule_active_=false;
    dashboard_boot_pending_=false;
    xSemaphoreGive(mutex_);
    if(was_active) {
        const esp_err_t unregistered=component_runtime_unregister(dashboard_schedule_callback,this);
        if(unregistered!=ESP_OK && unregistered!=ESP_ERR_NOT_FOUND) return unregistered;
        ESP_LOGI(TAG,"Dashboard live rendering explicitly stopped; current display transaction, if any, may finish");
    }
    return ESP_OK;
}

bool ImageReceiver::ensure_dashboard_workset() {
    if(dashboard_ink_overlay_ && dashboard_baseline_ && dashboard_fields_ &&
       dashboard_work_fields_ && dashboard_protected_ && dashboard_confirmed_protected_) return true;
    constexpr uint32_t caps=MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT;
    const size_t field_bytes=DASHBOARD_FIELD_CAPACITY*sizeof(display_diff::Field);
    const size_t protected_bytes=DASHBOARD_PROTECTED_CAPACITY*sizeof(display_diff::Rect);
    const size_t bytes=2*display_diff::bytes+2*field_bytes+
        2*protected_bytes;
    const size_t largest=std::max({display_diff::bytes,field_bytes,protected_bytes});
    if(heap_caps_get_largest_free_block(caps)<largest ||
       heap_caps_get_free_size(caps)<bytes+256*1024) return false;
    dashboard_ink_overlay_=static_cast<uint8_t *>(heap_caps_calloc(1,display_diff::bytes,caps));
    dashboard_baseline_=static_cast<uint8_t *>(heap_caps_calloc(1,display_diff::bytes,caps));
    dashboard_fields_=static_cast<display_diff::Field *>(heap_caps_calloc(DASHBOARD_FIELD_CAPACITY,sizeof(display_diff::Field),caps));
    dashboard_work_fields_=static_cast<display_diff::Field *>(heap_caps_calloc(DASHBOARD_FIELD_CAPACITY,sizeof(display_diff::Field),caps));
    dashboard_protected_=static_cast<display_diff::Rect *>(heap_caps_calloc(DASHBOARD_PROTECTED_CAPACITY,sizeof(display_diff::Rect),caps));
    dashboard_confirmed_protected_=static_cast<display_diff::Rect *>(heap_caps_calloc(DASHBOARD_PROTECTED_CAPACITY,sizeof(display_diff::Rect),caps));
    if(!dashboard_ink_overlay_ || !dashboard_baseline_ || !dashboard_fields_ ||
       !dashboard_work_fields_ || !dashboard_protected_ || !dashboard_confirmed_protected_) {
        release_dashboard_workset(); return false;
    }
    dashboard_field_capacity_=DASHBOARD_FIELD_CAPACITY;
    return true;
}

void ImageReceiver::mark_dashboard_display_in_progress() {
    xSemaphoreTake(mutex_,portMAX_DELAY);
    dashboard_display_in_progress_=true;
    xSemaphoreGive(mutex_);
}

void ImageReceiver::release_dashboard_workset() {
    heap_caps_free(dashboard_ink_overlay_); dashboard_ink_overlay_=nullptr;
    heap_caps_free(dashboard_baseline_); dashboard_baseline_=nullptr;
    heap_caps_free(dashboard_fields_); dashboard_fields_=nullptr;
    heap_caps_free(dashboard_work_fields_); dashboard_work_fields_=nullptr;
    heap_caps_free(dashboard_protected_); dashboard_protected_=nullptr;
    heap_caps_free(dashboard_confirmed_protected_); dashboard_confirmed_protected_=nullptr;
    dashboard_field_capacity_=dashboard_field_count_=dashboard_protected_count_=0;
    dashboard_generation_=dashboard_layout_revision_=0; dashboard_valid_=false;
}

esp_err_t ImageReceiver::render_dashboard_frame(const dashboard_layout::Snapshot &layout,
        const dashboard_scene_renderer::Views &views,bool protected_only,size_t &field_count,
        size_t &protected_count,uint32_t &layout_revision) {
    layout_revision=layout.revision;
    esp_err_t result=ESP_OK;
    if(!dashboard_font_store::ready()) {
        result=dashboard_font_store::initialize();
        if(result!=ESP_OK) ESP_LOGE(TAG,"Dashboard font catalog init failed: %s",esp_err_to_name(result));
    }
    const auto *fonts=dashboard_font_store::catalog();
    if(result==ESP_OK && fonts) {
        dashboard_canvas::Canvas canvas{};
        canvas.gray2=buffer_; canvas.gray2_bytes=GDEY_IMAGE_BYTES;
        canvas.dynamic_only=dashboard_valid_ && !protected_only;
        canvas.local_mono_fallback=true;
        if (canvas.dynamic_only) {
            canvas.previous_mono=dashboard_baseline_;
            canvas.previous_fields=dashboard_fields_;
            canvas.previous_field_count=dashboard_field_count_;
        }
        canvas.fields=dashboard_work_fields_; canvas.field_capacity=dashboard_field_capacity_;
        canvas.protected_rects=dashboard_protected_; canvas.protected_capacity=DASHBOARD_PROTECTED_CAPACITY;
        canvas.u8g2_tiles=buffer_+DASHBOARD_MONO_OFFSET; canvas.u8g2_tile_bytes=display_diff::bytes;
        canvas.mono_overlay=dashboard_ink_overlay_;
        canvas.mono_overlay_bytes=display_diff::bytes;
        canvas.h5_pixel_font=dashboard_font_store::fusion_t12_data(canvas.h5_pixel_font_bytes);
        if (!canvas.h5_pixel_font) {
            ESP_LOGE(TAG,"Dashboard native Fusion T12 asset is missing or invalid");
            if (!canvas.dynamic_only) return ESP_ERR_INVALID_SIZE;
        }
        const bool ok=dashboard_scene_renderer::render(canvas,layout,views,*fonts,
            protected_only?dashboard_scene_renderer::Layer::ProtectedStatic:dashboard_scene_renderer::Layer::Complete);
        if(!ok) result=ESP_ERR_INVALID_STATE;
        else { field_count=canvas.field_count; protected_count=canvas.protected_count; }
    } else if(result==ESP_OK) {
        ESP_LOGE(TAG,"Dashboard render missing font catalog");
        result=ESP_ERR_INVALID_STATE;
    }
    return result;
}

namespace {
void gray2_to_mono(const uint8_t *gray,uint8_t *mono) {
    // msp_raster_export has already written the independent U8g2 ink mask to
    // this buffer. Add genuine black pixels from GRAY2 without erasing it.
    for(size_t pixel=0;pixel<800U*480U;++pixel) {
        const unsigned level=(gray[pixel>>2]>>(6U-unsigned(pixel&3U)*2U))&3U;
        if(level==0) mono[pixel>>3]|=uint8_t(0x80U>>(pixel&7U));
    }
}
void copy_mono_rect(uint8_t *destination,const uint8_t *source,display_diff::Rect rect) {
    for(unsigned y=rect.y;y<unsigned(rect.y)+rect.h;++y)
        for(unsigned x=rect.x/8;x<unsigned(rect.x+rect.w)/8;++x)
            destination[y*100+x]=source[y*100+x];
}
void add_timing(DisplayTiming &to,const DisplayTiming &from) {
    to.write_ms+=from.write_ms; to.waveform_ms+=from.waveform_ms; to.total_ms+=from.total_ms;
}
esp_err_t verify_dashboard_layout_revision(uint32_t expected) {
    uint32_t latest_revision=0;
    const esp_err_t result=component_config::get_layout_revision(latest_revision);
    if(result!=ESP_OK) return result;
    // Worker maps non-profile render errors to the generic display result;
    // INVALID_STATE is reserved for a work-mode/profile mismatch there.
    return latest_revision==expected ? ESP_OK : ESP_ERR_INVALID_SIZE;
}

}

esp_err_t ImageReceiver::apply_dashboard_pages(size_t old_count,size_t new_count,
        const display_diff::Rect *protected_rects,size_t protected_count,
        uint32_t expected_layout_revision,DisplayTiming &total_timing) {
    display_diff::FieldCursor cursor{};
    uint8_t *target=dashboard_ink_overlay_;
    gray2_to_mono(buffer_,target);
    if(!dashboard_mono_protection::restore(target,dashboard_baseline_,protected_rects,protected_count))
        return ESP_ERR_INVALID_SIZE;
    while(cursor.old_index<old_count || cursor.new_index<new_count) {
        const esp_err_t revision_result=verify_dashboard_layout_revision(expected_layout_revision);
        if(revision_result!=ESP_OK) {
            // Some earlier page may already be on glass. The next run must
            // rebuild a full baseline from the newly committed layout.
            dashboard_valid_=false;
            ESP_LOGW(TAG,"Dashboard layout changed during field pages; abandon remaining old-layout windows");
            return revision_result;
        }
        const size_t old_before=cursor.old_index,new_before=cursor.new_index;
        auto page=display_diff::field_windows_page(dashboard_baseline_,target,
            dashboard_fields_,old_count,dashboard_work_fields_,new_count,cursor,
            protected_rects,protected_count);
        if(!page.safe) { dashboard_valid_=false; return ESP_ERR_INVALID_STATE; }
        display_diff::consolidate_field_windows(page,dashboard_fields_,old_count,
            dashboard_work_fields_,new_count,protected_rects,protected_count);
        if(page.count) {
            uint32_t next=0; DisplayTiming timing{};
            mark_dashboard_display_in_progress();
            const esp_err_t result=display_mono_demo(dashboard_baseline_,target,page,false,
                dashboard_generation_,next,timing);
            if(result!=ESP_OK) { dashboard_valid_=false; return result; }
            for(size_t i=0;i<page.count;++i) copy_mono_rect(dashboard_baseline_,target,page.rects[i]);
            dashboard_generation_=next; add_timing(total_timing,timing);
        }
        if(cursor.old_index==old_before && cursor.new_index==new_before) {
            dashboard_valid_=false; return ESP_ERR_INVALID_SIZE;
        }
    }
    std::memcpy(dashboard_fields_,dashboard_work_fields_,new_count*sizeof(display_diff::Field));
    dashboard_field_count_=new_count;
    dashboard_protected_count_=protected_count;
    dashboard_layout_revision_=new_count?dashboard_work_fields_[0].layout_revision:dashboard_layout_revision_;
    return ESP_OK;
}

esp_err_t ImageReceiver::run_dashboard_refresh(const Job &job) {
    if(xSemaphoreTake(mutex_,pdMS_TO_TICKS(100))!=pdTRUE) return ESP_ERR_TIMEOUT;
    const bool runtime_enabled=dashboard_schedule_active_;
    xSemaphoreGive(mutex_);
    if(!runtime_enabled) {
        ESP_LOGI(TAG,"Dashboard render skipped: runtime is not active");
        return ESP_ERR_INVALID_STATE;
    }
    if(get_work_mode_selection()!=WorkMode::Dashboard ||
       get_display_profile_selection()!=DisplayProfileSelection::Gdey075T7) return ESP_ERR_INVALID_STATE;
    constexpr uint32_t layout_caps=MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT;
    auto *layout_storage=static_cast<dashboard_layout::Snapshot *>(
        heap_caps_calloc(1,sizeof(dashboard_layout::Snapshot),layout_caps));
    if(!layout_storage) return ESP_ERR_NO_MEM;
    struct LayoutRelease {
        dashboard_layout::Snapshot *snapshot;
        ~LayoutRelease(){heap_caps_free(snapshot);}
    } layout_release{layout_storage};
    dashboard_layout::Snapshot &layout=*layout_storage;
    esp_err_t result=dashboard_layout::copy_snapshot(layout);
    if(result!=ESP_OK) return result;
    if(!layout.count && layout.schema==0 && layout.revision==0) {
        ESP_LOGI(TAG,"Dashboard refresh skipped: no dashboard layout has been saved"); return ESP_OK;
    }
    // All visual layers in one staged transaction must describe the same
    // instant. Holding this bounded PSRAM snapshot across the 5/10 s phase
    // gates prevents data arriving mid-frame from mixing old protected text
    // with new ordinary fields.
    dashboard_scene_data::Capture snapshot{};
    result=dashboard_scene_data::capture(layout,snapshot,dashboard_valid_ && !job.dashboard_first_frame);
    if(result!=ESP_OK) {
        dashboard_scene_data::release(snapshot);
        if(job.dashboard_first_frame &&
           (result==ESP_ERR_NOT_FOUND || result==ESP_ERR_TIMEOUT || result==ESP_ERR_INVALID_SIZE)) {
            ESP_LOGI(TAG,"Dashboard first frame waiting: protected-layer inputs are not captured yet (%s); no panel I/O",
                esp_err_to_name(result));
            return ESP_ERR_NOT_FINISHED;
        }
        ESP_LOGE(TAG,"Dashboard render capture failed: %s layout_count=%u revision=%lu",
            esp_err_to_name(result),unsigned(layout.count),static_cast<unsigned long>(layout.revision));
        return result;
    }
    struct SnapshotRelease {
        dashboard_scene_data::Capture &snapshot;
        ~SnapshotRelease() { dashboard_scene_data::release(snapshot); }
    } snapshot_release{snapshot};
    // Retry software rendering only. No panel transaction is repeated here;
    // retain the captured snapshot and atlas until this bounded operation ends.
    const auto render_complete_with_retry = [&](size_t &fields, size_t &protected_count,
            uint32_t &revision) -> esp_err_t {
        esp_err_t render_result=ESP_FAIL;
        for (unsigned attempt=0; attempt<4; ++attempt) {
            if (attempt) {
                ESP_LOGW(TAG,"Dashboard software render retry %u/3 after 5000ms",attempt);
                vTaskDelay(pdMS_TO_TICKS(5000));
                if (xSemaphoreTake(mutex_,pdMS_TO_TICKS(100))!=pdTRUE) return ESP_ERR_TIMEOUT;
                const bool active=dashboard_schedule_active_;
                xSemaphoreGive(mutex_);
                if (!active || get_work_mode_selection()!=WorkMode::Dashboard ||
                    get_display_profile_selection()!=DisplayProfileSelection::Gdey075T7)
                    return ESP_ERR_INVALID_STATE;
                const esp_err_t layout_result=verify_dashboard_layout_revision(layout.revision);
                if (layout_result!=ESP_OK) return layout_result;
            }
            fields=0; protected_count=0; revision=layout.revision;
            render_result=render_dashboard_frame(layout,snapshot.views,false,fields,protected_count,
                revision);
            if (render_result==ESP_OK && fields<=DASHBOARD_FIELD_CAPACITY &&
                protected_count<=DASHBOARD_PROTECTED_CAPACITY && revision==layout.revision) return ESP_OK;
            if (render_result==ESP_OK) render_result=ESP_ERR_INVALID_SIZE;
        }
        return render_result;
    };
    result=verify_dashboard_layout_revision(layout.revision);
    if(result!=ESP_OK) {
        ESP_LOGI(TAG,"Dashboard layout changed during data capture; discard stale render before panel I/O");
        return result;
    }
    if(job.dashboard_first_frame) {
        const bool protected_ready=dashboard_data_readiness::protected_frame_ready(
            layout,snapshot.views,time_service_is_synchronized());
        if(!protected_ready) {
            ESP_LOGI(TAG,"Dashboard first frame waiting: layout/time/day-fixed protected content is not ready; no panel I/O");
            return ESP_ERR_NOT_FINISHED;
        }
        ESP_LOGI(TAG,"Dashboard first frame prerequisites ready: layout, dividers, synchronized date and protected content");
    }
    if(!ensure_dashboard_workset()) return ESP_ERR_NO_MEM;
    if(job.dashboard_first_frame) {
        dashboard_valid_=false;
    }
    const auto draw_mono_first_frame=[&]() -> esp_err_t {
        // Render both sets of fields with the bundled local fonts.
        // Build the complete target before any panel transaction.
        dashboard_valid_=false;
        size_t fields=0,protected_count=0; uint32_t revision=layout.revision;
        esp_err_t local_result=render_dashboard_frame(layout,snapshot.views,true,
            fields,protected_count,revision);
        if(local_result!=ESP_OK || revision!=layout.revision ||
           fields>DASHBOARD_FIELD_CAPACITY || protected_count>DASHBOARD_PROTECTED_CAPACITY)
            return local_result!=ESP_OK?local_result:ESP_ERR_INVALID_SIZE;
        const auto add_mono=[](const uint8_t *gray,uint8_t *ink) {
            for(size_t pixel=0;pixel<800U*480U;++pixel) {
                const unsigned level=(gray[pixel>>2]>>(6U-unsigned(pixel&3U)*2U))&3U;
                if(level<2) ink[pixel>>3]|=uint8_t(0x80U>>(pixel&7U));
            }
        };
        add_mono(buffer_,dashboard_ink_overlay_);
        // Baseline is invalid until the new full MONO1 transaction succeeds.
        std::memcpy(dashboard_baseline_,dashboard_ink_overlay_,display_diff::bytes);
        local_result=render_complete_with_retry(fields,protected_count,revision);
        if(local_result!=ESP_OK || revision!=layout.revision ||
           fields>DASHBOARD_FIELD_CAPACITY || protected_count>DASHBOARD_PROTECTED_CAPACITY)
            return local_result!=ESP_OK?local_result:ESP_ERR_INVALID_SIZE;
        add_mono(buffer_,dashboard_ink_overlay_);
        for(size_t i=0;i<display_diff::bytes;++i)
            dashboard_baseline_[i]|=dashboard_ink_overlay_[i];
        local_result=verify_dashboard_layout_revision(layout.revision);
        if(local_result!=ESP_OK) return local_result;
        display_diff::Windows window{};
        window.count=1; window.rects[0]={0,0,800,480};
        uint32_t generation=0; DisplayTiming timing{};
        mark_dashboard_display_in_progress();
        local_result=display_mono_demo(nullptr,dashboard_baseline_,window,true,0,
            generation,timing);
        ESP_LOGI(TAG,"Dashboard local-font MONO1 first frame: result=%s fields=%u total_ms=%lu",
            esp_err_to_name(local_result),unsigned(fields),static_cast<unsigned long>(timing.total_ms));
        if(local_result!=ESP_OK) return local_result;
        dashboard_generation_=generation;
        dashboard_layout_revision_=layout.revision;
        std::memcpy(dashboard_fields_,dashboard_work_fields_,fields*sizeof(display_diff::Field));
        dashboard_field_count_=fields;
        std::memcpy(dashboard_confirmed_protected_,dashboard_protected_,
            protected_count*sizeof(display_diff::Rect));
        dashboard_protected_count_=protected_count;
        dashboard_valid_=true;
        return ESP_OK;
    };
    if(dashboard_valid_) {
        // A changed layout or display generation requires a new first frame.
        if(!display_baseline_current(dashboard_generation_) || dashboard_layout_revision_!=layout.revision)
            return ESP_ERR_INVALID_STATE;
        size_t fields=0,protected_count=0;uint32_t revision=layout.revision;
        result=render_complete_with_retry(fields,protected_count,revision);
        if(result!=ESP_OK || fields>DASHBOARD_FIELD_CAPACITY || revision!=layout.revision)
            return result!=ESP_OK?result:ESP_ERR_INVALID_SIZE;
        // render_dashboard_frame replaces the working protection geometry.
        // Use the geometry confirmed with the first frame.
        DisplayTiming timing{};
        result=apply_dashboard_pages(dashboard_field_count_,fields,dashboard_confirmed_protected_,
            dashboard_protected_count_,layout.revision,timing);
        ESP_LOGI(TAG,"Dashboard minute fields: result=%s write_ms=%lu waveform_ms=%lu total_ms=%lu",
            esp_err_to_name(result),static_cast<unsigned long>(timing.write_ms),
            static_cast<unsigned long>(timing.waveform_ms),static_cast<unsigned long>(timing.total_ms));
        return result;
    }
    return draw_mono_first_frame();

}
#if CONFIG_MSP_ENABLE_FAULT_INJECTION_SELFTEST
void image_receiver_fault_inject_once(ImageReceiverInitFailPoint fail_point) {
    init_fail_point = fail_point;
}
bool image_receiver_fault_test_resources_clean(const ImageReceiver &receiver) {
    return receiver.fault_test_resources_clean();
}
#endif
esp_err_t ImageReceiver::create_endpoints() {
    if(!ready()) return ESP_ERR_INVALID_STATE;
    for(const char*name:{"img-ctrl","img-data","img-library"}) { const esp_err_t r=wifi_prov_mgr_endpoint_create(name); if(r!=ESP_OK) return r; }
    return ESP_OK;
}
esp_err_t ImageReceiver::register_endpoints() {
    if(!ready()) return ESP_ERR_INVALID_STATE;
    esp_err_t r=wifi_prov_mgr_endpoint_register("img-ctrl",control_handler,this);
    if(r==ESP_OK) r=wifi_prov_mgr_endpoint_register("img-data",data_handler,this);
    if(r==ESP_OK) r=wifi_prov_mgr_endpoint_register("img-library",library_handler,this);
    return r;
}
esp_err_t ImageReceiver::start_preview_server() {
    if(preview_server_) return ESP_OK;
    httpd_config_t config=HTTPD_DEFAULT_CONFIG();
    config.max_open_sockets=2; config.max_uri_handlers=PREVIEW_HTTP_URI_HANDLER_CAPACITY; config.stack_size=6144;
    esp_err_t r=httpd_start(&preview_server_,&config);
    if(r!=ESP_OK) return r;
    httpd_uri_t uri{}; uri.uri="/image-preview"; uri.method=HTTP_GET;
    uri.handler=preview_handler; uri.user_ctx=this;
    r=httpd_register_uri_handler(preview_server_,&uri);
    if(r!=ESP_OK) { httpd_stop(preview_server_); preview_server_=nullptr; return r; }
    uri={}; uri.uri="/image-upload"; uri.method=HTTP_POST; uri.handler=upload_handler; uri.user_ctx=this;
    r=httpd_register_uri_handler(preview_server_,&uri);
    if(r!=ESP_OK) { httpd_stop(preview_server_); preview_server_=nullptr; }
    if(r==ESP_OK) r=register_weather_http_handlers(preview_server_);
    if(r!=ESP_OK) { httpd_stop(preview_server_); preview_server_=nullptr; }
    if(r==ESP_OK) {
        const esp_err_t ai_result=register_ai_usage_http_handlers(preview_server_);
        if(ai_result!=ESP_OK)
            ESP_LOGW(TAG,"Optional AI usage HTTP routes unavailable: %s; shared preview server remains active",
                     esp_err_to_name(ai_result));
    }
    bool component_config_ready=false;
    if(r==ESP_OK) {
        const esp_err_t config_result=register_component_config_http_handler(preview_server_);
        component_config_ready=config_result==ESP_OK;
        if(!component_config_ready)
            ESP_LOGW(TAG,"Optional component config HTTP route unavailable: %s; shared preview server remains active",
                     esp_err_to_name(config_result));
    }
    if(r==ESP_OK)
        ESP_LOGI(TAG,"Preview HTTP server ready: uri_handlers=%u core_routes=%u optional_ai_routes=%u optional_component_config=%u",
                 static_cast<unsigned>(config.max_uri_handlers),
                 static_cast<unsigned>(IMAGE_PREVIEW_HTTP_URI_HANDLER_COUNT + QWEATHER_HTTP_URI_HANDLER_COUNT),
                 static_cast<unsigned>(AI_USAGE_HTTP_URI_HANDLER_COUNT),
                 static_cast<unsigned>(component_config_ready ? COMPONENT_CONFIG_HTTP_URI_HANDLER_COUNT : 0));
    return r;
}
esp_err_t ImageReceiver::preview_ticket(uint32_t id,uint8_t **output,ssize_t *length) {
    // Called only by the owner-authorized, encrypted BLE library endpoint.
    const int slot=find_locked(id);
    esp_netif_ip_info_t info{};
    auto *netif=esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    if(slot<0 || !preview_server_ || !netif || esp_netif_get_ip_info(netif,&info)!=ESP_OK || !info.ip.addr)
        return ESP_ERR_INVALID_STATE;
    const Entry &entry=entries_[slot];
    uint8_t random[16]; esp_fill_random(random,sizeof(random));
    for(size_t i=0;i<16;++i) snprintf(preview_token_+i*2,3,"%02x",random[i]);
    esp_fill_random(preview_key_,sizeof(preview_key_)); esp_fill_random(preview_iv_,sizeof(preview_iv_));
    char key[65]{},iv[25]{},digest[65]{};
    for(size_t i=0;i<32;++i) { snprintf(key+i*2,3,"%02x",preview_key_[i]); snprintf(digest+i*2,3,"%02x",entry.digest[i]); }
    for(size_t i=0;i<12;++i) snprintf(iv+i*2,3,"%02x",preview_iv_[i]);
    preview_id_=id; preview_expires_=esp_timer_get_time()+15*1000000LL;
    char json[400];
    const int n=snprintf(json,sizeof(json),"{\"version\":1,\"id\":%lu,\"ip\":\"" IPSTR "\",\"token\":\"%s\",\"key\":\"%s\",\"iv\":\"%s\",\"digest\":\"%s\",\"width\":%u,\"height\":%u,\"format\":%u,\"bytes\":%lu}",
        static_cast<unsigned long>(id),IP2STR(&info.ip),preview_token_,key,iv,digest,entry.width,entry.height,entry.format,
        static_cast<unsigned long>(entry.bytes));
    if(n<0 || n>=int(sizeof(json))) return ESP_ERR_INVALID_SIZE;
    *output=reinterpret_cast<uint8_t *>(strdup(json)); *length=*output?n:0;
    mbedtls_platform_zeroize(key,sizeof(key)); mbedtls_platform_zeroize(json,sizeof(json));
    return *output?ESP_OK:ESP_ERR_NO_MEM;
}
esp_err_t ImageReceiver::preview_handler(httpd_req_t *request) {
    auto *self=static_cast<ImageReceiver *>(request->user_ctx);
    char token[33]{};
    if(httpd_req_get_hdr_value_str(request,"X-MSP-Ticket",token,sizeof(token))!=ESP_OK)
        return httpd_resp_send_err(request,HTTPD_403_FORBIDDEN,"Ticket required");
    if(xSemaphoreTake(self->mutex_,pdMS_TO_TICKS(100))!=pdTRUE)
        return httpd_resp_send_err(request,HTTPD_500_INTERNAL_SERVER_ERROR,"Busy");
    unsigned difference=0; for(size_t i=0;i<32;++i) difference|=token[i]^self->preview_token_[i];
    const int slot=self->find_locked(self->preview_id_);
    if(difference || strlen(token)!=32 || !self->preview_token_[0] || esp_timer_get_time()>self->preview_expires_ || slot<0) {
        xSemaphoreGive(self->mutex_); return httpd_resp_send_err(request,HTTPD_403_FORBIDDEN,"Expired ticket");
    }
    self->preview_token_[0]=0; // Single use. No image or key is available anonymously.
    const uint32_t image_bytes=self->entries_[slot].bytes;
    auto *bytes=static_cast<uint8_t *>(heap_caps_malloc(image_bytes+16,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT));
    esp_err_t result=bytes?esp_partition_read(self->partition_,slot*SLOT_BYTES+HEADER_BYTES,bytes,image_bytes):ESP_ERR_NO_MEM;
    mbedtls_gcm_context gcm; mbedtls_gcm_init(&gcm);
    if(result==ESP_OK && (mbedtls_gcm_setkey(&gcm,MBEDTLS_CIPHER_ID_AES,self->preview_key_,256)!=0 ||
       mbedtls_gcm_crypt_and_tag(&gcm,MBEDTLS_GCM_ENCRYPT,image_bytes,self->preview_iv_,12,nullptr,0,bytes,bytes,16,bytes+image_bytes)!=0)) result=ESP_FAIL;
    mbedtls_gcm_free(&gcm); mbedtls_platform_zeroize(self->preview_key_,32);
    xSemaphoreGive(self->mutex_);
    if(result==ESP_OK) {
        httpd_resp_set_type(request,"application/octet-stream"); httpd_resp_set_hdr(request,"Cache-Control","no-store");
        result=httpd_resp_send(request,reinterpret_cast<char *>(bytes),image_bytes+16);
    } else httpd_resp_send_err(request,HTTPD_500_INTERNAL_SERVER_ERROR,"Read failed");
    if(bytes) { mbedtls_platform_zeroize(bytes,image_bytes+16); free(bytes); }
    return result;
}
esp_err_t ImageReceiver::upload_handler(httpd_req_t *request) {
    auto *self=static_cast<ImageReceiver *>(request->user_ctx);
    char token[33]{};
    if(request->content_len<=0 || request->content_len>MAX_IMAGE_BYTES || httpd_req_get_hdr_value_len(request,"X-MSP-Ticket")!=32 ||
       httpd_req_get_hdr_value_str(request,"X-MSP-Ticket",token,sizeof(token))!=ESP_OK)
        return httpd_resp_send_err(request,HTTPD_400_BAD_REQUEST,"Invalid upload request");
    if(xSemaphoreTake(self->mutex_,pdMS_TO_TICKS(100))!=pdTRUE)
        return httpd_resp_send_err(request,HTTPD_500_INTERNAL_SERVER_ERROR,"Busy");
    unsigned difference=0; for(size_t i=0;i<32;++i) difference|=token[i]^self->upload_token_[i];
    if(difference || !self->upload_token_[0]) {
        xSemaphoreGive(self->mutex_);
        return httpd_resp_send_err(request,HTTPD_403_FORBIDDEN,"Invalid upload ticket");
    }
    if(esp_timer_get_time()>self->upload_expires_) {
        self->upload_token_[0]=0; xSemaphoreGive(self->mutex_);
        return httpd_resp_send_err(request,HTTPD_403_FORBIDDEN,"Expired upload ticket");
    }
    if(request->content_len!=self->upload_bytes_) {
        self->upload_token_[0]=0; xSemaphoreGive(self->mutex_);
        return httpd_resp_send_err(request,HTTPD_400_BAD_REQUEST,"Image size does not match upload ticket");
    }
    if(self->busy_locked() || self->count_locked()>=CAPACITY) {
        self->upload_token_[0]=0; xSemaphoreGive(self->mutex_);
        return httpd_resp_send_err(request,HTTPD_500_INTERNAL_SERVER_ERROR,"Image store busy or full");
    }
    self->expected_width_=self->upload_width_; self->expected_height_=self->upload_height_;
    self->expected_format_=self->upload_format_; self->expected_bytes_=self->upload_bytes_;
    self->upload_token_[0]=0; self->state_=RECEIVING; self->operation_=1;
    self->error_=0; self->received_=0; self->wifi_upload_active_=true;
    xSemaphoreGive(self->mutex_);

    size_t offset=0;
    while(offset<self->expected_bytes_) {
        const size_t want=std::min<size_t>(4096,self->expected_bytes_-offset);
        const int count=httpd_req_recv(request,reinterpret_cast<char *>(self->buffer_+offset),want);
        if(count<=0) {
            xSemaphoreTake(self->mutex_,portMAX_DELAY);
            self->state_=IDLE; self->operation_=0; self->received_=0; self->error_=0; self->wifi_upload_active_=false;
            xSemaphoreGive(self->mutex_);
            return httpd_resp_send_err(request,HTTPD_400_BAD_REQUEST,"Incomplete image frame");
        }
        offset+=static_cast<size_t>(count);
    }
    Job job{};
    xSemaphoreTake(self->mutex_,portMAX_DELAY);
    job.operation=1; job.id=self->allocate_id_locked(); job.sequence=self->sequence_+1;
    job.width=self->expected_width_; job.height=self->expected_height_; job.format=self->expected_format_; job.bytes=self->expected_bytes_;
    memcpy(job.digest,self->upload_digest_,sizeof(job.digest)); memcpy(job.name,self->pending_name_,sizeof(job.name));
    self->state_=WORKING; self->job_id_=job.id; self->error_=0; self->received_=self->expected_bytes_;
    self->wifi_upload_active_=false;
    const bool queued=xQueueSend(self->commits_,&job,0)==pdTRUE;
    if(!queued) { self->state_=FAILED; self->error_=RESULT_BUSY; }
    xSemaphoreGive(self->mutex_);
    if(!queued) return httpd_resp_send_err(request,HTTPD_500_INTERNAL_SERVER_ERROR,"Image queue busy");
    char body[48]; snprintf(body,sizeof(body),"{\"accepted\":true,\"id\":%" PRIu32 "}",job.id);
    ESP_LOGI(TAG,"Wi-Fi image upload accepted bytes=%" PRIu32 " format=%u id=%" PRIu32,job.bytes,job.format,job.id);
    httpd_resp_set_status(request,"202 Accepted");
    httpd_resp_set_type(request,"application/json");
    httpd_resp_set_hdr(request,"Cache-Control","no-store");
    return httpd_resp_sendstr(request,body);
}
void ImageReceiver::abort_incomplete() {
    if(mutex_ && xSemaphoreTake(mutex_,pdMS_TO_TICKS(50))==pdTRUE) {
        if(state_==RECEIVING && !wifi_upload_active_) { state_=IDLE; received_=0; error_=0; operation_=0; }
        if(!wifi_upload_active_) upload_token_[0]=0;
        preview_token_[0]=0; mbedtls_platform_zeroize(preview_key_,32);
        xSemaphoreGive(mutex_);
    }
}

esp_err_t ImageReceiver::control_handler(uint32_t,const uint8_t *input,ssize_t length,uint8_t **output,ssize_t *out_length,void *context) {
    auto*self=static_cast<ImageReceiver *>(context);
    if(!self || !input || length<1 || !output || !out_length || xSemaphoreTake(self->mutex_,pdMS_TO_TICKS(100))!=pdTRUE) return ESP_ERR_INVALID_ARG;
    uint8_t result=RESULT_OK; const uint8_t op=input[0];
    if(op==1) {
        const uint16_t width=length==42?u16(input+1):0, height=length==42?u16(input+3):0;
        const uint16_t format=length==42?input[5]:0; const uint32_t bytes=length==42?u32(input+6):0;
        if(length!=42 || !valid_image_spec(width,height,format,bytes)) result=RESULT_INVALID;
        else if(!image_format_matches_selection(format)) result=RESULT_PROFILE;
        else if(self->busy_locked()) result=RESULT_BUSY;
        else if(self->count_locked()>=CAPACITY) result=RESULT_FULL;
        else {
            self->received_=0; self->expected_bytes_=bytes; self->expected_width_=width;
            self->expected_height_=height; self->expected_format_=format;
            self->upload_token_[0]=0; memcpy(self->expected_digest_,input+10,32);
            self->error_=0; self->operation_=1; self->state_=RECEIVING;
        }
    } else if(op==2) {
        if(length!=1 || self->state_!=RECEIVING || !self->expected_bytes_ || self->received_!=self->expected_bytes_) result=RESULT_INVALID;
        else if(self->count_locked()>=CAPACITY) result=RESULT_FULL;
        else {
            Job job{}; job.operation=1; job.id=self->allocate_id_locked(); job.sequence=self->sequence_+1;
            job.width=self->expected_width_; job.height=self->expected_height_; job.format=self->expected_format_; job.bytes=self->expected_bytes_;
            memcpy(job.digest,self->expected_digest_,32); memcpy(job.name,self->pending_name_,64);
            self->state_=WORKING; self->operation_=1; self->job_id_=job.id; self->error_=0;
            if(xQueueSend(self->commits_,&job,0)!=pdTRUE) { self->state_=FAILED; self->error_=RESULT_BUSY; result=RESULT_BUSY; }
        }
    } else if(op==3) {
        if(length!=1 || self->state_!=RECEIVING) result=RESULT_INVALID;
        else { self->state_=IDLE; self->received_=0; self->error_=0; }
    } else if(op!=4 || length!=1) result=RESULT_INVALID;
    if(result==RESULT_OK && self->state_==FAILED) result=self->error_;
    const uint8_t state=self->state_; const uint32_t offset=self->received_;
    xSemaphoreGive(self->mutex_); response(result,state,offset,output,out_length);
    return *output?ESP_OK:ESP_ERR_NO_MEM;
}
esp_err_t ImageReceiver::data_handler(uint32_t,const uint8_t *input,ssize_t length,uint8_t **output,ssize_t *out_length,void *context) {
    auto*self=static_cast<ImageReceiver *>(context);
    if(!self || !input || length<5 || length>ssize_t(4+MAX_PACKET) || !output || !out_length ||
       xSemaphoreTake(self->mutex_,pdMS_TO_TICKS(100))!=pdTRUE) return ESP_ERR_INVALID_ARG;
    uint8_t result=RESULT_OK; const uint32_t offset=u32(input),count=length-4;
    if(self->state_!=RECEIVING) result=RESULT_BUSY;
    else if(!self->expected_bytes_ || offset!=self->received_ || count>self->expected_bytes_-self->received_) result=RESULT_INVALID;
    else { memcpy(self->buffer_+offset,input+4,count); self->received_+=count; }
    const uint8_t state=self->state_; const uint32_t next=self->received_;
    xSemaphoreGive(self->mutex_); response(result,state,next,output,out_length);
    return *output?ESP_OK:ESP_ERR_NO_MEM;
}

esp_err_t ImageReceiver::library_handler(uint32_t,const uint8_t *input,ssize_t length,uint8_t **output,ssize_t *out_length,void *context) {
    auto*self=static_cast<ImageReceiver *>(context);
    if(!self || !input || length<2 || length>384 || !output || !out_length) return ESP_ERR_INVALID_ARG;
    *output=nullptr; *out_length=0;
    cJSON *request=cJSON_ParseWithLength(reinterpret_cast<const char *>(input),length);
    if(!request) return ESP_ERR_INVALID_ARG;
    const cJSON *op=cJSON_GetObjectItemCaseSensitive(request,"op");
    if(!cJSON_IsString(op)) { cJSON_Delete(request); return ESP_ERR_INVALID_ARG; }
    if(strcmp(op->valuestring,"dashboard-render")==0) {
        const cJSON *enabled=cJSON_GetObjectItemCaseSensitive(request,"enabled");
        const bool valid=cJSON_IsBool(enabled);
        esp_err_t action_result=valid?ESP_OK:ESP_ERR_INVALID_ARG;
        if(action_result==ESP_OK) action_result=self->set_dashboard_refresh_enabled(cJSON_IsTrue(enabled));
        cJSON_Delete(request);
        if(xSemaphoreTake(self->mutex_,pdMS_TO_TICKS(100))!=pdTRUE) return ESP_ERR_TIMEOUT;
        cJSON *root=cJSON_CreateObject();
        if(!root) { xSemaphoreGive(self->mutex_); return ESP_ERR_NO_MEM; }
        const bool ok=cJSON_AddBoolToObject(root,"ok",action_result==ESP_OK) &&
            cJSON_AddBoolToObject(root,"dashboardRunning",self->dashboard_schedule_active_) &&
            cJSON_AddBoolToObject(root,"dashboardRefreshing",self->dashboard_display_in_progress_ ||
                (self->dashboard_schedule_active_ && self->dashboard_frame_confirmed_)) &&
            cJSON_AddNumberToObject(root,"error",action_result);
        char *json=ok?cJSON_PrintUnformatted(root):nullptr;
        cJSON_Delete(root);
        xSemaphoreGive(self->mutex_);
        if(!json) return ESP_ERR_NO_MEM;
        *output=reinterpret_cast<uint8_t *>(json); *out_length=strlen(json);
        return ESP_OK;
    }
    if(strcmp(op->valuestring,"screensaver-config")==0) {
        const cJSON *start=cJSON_GetObjectItemCaseSensitive(request,"start");
        const cJSON *end=cJSON_GetObjectItemCaseSensitive(request,"end");
        const cJSON *image=cJSON_GetObjectItemCaseSensitive(request,"imageId");
        const cJSON *enabled=cJSON_GetObjectItemCaseSensitive(request,"enabled");
        esp_err_t config_result=ESP_OK;
        if(start || end || image || enabled) {
            if(!cJSON_IsNumber(start)||!cJSON_IsNumber(end)||!cJSON_IsNumber(image)||!cJSON_IsBool(enabled)||
               start->valuedouble<0||start->valuedouble>=1440||std::floor(start->valuedouble)!=start->valuedouble||
               end->valuedouble<0||end->valuedouble>=1440||std::floor(end->valuedouble)!=end->valuedouble||
               start->valueint==end->valueint||image->valuedouble<0||image->valuedouble>UINT32_MAX||
               std::floor(image->valuedouble)!=image->valuedouble) config_result=ESP_ERR_INVALID_ARG;
            else {
                ScreenSaverRecord saver{uint16_t(start->valueint),uint16_t(end->valueint),uint32_t(image->valuedouble),uint8_t(cJSON_IsTrue(enabled))};
                if(saver.enabled && !saver.image_id) config_result=ESP_ERR_INVALID_ARG;
                if(config_result==ESP_OK && saver.enabled && saver.image_id==SCREENSAVER_DEFAULT_ID &&
                   get_display_profile_selection()!=DisplayProfileSelection::Gdey075T7) config_result=ESP_ERR_INVALID_STATE;
                if(config_result==ESP_OK && saver.enabled && saver.image_id==SCREENSAVER_DEFAULT_ID &&
                   !self->screensaver_builtin_ready_) config_result=ESP_ERR_NOT_FOUND;
                if(config_result==ESP_OK && saver.enabled) {
                    char clock_id[dashboard_layout::id_capacity]{};
                    ClockDateConfig clock_config{}; ClockDateSnapshot clock_snapshot{}; bool clock_found=false;
                    const esp_err_t clock_result=dashboard_layout::copy_clock_id(clock_id)==ESP_OK && clock_id[0]
                        ?clock_date_component_get(clock_id,clock_config,clock_snapshot,clock_found):ESP_ERR_NOT_FOUND;
                    if(!clock_found || (clock_result!=ESP_OK && clock_result!=ESP_ERR_NOT_FINISHED) || !clock_config.time_zone[0]) config_result=ESP_ERR_INVALID_STATE;
                }
                bool image_exists=true;
                if(config_result==ESP_OK && saver.image_id && saver.image_id!=SCREENSAVER_DEFAULT_ID) {
                    if(xSemaphoreTake(self->mutex_,pdMS_TO_TICKS(100))!=pdTRUE) config_result=ESP_ERR_TIMEOUT;
                    else { image_exists=self->find_locked(saver.image_id)>=0; xSemaphoreGive(self->mutex_); }
                }
                nvs_handle_t saver_handle{};
                if(config_result==ESP_OK && !image_exists) config_result=ESP_ERR_NOT_FOUND;
                if(config_result==ESP_OK && saver.image_id && saver.image_id!=SCREENSAVER_DEFAULT_ID) {
                    if(xSemaphoreTake(self->mutex_,pdMS_TO_TICKS(100))!=pdTRUE) config_result=ESP_ERR_TIMEOUT;
                    else { const int slot=self->find_locked(saver.image_id); if(slot<0 || !image_format_matches_selection(self->entries_[slot].format)) config_result=ESP_ERR_INVALID_STATE; xSemaphoreGive(self->mutex_); }
                }
                if(config_result==ESP_OK && nvs_open("display",NVS_READWRITE,&saver_handle)!=ESP_OK) config_result=ESP_FAIL;
                if(config_result==ESP_OK) {
                    config_result=nvs_set_blob(saver_handle,"screensaver",&saver,sizeof(saver));
                    if(config_result==ESP_OK) config_result=nvs_commit(saver_handle);
                    nvs_close(saver_handle);
                    if(config_result==ESP_OK && xSemaphoreTake(self->mutex_,pdMS_TO_TICKS(100))==pdTRUE) {
                        self->screensaver_enabled_=saver.enabled!=0; self->screensaver_start_minute_=saver.start_minute;
                        self->screensaver_end_minute_=saver.end_minute; self->screensaver_image_id_=saver.image_id;
                        xSemaphoreGive(self->mutex_);
                    }
                }
            }
        }
        cJSON_Delete(request);
        const bool clock_ready=dashboard_clock_boundary().clock_configured;
        if(xSemaphoreTake(self->mutex_,pdMS_TO_TICKS(100))!=pdTRUE) return ESP_ERR_TIMEOUT;
        cJSON *root=cJSON_CreateObject();
        if(!root) { xSemaphoreGive(self->mutex_); return ESP_ERR_NO_MEM; }
        const bool ok=cJSON_AddNumberToObject(root,"version",1)&&cJSON_AddNumberToObject(root,"capacity",CAPACITY)&&
            cJSON_AddNumberToObject(root,"count",self->count_locked())&&cJSON_AddNumberToObject(root,"revision",self->revision_)&&
            cJSON_AddNumberToObject(root,"state",self->state_)&&cJSON_AddNumberToObject(root,"op",self->operation_)&&
            cJSON_AddNumberToObject(root,"id",self->job_id_)&&cJSON_AddNumberToObject(root,"displayed",self->displayed_id_)&&
            cJSON_AddNumberToObject(root,"error",config_result==ESP_OK?RESULT_OK:RESULT_INVALID)&&
            cJSON_AddNumberToObject(root,"next",-1)&&cJSON_AddNumberToObject(root,"waveformMs",self->timing_.waveform_ms)&&
            cJSON_AddNumberToObject(root,"totalMs",self->timing_.total_ms)&&cJSON_AddArrayToObject(root,"items")&&
            cJSON_AddBoolToObject(root,"screensaverEnabled",self->screensaver_enabled_)&&
            cJSON_AddBoolToObject(root,"screensaverClockReady",clock_ready)&&
            cJSON_AddBoolToObject(root,"screensaverBuiltinReady",self->screensaver_builtin_ready_)&&
            cJSON_AddNumberToObject(root,"screensaverStart",self->screensaver_start_minute_)&&
            cJSON_AddNumberToObject(root,"screensaverEnd",self->screensaver_end_minute_)&&
            cJSON_AddNumberToObject(root,"screensaverImageId",self->screensaver_image_id_);
        char *json=ok?cJSON_PrintUnformatted(root):nullptr; cJSON_Delete(root); xSemaphoreGive(self->mutex_);
        if(!json) return ESP_ERR_NO_MEM;
        *output=reinterpret_cast<uint8_t *>(json);
        *out_length=strlen(json);
        return ESP_OK;
    }
    if(xSemaphoreTake(self->mutex_,pdMS_TO_TICKS(100))!=pdTRUE) { cJSON_Delete(request); return ESP_ERR_TIMEOUT; }
    uint8_t result=RESULT_OK; int offset=0; bool list=false, upload_ticket=false;
    if(strcmp(op->valuestring,"preview")==0) {
        uint32_t id=0;
        const esp_err_t r=json_id(cJSON_GetObjectItemCaseSensitive(request,"id"),id)?self->preview_ticket(id,output,out_length):ESP_ERR_INVALID_ARG;
        cJSON_Delete(request); xSemaphoreGive(self->mutex_); return r;
    }
    if(strcmp(op->valuestring,"list")==0) {
        list=true; const cJSON *value=cJSON_GetObjectItemCaseSensitive(request,"offset");
        if(value && (!cJSON_IsNumber(value) || value->valuedouble<0 || value->valuedouble>CAPACITY || std::floor(value->valuedouble)!=value->valuedouble)) result=RESULT_INVALID;
        else if(value) offset=value->valueint;
    } else if(strcmp(op->valuestring,"prepare")==0) {
        const cJSON *name=cJSON_GetObjectItemCaseSensitive(request,"name");
        if(self->busy_locked()) result=RESULT_BUSY;
        else if(self->count_locked()>=CAPACITY) result=RESULT_FULL;
        else if(!cJSON_IsString(name) || strlen(name->valuestring)>48) result=RESULT_INVALID;
        else {
            self->state_=IDLE; self->error_=0; self->operation_=0;
            self->upload_token_[0]=0;
            memset(self->pending_name_,0,64); strcpy(self->pending_name_,name->valuestring);
            for(char&c:self->pending_name_) if(c && static_cast<unsigned char>(c)<32) c=' ';
        }
    } else if(strcmp(op->valuestring,"upload")==0) {
        const cJSON *name=cJSON_GetObjectItemCaseSensitive(request,"name");
        uint8_t digest[32]{}; esp_netif_ip_info_t info{};
        uint16_t width=0,height=0,format=0; uint32_t bytes=0;
        auto *netif=esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
        if(self->busy_locked()) result=RESULT_BUSY;
        else if(self->count_locked()>=CAPACITY) result=RESULT_FULL;
        else if(!cJSON_IsString(name) || strlen(name->valuestring)>48 || !json_digest(cJSON_GetObjectItemCaseSensitive(request,"digest"),digest) ||
                !json_upload_spec(request,width,height,format,bytes)) result=RESULT_INVALID;
        else if(!image_format_matches_selection(format)) result=RESULT_PROFILE;
        else if(!self->preview_server_ || !netif || esp_netif_get_ip_info(netif,&info)!=ESP_OK || !info.ip.addr) result=RESULT_WIFI;
        else {
            upload_ticket=true;
            self->state_=IDLE; self->operation_=0; self->job_id_=0; self->error_=0;
            memset(self->pending_name_,0,sizeof(self->pending_name_)); strcpy(self->pending_name_,name->valuestring);
            for(char&c:self->pending_name_) if(c && static_cast<unsigned char>(c)<32) c=' ';
            self->upload_width_=width; self->upload_height_=height; self->upload_format_=format; self->upload_bytes_=bytes;
            memcpy(self->upload_digest_,digest,sizeof(digest));
            uint8_t random[16]; esp_fill_random(random,sizeof(random));
            for(size_t i=0;i<sizeof(random);++i) snprintf(self->upload_token_+i*2,3,"%02x",random[i]);
            self->upload_expires_=esp_timer_get_time()+60*1000000LL;
        }
    } else if(strcmp(op->valuestring,"delete")==0 || strcmp(op->valuestring,"show")==0) {
        uint32_t id=0;
        if(result==RESULT_OK&&!json_id(cJSON_GetObjectItemCaseSensitive(request,"id"),id)) result=RESULT_INVALID;
        else if(result==RESULT_OK&&self->busy_locked()) result=RESULT_BUSY;
        else if(result==RESULT_OK&&self->find_locked(id)<0) result=RESULT_NOT_FOUND;
        else if(result==RESULT_OK&&strcmp(op->valuestring,"show")==0 && !image_format_matches_selection(self->entries_[self->find_locked(id)].format)) result=RESULT_PROFILE;
        else if(result==RESULT_OK) {
            self->upload_token_[0]=0;
            Job job{}; job.id=id; job.operation=strcmp(op->valuestring,"delete")==0?2:3;
            self->state_=job.operation==3?SHOWING:WORKING; self->operation_=job.operation;
            self->job_id_=id; self->error_=0;
            if(xQueueSend(self->commits_,&job,0)!=pdTRUE) { self->state_=FAILED; self->error_=RESULT_BUSY; result=RESULT_BUSY; }
        }
    } else if(strcmp(op->valuestring,"status")!=0) result=RESULT_INVALID;
    cJSON_Delete(request);
    cJSON *root=cJSON_CreateObject();
    if(!root) { xSemaphoreGive(self->mutex_); return ESP_ERR_NO_MEM; }
    cJSON_AddNumberToObject(root,"version",1); cJSON_AddNumberToObject(root,"capacity",CAPACITY);
    cJSON_AddNumberToObject(root,"count",self->count_locked()); cJSON_AddNumberToObject(root,"revision",self->revision_);
    cJSON_AddNumberToObject(root,"state",self->state_); cJSON_AddNumberToObject(root,"op",self->operation_);
    cJSON_AddNumberToObject(root,"id",self->job_id_); cJSON_AddNumberToObject(root,"error",result?result:self->error_);
    cJSON_AddNumberToObject(root,"displayed",self->displayed_id_);
    cJSON_AddNumberToObject(root,"applied",self->applied_id_);
    cJSON_AddNumberToObject(root,"appliedResult",self->applied_result_);
    cJSON_AddBoolToObject(root,"preview",self->preview_server_!=nullptr);
    cJSON_AddBoolToObject(root,"dashboardRunning",self->dashboard_schedule_active_);
    cJSON_AddBoolToObject(root,"dashboardRefreshing",self->dashboard_display_in_progress_ ||
        (self->dashboard_schedule_active_ && self->dashboard_frame_confirmed_));
    cJSON_AddNumberToObject(root,"waveformMs",self->timing_.waveform_ms); cJSON_AddNumberToObject(root,"totalMs",self->timing_.total_ms);
    if(result==RESULT_OK && upload_ticket && self->upload_token_[0]) {
        char ip[16]{}; esp_netif_ip_info_t info{}; auto *netif=esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
        if(netif && esp_netif_get_ip_info(netif,&info)==ESP_OK && info.ip.addr) {
            snprintf(ip,sizeof(ip),IPSTR,IP2STR(&info.ip));
            cJSON *ticket=cJSON_AddObjectToObject(root,"upload");
            if(ticket) { cJSON_AddStringToObject(ticket,"ip",ip); cJSON_AddStringToObject(ticket,"token",self->upload_token_); }
        }
    }
    cJSON *items=cJSON_AddArrayToObject(root,"items");
    if(!items) { cJSON_Delete(root); xSemaphoreGive(self->mutex_); return ESP_ERR_NO_MEM; }
    int index=0; bool added=false;
    if(list && result==RESULT_OK) for(const auto&e:self->entries_) if(e.live) {
        if(index++==offset) {
            cJSON *item=cJSON_CreateObject(); cJSON_AddNumberToObject(item,"id",e.id);
            cJSON_AddStringToObject(item,"name",e.name); cJSON_AddNumberToObject(item,"bytes",e.bytes);
            cJSON_AddNumberToObject(item,"width",e.width); cJSON_AddNumberToObject(item,"height",e.height);
            cJSON_AddNumberToObject(item,"format",e.format);
            cJSON_AddItemToArray(items,item); added=true; break;
        }
    }
    cJSON_AddNumberToObject(root,"next",added && offset+1<int(self->count_locked())?offset+1:-1);
    xSemaphoreGive(self->mutex_);
    char *json=cJSON_PrintUnformatted(root); cJSON_Delete(root);
    if(!json) return ESP_ERR_NO_MEM;
    if(strlen(json)>450) { free(json); return ESP_ERR_INVALID_SIZE; }
    *output=reinterpret_cast<uint8_t *>(json); *out_length=strlen(json); return ESP_OK;
}

void ImageReceiver::worker_entry(void *context) { static_cast<ImageReceiver *>(context)->worker(); }
void ImageReceiver::worker() {
    Job job{};
    while(true) {
        if(xQueueReceive(commits_,&job,portMAX_DELAY)!=pdTRUE) continue;
        ESP_LOGI(TAG,"Gallery operation=%u id=%" PRIu32 " begin",job.operation,job.id);
        DisplayTiming timing{};
        const esp_err_t result=job.operation==5?run_dashboard_refresh(job):
            job.operation==1?save_image(job):job.operation==2?delete_image(job.id):show_image(job.id,timing);
        const int32_t completed_dashboard_day=job.operation==5 && result==ESP_OK?
            dashboard_clock_boundary().day:-1;
        if(job.operation==5 && result!=ESP_OK && result!=ESP_ERR_NOT_FINISHED) {
            // A partial dashboard transaction can leave the panel between
            // phases. Do not retry the full initialization every minute on
            // top of an unconfirmed BUSY/partial waveform.
            const esp_err_t stop_result=set_dashboard_refresh_enabled(false);
            ESP_LOGI(TAG,"Dashboard rendering failed; periodic checks stopped: result=%s stop=%s",
                esp_err_to_name(result),esp_err_to_name(stop_result));
        }
        // Saving a gallery image does not change the pixels on the panel or
        // invalidate the dashboard's displayed-frame baseline.
        if(job.operation!=5 && job.operation!=1) dashboard_valid_=false;
        xSemaphoreTake(mutex_,portMAX_DELAY);
        if(job.operation==5) {
            if(result==ESP_OK && dashboard_display_in_progress_) dashboard_frame_confirmed_=true;
            else if(result!=ESP_OK && result!=ESP_ERR_NOT_FINISHED) dashboard_frame_confirmed_=false;
            dashboard_display_in_progress_=false;
        } else if(job.operation==3) {
            dashboard_frame_confirmed_=false;
            dashboard_display_in_progress_=false;
        }
        state_=result==ESP_ERR_NOT_FINISHED?IDLE:result==ESP_OK?COMPLETE:FAILED;
        error_=(result==ESP_OK || result==ESP_ERR_NOT_FINISHED)?RESULT_OK:result==ESP_ERR_INVALID_CRC?RESULT_DIGEST:
            result==ESP_ERR_INVALID_STATE&&job.operation!=5?RESULT_PROFILE:
            (job.operation==3 || job.operation==5)?(result==ESP_ERR_INVALID_RESPONSE?RESULT_DISPLAY_UNVERIFIED:RESULT_DISPLAY):RESULT_STORAGE;
        if(job.operation==5 && result==ESP_OK) {
            // Start the next minute interval only after the whole display job
            // (including its final waveform and deep-sleep sequence) succeeds.
            dashboard_next_due_us_=esp_timer_get_time()+int64_t(DASHBOARD_REFRESH_MS)*1000;
            dashboard_boot_pending_=false;
            if(completed_dashboard_day>=0) dashboard_schedule_day_=completed_dashboard_day;
        } else if(job.operation==5 && result==ESP_ERR_NOT_FINISHED && job.dashboard_first_frame) {
            // Boot, manual restart and midnight first frames all stay pending
            // until today's protected inputs and the complete frame succeed.
            dashboard_boot_pending_=true;
        }
        if(job.operation==3) {
            timing_=timing; if(result==ESP_OK) displayed_id_=job.id==SCREENSAVER_DEFAULT_ID?0:job.id;
            if(applied_id_==job.id) applied_result_=result==ESP_OK?1:2;
            if(job.id==screensaver_image_id_ && result!=ESP_OK) screensaver_active_=false;
        }
        xSemaphoreGive(mutex_);
        if(job.operation==3 && applied_id_==job.id) {
            nvs_handle_t record;
            if(nvs_open("display",NVS_READWRITE,&record)==ESP_OK) {
                AppliedRecord saved{applied_id_,applied_result_};
                if(nvs_set_blob(record,"record",&saved,sizeof(saved))==ESP_OK) nvs_commit(record);
                nvs_close(record);
            }
        }
        ESP_LOGI(TAG,"Gallery operation=%u complete: %s",job.operation,esp_err_to_name(result));
    }
}

esp_err_t ImageReceiver::save_image(const Job&job,int forced_slot) {
    if(!valid_image_spec(job.width,job.height,job.format,job.bytes) || job.bytes>MAX_SLOT_PAYLOAD) return ESP_ERR_INVALID_SIZE;
    uint8_t digest[32];
    if(!hash_frame(nullptr,0,job.bytes,buffer_,digest) || memcmp(digest,job.digest,32)!=0) return ESP_ERR_INVALID_CRC;
    xSemaphoreTake(mutex_,portMAX_DELAY);
    int target=forced_slot;
    if(count_locked()>=CAPACITY) { xSemaphoreGive(mutex_); return ESP_ERR_NO_MEM; }
    if(target<0) for(size_t n=1;n<=entries_.size();++n) { const size_t slot=n%entries_.size(); if(!entries_[slot].live) { target=slot; break; } }
    xSemaphoreGive(mutex_);
    if(target<0 || target>=int(entries_.size())) return ESP_ERR_NO_MEM;
    const uint32_t base=target*SLOT_BYTES;
    esp_err_t result=esp_partition_erase_range(partition_,base,SLOT_BYTES);
    if(result!=ESP_OK) return result;
    std::array<uint8_t,CHUNK> scratch{};
    for(uint32_t done=0;done<job.bytes;) {
        const size_t count=std::min<size_t>(scratch.size(),job.bytes-done);
        memcpy(scratch.data(),buffer_+done,count);
        result=esp_partition_write(partition_,base+HEADER_BYTES+done,scratch.data(),count);
        if(result!=ESP_OK) return result;
        done+=count;
    }
    if(!hash_frame(partition_,base+HEADER_BYTES,job.bytes,nullptr,digest) || memcmp(digest,job.digest,32)!=0) return ESP_ERR_INVALID_CRC;
    Header header{}; header.magic=MAGIC; header.version=2; header.width=job.width; header.height=job.height; header.format=job.format;
    header.id=job.id; header.sequence=job.sequence; header.bytes=job.bytes; memcpy(header.digest,digest,32);
    if(job.name[0]) memcpy(header.name,job.name,sizeof(header.name)); else snprintf(header.name,sizeof(header.name),"Image %" PRIu32,job.sequence);
    header.deleted=0xFFFFFFFF; header.crc=crc32(&header,offsetof(Header,crc));
    const uint32_t commit_marker=COMMITTED;
    result=esp_partition_write(partition_,base,&header,sizeof(header));
    if(result==ESP_OK) result=esp_partition_write(partition_,base+COMMIT_OFFSET,&commit_marker,4);
    if(result!=ESP_OK) return result;
    uint32_t committed=0;
    if(esp_partition_read(partition_,base+COMMIT_OFFSET,&committed,4)!=ESP_OK || committed!=COMMITTED) return ESP_FAIL;
    xSemaphoreTake(mutex_,portMAX_DELAY);
    auto&e=entries_[target]; e.occupied=true; e.live=true; e.id=header.id; e.sequence=header.sequence; e.bytes=header.bytes;
    e.width=header.width; e.height=header.height; e.format=header.format;
    memcpy(e.name,header.name,64); memcpy(e.digest,digest,32); sequence_=job.sequence; ++revision_;
    xSemaphoreGive(mutex_); return ESP_OK;
}
esp_err_t ImageReceiver::delete_image(uint32_t id) {
    xSemaphoreTake(mutex_,portMAX_DELAY); const int slot=find_locked(id); xSemaphoreGive(mutex_);
    if(slot<0) return ESP_ERR_NOT_FOUND;
    const uint32_t deleted=0;
    esp_err_t result=esp_partition_write(partition_,slot*SLOT_BYTES+offsetof(Header,deleted),&deleted,4);
    uint32_t confirmed=0xFFFFFFFF;
    if(result==ESP_OK && (esp_partition_read(partition_,slot*SLOT_BYTES+offsetof(Header,deleted),&confirmed,4)!=ESP_OK || confirmed!=0)) result=ESP_FAIL;
    if(result==ESP_OK) { xSemaphoreTake(mutex_,portMAX_DELAY); entries_[slot].live=false; ++revision_; xSemaphoreGive(mutex_); }
    return result;
}
esp_err_t ImageReceiver::show_image(uint32_t id,DisplayTiming &timing) {
    if(id==SCREENSAVER_DEFAULT_ID) {
        return show_builtin_screensaver(timing);
    }
    xSemaphoreTake(mutex_,portMAX_DELAY);
    const int slot=find_locked(id);
    uint8_t expected[32]{};
    Entry entry{};
    if(slot>=0) { entry=entries_[slot]; memcpy(expected,entry.digest,32); }
    xSemaphoreGive(mutex_);
    if(slot<0) return ESP_ERR_NOT_FOUND;
    if(!valid_image_spec(entry.width,entry.height,entry.format,entry.bytes) || !image_format_matches_selection(entry.format)) return ESP_ERR_INVALID_STATE;
    uint8_t digest[32]; const uint32_t offset=slot*SLOT_BYTES+HEADER_BYTES;
    // Reuse the mutually exclusive upload buffer. No Flash reads while panel CS is active.
    esp_err_t result=esp_partition_read(partition_,offset,buffer_,entry.bytes);
    if(result!=ESP_OK) return result;
    if(!hash_frame(nullptr,0,entry.bytes,buffer_,digest) || memcmp(digest,expected,32)!=0) return ESP_ERR_INVALID_CRC;
    // Persist the intended picture before touching the panel. Interrupted work
    // remains unverified after reboot; never reinterpret it as confirmed output.
    xSemaphoreTake(mutex_,portMAX_DELAY); applied_id_=id; applied_result_=2; xSemaphoreGive(mutex_);
    nvs_handle_t record;
    if(nvs_open("display",NVS_READWRITE,&record)==ESP_OK) {
        AppliedRecord saved{id,2};
        if(nvs_set_blob(record,"record",&saved,sizeof(saved))==ESP_OK) nvs_commit(record);
        nvs_close(record);
    }
    if(entry.format==E6_FORMAT) return display_six_color(buffer_,entry.bytes,timing);
    if(entry.format==GDEY_FORMAT) return display_gray4(buffer_,entry.bytes,timing);
    return ESP_ERR_NOT_SUPPORTED;
}

esp_err_t ImageReceiver::show_builtin_screensaver(DisplayTiming &timing) {
    if(!buffer_ || !screensaver_builtin_ready_ || !screensaver_builtin_mapped_) return ESP_ERR_NOT_FOUND;
    const auto *header=reinterpret_cast<const BuiltinScreensaverHeader *>(screensaver_builtin_mapped_);
    if(header->count!=SCREENSAVER_FRAME_COUNT || header->width!=GDEY_WIDTH ||
       header->height!=GDEY_HEIGHT || header->format!=GDEY_FORMAT) return ESP_ERR_INVALID_SIZE;
    const uint32_t selected=esp_random()%header->count;
    const auto &frame=header->frames[selected];
    if(frame.offset>header->payload_bytes || frame.compressed_bytes>header->payload_bytes-frame.offset ||
       frame.compressed_bytes==0) return ESP_ERR_INVALID_SIZE;
    auto *state=static_cast<tinfl_decompressor *>(heap_caps_calloc(1,sizeof(tinfl_decompressor),
        MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT));
    if(!state) return ESP_ERR_NO_MEM;
    tinfl_init(state);
    size_t input_bytes=frame.compressed_bytes, output_bytes=SCREENSAVER_FRAME_BYTES;
    const uint8_t *input=screensaver_builtin_mapped_+SCREENSAVER_ASSET_HEADER_BYTES+
        frame.offset;
    const tinfl_status decompressed=tinfl_decompress(state,input,&input_bytes,
        buffer_,buffer_,&output_bytes,TINFL_FLAG_USING_NON_WRAPPING_OUTPUT_BUF);
    heap_caps_free(state);
    if(decompressed!=TINFL_STATUS_DONE || input_bytes!=frame.compressed_bytes ||
       output_bytes!=SCREENSAVER_FRAME_BYTES) return ESP_ERR_INVALID_RESPONSE;
    uint8_t digest[32]{};
    if(!hash_frame(nullptr,0,SCREENSAVER_FRAME_BYTES,buffer_,digest) ||
       memcmp(digest,frame.frame_sha256,sizeof(digest))!=0) return ESP_ERR_INVALID_CRC;
    return display_gray4(buffer_,SCREENSAVER_FRAME_BYTES,timing);
}



