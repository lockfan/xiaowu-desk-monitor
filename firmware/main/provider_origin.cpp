#include "provider_origin.hpp"
#include "nvs.h"
#include "mbedtls/platform_util.h"
namespace provider_origin {
constexpr char NVS_NAMESPACE[] = "provider";
constexpr char NVS_ORIGIN_KEY[] = "origin";
esp_err_t set_service_origin(const char *origin,size_t length){
 if(!provider_origin::valid_origin(origin,length))return ESP_ERR_INVALID_ARG;
 char bounded[provider_origin::max_origin_bytes+1]{};std::memcpy(bounded,origin,length);
 nvs_handle_t handle;esp_err_t result=nvs_open_from_partition("identity",NVS_NAMESPACE,NVS_READWRITE,&handle);
 if(result!=ESP_OK)return result;
 size_t existing_size=sizeof(bounded);char existing[sizeof(bounded)]{};
 const esp_err_t read_result=nvs_get_str(handle,NVS_ORIGIN_KEY,existing,&existing_size);
 if(read_result==ESP_OK&&existing_size==length+1&&std::memcmp(existing,bounded,length)==0){
  nvs_close(handle);mbedtls_platform_zeroize(existing,sizeof(existing));mbedtls_platform_zeroize(bounded,sizeof(bounded));return ESP_OK;
 }
 if(read_result!=ESP_OK&&read_result!=ESP_ERR_NVS_NOT_FOUND){nvs_close(handle);return read_result;}
 result=nvs_set_str(handle,NVS_ORIGIN_KEY,bounded);
 if(result==ESP_OK)result=nvs_commit(handle);
 nvs_close(handle);
 mbedtls_platform_zeroize(existing,sizeof(existing));mbedtls_platform_zeroize(bounded,sizeof(bounded));
 return result;
}
esp_err_t read_service_origin(char *origin,size_t capacity,size_t &length){
 length=0;if(!origin||capacity<2)return ESP_ERR_INVALID_ARG;origin[0]='\0';
 nvs_handle_t handle;esp_err_t result=nvs_open_from_partition("identity",NVS_NAMESPACE,NVS_READONLY,&handle);
 if(result!=ESP_OK)return result;
 size_t size=capacity;result=nvs_get_str(handle,NVS_ORIGIN_KEY,origin,&size);nvs_close(handle);
 if(result==ESP_OK){if(!size||size>capacity||!provider_origin::valid_origin(origin,size-1)){origin[0]='\0';return ESP_ERR_INVALID_STATE;}length=size-1;}
 return result;
}
}
