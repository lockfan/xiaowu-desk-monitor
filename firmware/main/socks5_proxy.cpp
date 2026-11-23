#include "socks5_proxy.hpp"

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <unistd.h>
#include "cJSON.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "mbedtls/platform_util.h"
#include "component_storage.hpp"
#include "network_scheduler.hpp"
#include "wifi_provisioning/manager.h"

extern "C" int __real_lwip_connect(int, const struct sockaddr *, socklen_t);

namespace socks5_proxy {
namespace {
constexpr uint32_t MAGIC = 0x3558504d;
constexpr uint16_t SCHEMA = 1;
constexpr uint32_t IO_TIMEOUT_MS = 8000;
constexpr int64_t PROBE_DEADLINE_US = 25000000LL;
constexpr char TAG[] = "socks5-proxy";

struct StoredConfig {
    uint32_t magic = MAGIC;
    uint16_t schema = SCHEMA;
    uint16_t port = 1080;
    bool enabled = false;
    uint8_t reserved[3]{};
    char host[HOST_BYTES + 1]{};
    char username[CREDENTIAL_BYTES + 1]{};
    char password[CREDENTIAL_BYTES + 1]{};
};
static_assert(sizeof(StoredConfig) <= 160, "SOCKS5 settings resource card exceeded");

component::Settings<StoredConfig> settings;
StaticSemaphore_t handshake_mutex_storage{};
SemaphoreHandle_t handshake_mutex = nullptr;
portMUX_TYPE probe_mux = portMUX_INITIALIZER_UNLOCKED;

enum class ProbeStatus : uint8_t { Idle, Queued, Running, Succeeded, Committing, Failed };
struct ProbeRecord {
    uint32_t id = 0;
    ProbeStatus status = ProbeStatus::Idle;
    char error[32]{};
};
ProbeRecord probe_record{};
StoredConfig probe_config{};
uint32_t next_probe_id = 1;

void zero(void *value, size_t size) {
    mbedtls_platform_zeroize(value, size);
}

bool bounded(const char *value, size_t capacity, size_t maximum, bool required) {
    const void *end = std::memchr(value, 0, capacity);
    if (!end) return false;
    size_t length = static_cast<const char *>(end) - value;
    if (length > maximum || (required && length == 0)) return false;
    for (size_t i = 0; i < length; ++i) {
        const unsigned char c = static_cast<unsigned char>(value[i]);
        if (c < 0x20 || c == 0x7f) return false;
    }
    return true;
}

void delete_request(cJSON *request) {
    const cJSON *password = cJSON_GetObjectItemCaseSensitive(request, "password");
    if (cJSON_IsString(password) && password->valuestring)
        zero(password->valuestring, std::strlen(password->valuestring) + 1);
    cJSON_Delete(request);
}

bool valid_proxy_ip(const char *host) {
    in_addr address{};
    if (!host || inet_pton(AF_INET, host, &address) != 1) return false;
    uint32_t value = ntohl(address.s_addr);
    return value != 0 && (value >> 24) != 0 && (value >> 24) != 127 &&
        (value >> 28) != 0xE && value != 0xFFFFFFFF;
}

esp_err_t validate(const StoredConfig &value) {
    if (value.magic != MAGIC || value.schema != SCHEMA || value.port == 0 ||
        !bounded(value.host, sizeof(value.host), HOST_BYTES, value.enabled) ||
        !bounded(value.username, sizeof(value.username), CREDENTIAL_BYTES, false) ||
        !bounded(value.password, sizeof(value.password), CREDENTIAL_BYTES, false) ||
        (value.enabled && !valid_proxy_ip(value.host)) ||
        ((value.username[0] == 0) != (value.password[0] == 0))) return ESP_ERR_INVALID_STATE;
    return ESP_OK;
}

const cJSON *member(const cJSON *root, const char *key) {
    const cJSON *value = cJSON_GetObjectItemCaseSensitive(root, key);
    return value && !cJSON_IsInvalid(value) ? value : nullptr;
}

esp_err_t make_public(const StoredConfig &stored, cJSON *root) {
    return cJSON_AddBoolToObject(root, "ok", true) &&
        cJSON_AddBoolToObject(root, "enabled", stored.enabled) &&
        cJSON_AddStringToObject(root, "host", stored.host) &&
        cJSON_AddNumberToObject(root, "port", stored.port) &&
        cJSON_AddStringToObject(root, "username", stored.username) &&
        cJSON_AddBoolToObject(root, "passwordConfigured", stored.password[0] != 0)
        ? ESP_OK : ESP_ERR_NO_MEM;
}

esp_err_t send_json(uint8_t **output, ssize_t *output_len, cJSON *root) {
    char *json = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    if (!json) return ESP_ERR_NO_MEM;
    size_t length = std::strlen(json);
    if (length > 500) { zero(json, length); cJSON_free(json); return ESP_ERR_INVALID_SIZE; }
    *output = reinterpret_cast<uint8_t *>(json);
    *output_len = static_cast<ssize_t>(length);
    return ESP_OK;
}

esp_err_t build_candidate(const cJSON *request, const StoredConfig &current, StoredConfig &next) {
    const cJSON *enabled = member(request, "enabled");
    const cJSON *host = member(request, "host");
    const cJSON *port = member(request, "port");
    const cJSON *username = member(request, "username");
    const cJSON *password = member(request, "password");
    const cJSON *clear_password = member(request, "clearPassword");
    if (!cJSON_IsBool(enabled) || !cJSON_IsString(host) || !host->valuestring ||
        !cJSON_IsNumber(port) || port->valuedouble < 1 || port->valuedouble > 65535 ||
        port->valuedouble != static_cast<int>(port->valuedouble) ||
        (username && (!cJSON_IsString(username) || !username->valuestring)) ||
        (password && (!cJSON_IsString(password) || !password->valuestring)) ||
        (clear_password && !cJSON_IsBool(clear_password))) return ESP_ERR_INVALID_ARG;
    next = current;
    next.magic = MAGIC;
    next.schema = SCHEMA;
    next.enabled = cJSON_IsTrue(enabled);
    next.port = static_cast<uint16_t>(port->valuedouble);
    const char *username_text = username ? username->valuestring : "";
    const char *password_text = password ? password->valuestring : "";
    if (std::strlen(host->valuestring) > HOST_BYTES || std::strlen(username_text) > CREDENTIAL_BYTES ||
        std::strlen(password_text) > CREDENTIAL_BYTES) return ESP_ERR_INVALID_SIZE;
    std::snprintf(next.host, sizeof(next.host), "%s", host->valuestring);
    if (username_text[0]) std::snprintf(next.username, sizeof(next.username), "%s", username_text);
    if (password_text[0]) std::snprintf(next.password, sizeof(next.password), "%s", password_text);
    else if (cJSON_IsTrue(clear_password)) {
        zero(next.password, sizeof(next.password));
        zero(next.username, sizeof(next.username));
    }
    return validate(next);
}

const char *probe_status_text(ProbeStatus status) {
    switch (status) {
        case ProbeStatus::Queued: return "queued";
        case ProbeStatus::Running: return "running";
        case ProbeStatus::Succeeded: return "succeeded";
        case ProbeStatus::Committing: return "committing";
        case ProbeStatus::Failed: return "failed";
        default: return "idle";
    }
}

esp_err_t send_probe_state(uint8_t **output, ssize_t *output_len, const ProbeRecord &record) {
    cJSON *response = cJSON_CreateObject();
    if (!response) return ESP_ERR_NO_MEM;
    bool ok = cJSON_AddBoolToObject(response, "ok", true) &&
        cJSON_AddNumberToObject(response, "requestId", record.id) &&
        cJSON_AddStringToObject(response, "state", probe_status_text(record.status));
    if (ok && record.error[0]) ok = cJSON_AddStringToObject(response, "error", record.error);
    return ok ? send_json(output, output_len, response) : (cJSON_Delete(response), ESP_ERR_NO_MEM);
}

esp_err_t send_error(uint8_t **output, ssize_t *output_len, const char *error) {
    cJSON *response = cJSON_CreateObject();
    if (!response) return ESP_ERR_NO_MEM;
    const bool ok = cJSON_AddBoolToObject(response, "ok", false) &&
        cJSON_AddStringToObject(response, "error", error);
    return ok ? send_json(output, output_len, response) : (cJSON_Delete(response), ESP_ERR_NO_MEM);
}

bool wait_socket(int fd, bool writing, int64_t deadline_us) {
    int64_t remaining = deadline_us - esp_timer_get_time();
    if (remaining <= 0) return false;
    timeval timeout{};
    timeout.tv_sec = remaining / 1000000;
    timeout.tv_usec = remaining % 1000000;
    fd_set set;
    FD_ZERO(&set);
    FD_SET(fd, &set);
    int ready = writing ? select(fd + 1, nullptr, &set, nullptr, &timeout)
                        : select(fd + 1, &set, nullptr, nullptr, &timeout);
    return ready > 0;
}

bool transfer_all(int fd, uint8_t *data, size_t length, bool writing, int64_t deadline_us) {
    size_t used = 0;
    while (used < length) {
        int count = writing ? send(fd, data + used, length - used, 0)
                            : recv(fd, data + used, length - used, 0);
        if (count > 0) { used += static_cast<size_t>(count); continue; }
        if (count < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) &&
            wait_socket(fd, writing, deadline_us)) continue;
        return false;
    }
    return true;
}

bool in_wifi_subnet(uint32_t host_network_order) {
    esp_netif_t *netif = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    esp_netif_ip_info_t info{};
    if (!netif || esp_netif_get_ip_info(netif, &info) != ESP_OK || !info.ip.addr || !info.netmask.addr)
        return false;
    const uint32_t mask = ntohl(info.netmask.addr);
    const uint32_t local = ntohl(info.ip.addr);
    return (host_network_order & mask) == (local & mask);
}

bool private_target(const sockaddr *address) {
    if (!address) return true;
    if (address->sa_family == AF_INET) {
        const uint32_t ip = ntohl(reinterpret_cast<const sockaddr_in *>(address)->sin_addr.s_addr);
        return (ip >> 24) == 0 || (ip >> 24) == 10 || (ip >> 24) == 127 ||
            (ip >> 16) == 0xA9FE || (ip >> 20) == 0xAC1 || (ip >> 16) == 0xC0A8 ||
            (ip & 0xFFC00000U) == 0x64400000U || (ip >> 28) >= 0xE ||
            ip == 0xFFFFFFFF || in_wifi_subnet(ip);
    }
    if (address->sa_family == AF_INET6) {
        const auto *ip = &reinterpret_cast<const sockaddr_in6 *>(address)->sin6_addr;
        if (IN6_IS_ADDR_V4MAPPED(ip)) {
            uint32_t mapped = 0;
            std::memcpy(&mapped, &ip->s6_addr[12], sizeof(mapped));
            sockaddr_in mapped_address{};
            mapped_address.sin_family = AF_INET;
            mapped_address.sin_addr.s_addr = mapped;
            return private_target(reinterpret_cast<const sockaddr *>(&mapped_address));
        }
        return IN6_IS_ADDR_LOOPBACK(ip) || IN6_IS_ADDR_LINKLOCAL(ip) ||
            IN6_IS_ADDR_UNSPECIFIED(ip) || IN6_IS_ADDR_MULTICAST(ip) ||
            (ip->s6_addr[0] & 0xFE) == 0xFC;
    }
    return true;
}

enum class ProbeFailure : uint8_t {
    None,
    ProxyConnect,
    AuthenticationRequired,
    AuthenticationRejected,
    Protocol,
};

const char *probe_failure_text(ProbeFailure failure) {
    switch (failure) {
        case ProbeFailure::ProxyConnect: return "proxy-unreachable";
        case ProbeFailure::AuthenticationRequired: return "authentication-required";
        case ProbeFailure::AuthenticationRejected: return "authentication-rejected";
        case ProbeFailure::Protocol: return "socks-protocol-error";
        default: return "probe-failed";
    }
}

bool negotiate_socks5(int fd, const StoredConfig &config, int64_t deadline,
                      ProbeFailure *failure = nullptr) {
    if (failure) *failure = ProbeFailure::Protocol;
    const bool authenticated = config.username[0] != 0;
    uint8_t greeting[] = {5, static_cast<uint8_t>(authenticated ? 2 : 1), 0, 2};
    if (!transfer_all(fd, greeting, authenticated ? 4 : 3, true, deadline)) return false;
    uint8_t method[2]{};
    if (!transfer_all(fd, method, sizeof(method), false, deadline) || method[0] != 5) return false;
    if (method[1] == 0xFF) {
        if (failure) *failure = authenticated ? ProbeFailure::AuthenticationRejected : ProbeFailure::AuthenticationRequired;
        return false;
    }
    if (method[1] == 2 && authenticated) {
        const size_t user_len = std::strlen(config.username), pass_len = std::strlen(config.password);
        uint8_t auth[2 + 1 + CREDENTIAL_BYTES + 1 + CREDENTIAL_BYTES]{};
        auth[0] = 1;
        auth[1] = static_cast<uint8_t>(user_len);
        std::memcpy(auth + 2, config.username, user_len);
        auth[2 + user_len] = static_cast<uint8_t>(pass_len);
        std::memcpy(auth + 3 + user_len, config.password, pass_len);
        uint8_t response[2]{};
        const bool transferred = transfer_all(fd, auth, 3 + user_len + pass_len, true, deadline) &&
            transfer_all(fd, response, sizeof(response), false, deadline);
        zero(auth, sizeof(auth));
        if (!transferred || response[0] != 1) return false;
        if (response[1] != 0) {
            if (failure) *failure = ProbeFailure::AuthenticationRejected;
            return false;
        }
    } else if (method[1] != 0 || authenticated) {
        if (failure) *failure = authenticated ? ProbeFailure::AuthenticationRejected : ProbeFailure::AuthenticationRequired;
        return false;
    }
    if (failure) *failure = ProbeFailure::None;
    return true;
}

bool connect_proxy_socket(int fd, const sockaddr *target, socklen_t target_len,
                          const StoredConfig &config) {
    if ((target->sa_family == AF_INET && target_len < sizeof(sockaddr_in)) ||
        (target->sa_family == AF_INET6 && target_len < sizeof(sockaddr_in6))) {
        errno = EINVAL;
        return false;
    }
    sockaddr_storage proxy{};
    socklen_t proxy_len = 0;
    if (target->sa_family == AF_INET) {
        auto *address = reinterpret_cast<sockaddr_in *>(&proxy);
        address->sin_family = AF_INET;
        address->sin_port = htons(config.port);
        if (inet_pton(AF_INET, config.host, &address->sin_addr) != 1) return false;
        proxy_len = sizeof(*address);
    } else if (target->sa_family == AF_INET6) {
        // Keep the caller's socket and use lwIP's dual-stack v4-mapped address
        // so an IPv4-configured proxy can carry an IPv6 SOCKS CONNECT target.
        int v6_only = 0;
        socklen_t option_len = sizeof(v6_only);
        if (getsockopt(fd, IPPROTO_IPV6, IPV6_V6ONLY, &v6_only, &option_len) != 0 || v6_only) {
            errno = EAFNOSUPPORT;
            return false;
        }
        auto *address = reinterpret_cast<sockaddr_in6 *>(&proxy);
        address->sin6_family = AF_INET6;
        address->sin6_port = htons(config.port);
        in_addr proxy_v4{};
        if (inet_pton(AF_INET, config.host, &proxy_v4) != 1) return false;
        address->sin6_addr.s6_addr[10] = 0xFF;
        address->sin6_addr.s6_addr[11] = 0xFF;
        std::memcpy(&address->sin6_addr.s6_addr[12], &proxy_v4, sizeof(proxy_v4));
        proxy_len = sizeof(*address);
    } else return false;

    const int original_flags = fcntl(fd, F_GETFL, 0);
    if (original_flags < 0 || fcntl(fd, F_SETFL, original_flags | O_NONBLOCK) != 0) return false;
    struct RestoreFlags {
        int fd;
        int flags;
        ~RestoreFlags() { (void)fcntl(fd, F_SETFL, flags); }
    } restore{fd, original_flags};
    if (__real_lwip_connect(fd, reinterpret_cast<const sockaddr *>(&proxy), proxy_len) != 0) {
        if (errno != EINPROGRESS || !wait_socket(fd, true, esp_timer_get_time() + IO_TIMEOUT_MS * 1000LL)) return false;
        int socket_error = 0;
        socklen_t error_length = sizeof(socket_error);
        if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &socket_error, &error_length) != 0 || socket_error) {
            errno = socket_error ? socket_error : errno;
            return false;
        }
    }

    const int64_t deadline = esp_timer_get_time() + IO_TIMEOUT_MS * 1000LL;
    if (!negotiate_socks5(fd, config, deadline)) return false;

    uint8_t request[4 + 16 + 2] = {5, 1, 0, 1};
    size_t address_bytes = 4;
    if (target->sa_family == AF_INET) {
        const auto *v4 = reinterpret_cast<const sockaddr_in *>(target);
        std::memcpy(request + 4, &v4->sin_addr, 4);
        request[8] = static_cast<uint8_t>(ntohs(v4->sin_port) >> 8);
        request[9] = static_cast<uint8_t>(ntohs(v4->sin_port));
    } else if (target->sa_family == AF_INET6 && target_len >= sizeof(sockaddr_in6)) {
        request[3] = 4;
        address_bytes = 16;
        const auto *v6 = reinterpret_cast<const sockaddr_in6 *>(target);
        std::memcpy(request + 4, &v6->sin6_addr, 16);
        request[20] = static_cast<uint8_t>(ntohs(v6->sin6_port) >> 8);
        request[21] = static_cast<uint8_t>(ntohs(v6->sin6_port));
    } else return false;
    const size_t request_len = 4 + address_bytes + 2;
    if (!transfer_all(fd, request, request_len, true, deadline)) return false;
    uint8_t response[4]{};
    if (!transfer_all(fd, response, sizeof(response), false, deadline) ||
        response[0] != 5 || response[1] != 0) return false;
    size_t tail = response[3] == 1 ? 4 : response[3] == 4 ? 16 : 0;
    uint8_t domain_len = 0;
    if (response[3] == 3) {
        if (!transfer_all(fd, &domain_len, 1, false, deadline)) return false;
        tail = domain_len;
    }
    if (!tail || tail > 255) return false;
    uint8_t discard[16]{};
    while (tail) {
        const size_t chunk = tail < sizeof(discard) ? tail : sizeof(discard);
        if (!transfer_all(fd, discard, chunk, false, deadline)) return false;
        tail -= chunk;
    }
    uint8_t bound_port[2]{};
    return transfer_all(fd, bound_port, sizeof(bound_port), false, deadline);
}

network::JobResult run_probe(const network::Job &job, const char *prerequisite_error, void *) {
    if (job.payloadLength != sizeof(uint32_t)) return {"probe-payload-invalid", false};
    uint32_t request_id = 0;
    std::memcpy(&request_id, job.payload, sizeof(request_id));
    StoredConfig config{};
    portENTER_CRITICAL(&probe_mux);
    const bool current = probe_record.id == request_id && probe_record.status == ProbeStatus::Queued;
    if (current) {
        config = probe_config;
        probe_record.status = ProbeStatus::Running;
    }
    portEXIT_CRITICAL(&probe_mux);
    if (!current) return {"probe-state-expired", false};
    if (prerequisite_error) {
        zero(&config, sizeof(config));
        return {prerequisite_error, false};
    }
    const int64_t before_lock = esp_timer_get_time();
    const int64_t remaining_us = job.deadlineUs - before_lock;
    if (remaining_us <= 0) {
        zero(&config, sizeof(config));
        return {"probe-timeout", false};
    }
    const uint32_t lock_wait_ms = static_cast<uint32_t>(std::min<int64_t>(IO_TIMEOUT_MS, (remaining_us + 999) / 1000));
    if (xSemaphoreTake(handshake_mutex, pdMS_TO_TICKS(lock_wait_ms)) != pdTRUE) {
        zero(&config, sizeof(config));
        return {"probe-busy", false};
    }
    const int fd = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    const char *error = nullptr;
    ProbeFailure failure = ProbeFailure::ProxyConnect;
    if (fd < 0) {
        error = "proxy-unreachable";
    } else {
        const int original_flags = fcntl(fd, F_GETFL, 0);
        if (original_flags < 0 || fcntl(fd, F_SETFL, original_flags | O_NONBLOCK) != 0) {
            error = "proxy-unreachable";
        } else {
            sockaddr_in proxy{};
            proxy.sin_family = AF_INET;
            proxy.sin_port = htons(config.port);
            if (inet_pton(AF_INET, config.host, &proxy.sin_addr) != 1) {
                error = "proxy-unreachable";
            } else {
                const int connected = __real_lwip_connect(fd, reinterpret_cast<const sockaddr *>(&proxy), sizeof(proxy));
                bool ready = connected == 0;
                if (!ready && errno == EINPROGRESS && wait_socket(fd, true, job.deadlineUs)) {
                    int socket_error = 0;
                    socklen_t error_length = sizeof(socket_error);
                    ready = getsockopt(fd, SOL_SOCKET, SO_ERROR, &socket_error, &error_length) == 0 && !socket_error;
                }
                if (!ready) {
                    error = "proxy-unreachable";
                } else {
                    if (!negotiate_socks5(fd, config, job.deadlineUs, &failure))
                        error = probe_failure_text(failure);
                }
            }
        }
        (void)close(fd);
    }
    xSemaphoreGive(handshake_mutex);
    if (!error) ESP_LOGI(TAG, "SOCKS5 probe passed proxy=%s:%u auth=%s",
        config.host, static_cast<unsigned>(config.port), config.username[0] ? "username-password" : "no-auth");
    else ESP_LOGW(TAG, "SOCKS5 probe failed proxy=%s:%u reason=%s",
        config.host, static_cast<unsigned>(config.port), error);
    zero(&config, sizeof(config));
    return error ? network::JobResult{error, false} : network::JobResult{};
}

void complete_probe(const network::Job &job, network::JobTerminal terminal,
                    const network::JobResult &result, void *) {
    if (job.payloadLength != sizeof(uint32_t)) return;
    char error[sizeof(probe_record.error)]{};
    if (terminal != network::JobTerminal::Succeeded && result.error[0]) {
        const size_t length = strnlen(result.error, sizeof(error) - 1);
        std::memcpy(error, result.error, length);
    }
    portENTER_CRITICAL(&probe_mux);
    uint32_t request_id = 0;
    std::memcpy(&request_id, job.payload, sizeof(request_id));
    if (probe_record.id == request_id) {
        const bool succeeded = terminal == network::JobTerminal::Succeeded && !result.error[0];
        probe_record.status = succeeded ? ProbeStatus::Succeeded : ProbeStatus::Failed;
        probe_record.error[0] = '\0';
        if (!succeeded) std::memcpy(probe_record.error, error, sizeof(probe_record.error));
        zero(&probe_config, sizeof(probe_config));
    }
    portEXIT_CRITICAL(&probe_mux);
    zero(error, sizeof(error));
}

bool proxy_enabled() {
    bool enabled = false;
    settings.read([&](const StoredConfig &stored, uint32_t) {
        enabled = stored.magic == MAGIC && stored.schema == SCHEMA && stored.enabled;
    });
    return enabled;
}

int connect_via_proxy(int fd, const sockaddr *address, socklen_t address_len) {
    StoredConfig config{};
    settings.read([&](const StoredConfig &stored, uint32_t) {
        if (stored.magic == MAGIC && stored.schema == SCHEMA) config = stored;
    });
    if (!config.enabled) { zero(&config, sizeof(config)); return __real_lwip_connect(fd, address, address_len); }
    if (xSemaphoreTake(handshake_mutex, portMAX_DELAY) != pdTRUE) {
        zero(&config, sizeof(config)); errno = EBUSY; return -1;
    }
    const bool connected = connect_proxy_socket(fd, address, address_len, config);
    xSemaphoreGive(handshake_mutex);
    char target[INET6_ADDRSTRLEN]{};
    uint16_t target_port = 0;
    if (address->sa_family == AF_INET) {
        const auto *v4 = reinterpret_cast<const sockaddr_in *>(address);
        (void)inet_ntop(AF_INET, &v4->sin_addr, target, sizeof(target));
        target_port = ntohs(v4->sin_port);
    } else if (address->sa_family == AF_INET6) {
        const auto *v6 = reinterpret_cast<const sockaddr_in6 *>(address);
        (void)inet_ntop(AF_INET6, &v6->sin6_addr, target, sizeof(target));
        target_port = ntohs(v6->sin6_port);
    }
    if (!target[0]) std::snprintf(target, sizeof(target), "unknown");
    if (!connected && !errno) errno = ECONNREFUSED;
    if (connected) ESP_LOGI(TAG, "TCP connect over=socks5 proxy_ip=%s proxy_port=%u target_ip=%s target_port=%u result=ok",
        config.host, static_cast<unsigned>(config.port), target, static_cast<unsigned>(target_port));
    else ESP_LOGW(TAG, "TCP connect over=socks5 proxy_ip=%s proxy_port=%u target_ip=%s target_port=%u result=failed errno=%d",
        config.host, static_cast<unsigned>(config.port), target, static_cast<unsigned>(target_port), errno);
    zero(&config, sizeof(config));
    if (!connected) return -1;
    return 0;
}

esp_err_t config_endpoint(uint32_t, const uint8_t *input, ssize_t input_len,
                          uint8_t **output, ssize_t *output_len, void *) {
    if (!input || input_len <= 0 || input_len > 512 || !output || !output_len) return ESP_ERR_INVALID_ARG;
    *output = nullptr;
    *output_len = 0;
    cJSON *request = cJSON_ParseWithLength(reinterpret_cast<const char *>(input), input_len);
    if (!request || !cJSON_IsObject(request)) { delete_request(request); return ESP_ERR_INVALID_ARG; }
    const cJSON *op = member(request, "op");
    if (!cJSON_IsString(op) || !op->valuestring) { delete_request(request); return ESP_ERR_INVALID_ARG; }

    StoredConfig current{};
    settings.read([&](const StoredConfig &saved, uint32_t) {
        if (saved.magic == MAGIC && saved.schema == SCHEMA) current = saved;
    });
    if (std::strcmp(op->valuestring, "read") == 0) {
        delete_request(request);
        cJSON *response = cJSON_CreateObject();
        if (!response) { zero(&current, sizeof(current)); return ESP_ERR_NO_MEM; }
        esp_err_t result = make_public(current, response);
        zero(&current, sizeof(current));
        return result == ESP_OK ? send_json(output, output_len, response) : (cJSON_Delete(response), result);
    }
    if (std::strcmp(op->valuestring, "probe-status") == 0) {
        const cJSON *request_id = member(request, "requestId");
        if (!cJSON_IsNumber(request_id) || request_id->valuedouble < 1 ||
            request_id->valuedouble > UINT32_MAX || request_id->valuedouble != static_cast<uint32_t>(request_id->valuedouble)) {
            zero(&current, sizeof(current)); delete_request(request); return ESP_ERR_INVALID_ARG;
        }
        ProbeRecord snapshot{};
        portENTER_CRITICAL(&probe_mux);
        const bool found = probe_record.id == static_cast<uint32_t>(request_id->valuedouble);
        if (found) snapshot = probe_record;
        portEXIT_CRITICAL(&probe_mux);
        if (!found) { snapshot.id = static_cast<uint32_t>(request_id->valuedouble); snapshot.status = ProbeStatus::Failed;
            std::snprintf(snapshot.error, sizeof(snapshot.error), "probe-result-expired"); }
        zero(&current, sizeof(current)); delete_request(request);
        esp_err_t result = send_probe_state(output, output_len, snapshot);
        zero(&snapshot, sizeof(snapshot));
        return result;
    }
    const bool is_probe = std::strcmp(op->valuestring, "probe") == 0;
    const bool is_save = std::strcmp(op->valuestring, "save") == 0;
    if (!is_probe && !is_save) {
        zero(&current, sizeof(current)); delete_request(request); return ESP_ERR_INVALID_ARG;
    }
    StoredConfig next{};
    const esp_err_t candidate_result = build_candidate(request, current, next);
    if (candidate_result != ESP_OK) {
        zero(&current, sizeof(current)); zero(&next, sizeof(next)); delete_request(request); return candidate_result;
    }
    if (is_probe) {
        delete_request(request);
        zero(&current, sizeof(current));
        if (!next.enabled) { zero(&next, sizeof(next)); return ESP_ERR_INVALID_ARG; }
        portENTER_CRITICAL(&probe_mux);
        if (probe_record.status == ProbeStatus::Queued || probe_record.status == ProbeStatus::Running ||
            probe_record.status == ProbeStatus::Committing) {
            portEXIT_CRITICAL(&probe_mux); zero(&next, sizeof(next));
            return send_error(output, output_len, "probe-running");
        }
        zero(&probe_record, sizeof(probe_record));
        zero(&probe_config, sizeof(probe_config));
        probe_record.id = next_probe_id++;
        if (!probe_record.id) probe_record.id = next_probe_id++;
        probe_record.status = ProbeStatus::Queued;
        probe_config = next;
        const uint32_t request_id = probe_record.id;
        portEXIT_CRITICAL(&probe_mux);
        zero(&next, sizeof(next));

        network::Job job{};
        job.id = request_id;
        job.kind = network::JobKind::Socks5ProxyProbe;
        job.priority = network::JobPriority::Interactive;
        job.maxAttempts = 1;
        job.deadlineUs = esp_timer_get_time() + PROBE_DEADLINE_US;
        job.payloadLength = sizeof(request_id);
        std::memcpy(job.payload, &request_id, sizeof(request_id));
        const esp_err_t submitted = network::submit(job);
        zero(&job, sizeof(job));
        if (submitted != ESP_OK) {
            portENTER_CRITICAL(&probe_mux);
            if (probe_record.id == request_id && probe_record.status == ProbeStatus::Queued) {
                probe_record.status = ProbeStatus::Failed;
                std::snprintf(probe_record.error, sizeof(probe_record.error), "scheduler-busy");
                zero(&probe_config, sizeof(probe_config));
            }
            portEXIT_CRITICAL(&probe_mux);
        }
        ProbeRecord snapshot{};
        portENTER_CRITICAL(&probe_mux);
        snapshot = probe_record;
        portEXIT_CRITICAL(&probe_mux);
        const esp_err_t result = send_probe_state(output, output_len, snapshot);
        zero(&snapshot, sizeof(snapshot));
        return result;
    }

    const bool enabled_next = next.enabled;
    portENTER_CRITICAL(&probe_mux);
    if (probe_record.status == ProbeStatus::Queued || probe_record.status == ProbeStatus::Running ||
        probe_record.status == ProbeStatus::Committing) {
        portEXIT_CRITICAL(&probe_mux); zero(&current, sizeof(current)); zero(&next, sizeof(next));
        delete_request(request); return send_error(output, output_len, "probe-running");
    }
    if (enabled_next && probe_record.status != ProbeStatus::Succeeded) {
        portEXIT_CRITICAL(&probe_mux); zero(&current, sizeof(current)); zero(&next, sizeof(next));
        delete_request(request); return send_error(output, output_len, "probe-required");
    }
    probe_record.status = ProbeStatus::Committing;
    portEXIT_CRITICAL(&probe_mux);
    bool changed = false;
    esp_err_t result = settings.replace(next, changed);
    zero(&current, sizeof(current)); zero(&next, sizeof(next));
    delete_request(request);
    portENTER_CRITICAL(&probe_mux);
    if (result == ESP_OK || !enabled_next) {
        zero(&probe_record, sizeof(probe_record));
        zero(&probe_config, sizeof(probe_config));
    } else {
        probe_record.status = ProbeStatus::Succeeded;
    }
    portEXIT_CRITICAL(&probe_mux);
    if (result != ESP_OK) return result;
    StoredConfig saved{};
    settings.read([&](const StoredConfig &value, uint32_t) { saved = value; });
    cJSON *response = cJSON_CreateObject();
    if (!response) { zero(&saved, sizeof(saved)); return ESP_ERR_NO_MEM; }
    result = make_public(saved, response);
    zero(&saved, sizeof(saved));
    return result == ESP_OK ? send_json(output, output_len, response) : (cJSON_Delete(response), result);
}

int route_connect(int fd, const sockaddr *address, socklen_t address_len,
                  int (*direct_connect)(int, const sockaddr *, socklen_t)) {
    if (!address || !address_len) return direct_connect(fd, address, address_len);
    if (address->sa_family == AF_INET && address_len < sizeof(sockaddr_in))
        return direct_connect(fd, address, address_len);
    if (address->sa_family == AF_INET6 && address_len < sizeof(sockaddr_in6))
        return direct_connect(fd, address, address_len);
    if ((address->sa_family != AF_INET && address->sa_family != AF_INET6) ||
        private_target(address)) return direct_connect(fd, address, address_len);
    // Unproxied public connections use only the small enabled check; the fixed
    // credential copy is placed on the stack only when proxying is enabled.
    if (!proxy_enabled()) return direct_connect(fd, address, address_len);
    return connect_via_proxy(fd, address, address_len);
}

}  // namespace

esp_err_t init() {
    if (!handshake_mutex) handshake_mutex = xSemaphoreCreateMutexStatic(&handshake_mutex_storage);
    if (!handshake_mutex) return ESP_ERR_NO_MEM;
    return settings.load("socks5_v1", validate);
}

esp_err_t register_network_handler() {
    return network::register_handler(network::JobKind::Socks5ProxyProbe, run_probe, complete_probe, nullptr);
}

esp_err_t register_endpoint() {
    return wifi_prov_mgr_endpoint_register("socks5-config", config_endpoint, nullptr);
}

}  // namespace socks5_proxy

extern "C" int __wrap_lwip_connect(int fd, const struct sockaddr *address, socklen_t address_len) {
    return socks5_proxy::route_connect(fd, address, address_len, __real_lwip_connect);
}
