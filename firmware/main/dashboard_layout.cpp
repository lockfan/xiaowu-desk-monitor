#include "dashboard_layout.hpp"
#include "component_config_manager.hpp"

#include <cstdio>
#include <cstring>
#include "cJSON.h"
#include "component_storage.hpp"
#include "wifi_provisioning/manager.h"
#include "component_runtime.hpp"

namespace dashboard_layout {
namespace {
constexpr char NVS_KEY[] = "dash_layout";
using LayoutTransaction = component::ReplaceTransaction<Item, max_instances, Snapshot>;

component::Settings<Snapshot> settings;
LayoutTransaction transaction;
bool initialized = false;
constexpr uint32_t LAYOUT_COMMIT_OWNER_TAG = 0x444C4159U;
StaticSemaphore_t commit_state_mutex_storage;
SemaphoreHandle_t commit_state_mutex = xSemaphoreCreateMutexStatic(&commit_state_mutex_storage);
uint32_t commit_request_id = 0;
bool commit_pending = false;
bool commit_complete = false;
esp_err_t commit_result = ESP_OK;

esp_err_t validate_store(const Snapshot &snapshot) {
    if (snapshot.schema == 0 && snapshot.revision == 0 && snapshot.count == 0) return ESP_OK;
    // Retain legacy multi-clock layouts for readback/removal. New commits and
    // rendering enforce the single device time reference without deleting data.
    return valid_snapshot(snapshot, false) ? ESP_OK : ESP_ERR_INVALID_STATE;
}

const char *record_id(const Item &item) { return item.id; }

bool decode_item(const cJSON *request, Item &item) {
    const cJSON *id = cJSON_GetObjectItemCaseSensitive(request, "id");
    const cJSON *kind = cJSON_GetObjectItemCaseSensitive(request, "kind");
    const cJSON *column = cJSON_GetObjectItemCaseSensitive(request, "col");
    const cJSON *row = cJSON_GetObjectItemCaseSensitive(request, "row");
    const cJSON *columns = cJSON_GetObjectItemCaseSensitive(request, "w");
    const cJSON *rows = cJSON_GetObjectItemCaseSensitive(request, "h");
    const cJSON *enabled = cJSON_GetObjectItemCaseSensitive(request, "enabled");
    const cJSON *language = cJSON_GetObjectItemCaseSensitive(request, "language");
    if (!cJSON_IsString(id) || !cJSON_IsString(kind) || !cJSON_IsNumber(column) ||
        !cJSON_IsNumber(row) || !cJSON_IsNumber(columns) || !cJSON_IsNumber(rows) ||
        !cJSON_IsBool(enabled) || column->valuedouble != column->valueint ||
        row->valuedouble != row->valueint || columns->valuedouble != columns->valueint ||
        rows->valuedouble != rows->valueint || column->valueint < 1 || column->valueint > 3 ||
        row->valueint < 1 || row->valueint > 6 || columns->valueint < 1 || columns->valueint > 3 ||
        rows->valueint < 1 || rows->valueint > 6 || !valid_id(id->valuestring) || !valid_kind(kind->valuestring))
        return false;
    std::strncpy(item.id, id->valuestring, sizeof(item.id) - 1);
    std::strncpy(item.kind, kind->valuestring, sizeof(item.kind) - 1);
    if (language) {
        if (!cJSON_IsString(language) || !language->valuestring) return false;
        if (std::strcmp(language->valuestring, "zh") == 0) item.language = 1;
        else if (std::strcmp(language->valuestring, "en") == 0) item.language = 2;
        else return false;
    }
    item.column = static_cast<uint8_t>(column->valueint);
    item.row = static_cast<uint8_t>(row->valueint);
    item.columns = static_cast<uint8_t>(columns->valueint);
    item.rows = static_cast<uint8_t>(rows->valueint);
    item.enabled = cJSON_IsTrue(enabled) ? 1 : 0;
    return valid_item(item);
}

esp_err_t commit_items(const Item *items, size_t count, Snapshot &next) {
    if (count > max_instances || (count && !items)) return ESP_ERR_INVALID_SIZE;
    next.schema = schema_version;
    next.count = static_cast<uint8_t>(count);
    if (count) std::memcpy(next.items, items, count * sizeof(Item));
    settings.read([&](const Snapshot &stored, uint32_t) {
        const bool same = stored.schema == schema_version && stored.count == count &&
            (!count || std::memcmp(stored.items, items, count * sizeof(Item)) == 0);
        next.revision = same ? stored.revision :
            (stored.revision == UINT32_MAX ? 1 : stored.revision + 1);
    });
    if (!valid_snapshot(next)) return ESP_ERR_INVALID_ARG;
    bool changed = false;
    const esp_err_t result=settings.replace(next, changed);
    if(result==ESP_OK && changed) component_runtime_notify(COMPONENT_EVENT_CONFIG_CHANGED);
    return result;
}

esp_err_t commit_layout_work(void *) {
    return transaction.commit(commit_items);
}

void complete_layout_work(void *, esp_err_t result) {
    (void)result;
    if (!commit_state_mutex || xSemaphoreTake(commit_state_mutex, portMAX_DELAY) != pdTRUE) return;
    commit_pending = false;
    commit_complete = true;
    commit_result = result;
    xSemaphoreGive(commit_state_mutex);
}

esp_err_t submit_layout_commit(uint32_t &request_id) {
    request_id = 0;
    if (!commit_state_mutex || xSemaphoreTake(commit_state_mutex, 0) != pdTRUE)
        return ESP_ERR_TIMEOUT;
    if (commit_pending) {
        xSemaphoreGive(commit_state_mutex);
        return ESP_ERR_INVALID_STATE;
    }
    ++commit_request_id;
    if (!commit_request_id) ++commit_request_id;
    request_id = commit_request_id;
    commit_pending = true;
    commit_complete = false;
    commit_result = ESP_OK;
    xSemaphoreGive(commit_state_mutex);

    const esp_err_t submitted = component::settings_work_submit_with_completion(
        &LAYOUT_COMMIT_OWNER_TAG, commit_layout_work, complete_layout_work, nullptr);
    if (submitted == ESP_OK) return ESP_OK;
    if (xSemaphoreTake(commit_state_mutex, portMAX_DELAY) == pdTRUE) {
        if (commit_request_id == request_id && commit_pending) {
            commit_pending = false;
            commit_complete = true;
            commit_result = submitted;
        }
        xSemaphoreGive(commit_state_mutex);
    }
    return submitted;
}

esp_err_t read_layout_commit(uint32_t request_id, bool &pending, bool &complete,
                             esp_err_t &result) {
    pending = false;
    complete = false;
    result = ESP_OK;
    if (!commit_state_mutex || xSemaphoreTake(commit_state_mutex, 0) != pdTRUE)
        return ESP_ERR_TIMEOUT;
    if (!request_id || request_id != commit_request_id || (!commit_pending && !commit_complete)) {
        xSemaphoreGive(commit_state_mutex);
        return ESP_ERR_NOT_FOUND;
    }
    pending = commit_pending;
    complete = commit_complete;
    result = commit_result;
    xSemaphoreGive(commit_state_mutex);
    return ESP_OK;
}

const char *error_name(esp_err_t result) {
    if (result == ESP_ERR_INVALID_SIZE) return "active-limit";
    if (result == ESP_ERR_NO_MEM) return "capacity";
    if (result == ESP_ERR_INVALID_STATE) return "transaction-state";
    if (result == ESP_ERR_INVALID_ARG) return "invalid-layout";
    if (result == ESP_ERR_TIMEOUT) return "storage-busy";
    if (result == ESP_ERR_NOT_FOUND) return "request-not-found";
    return "storage";
}

esp_err_t endpoint(uint32_t, const uint8_t *input, ssize_t input_size,
                   uint8_t **output, ssize_t *output_size, void *) {
    if (!input || !output || !output_size || input_size <= 0 ||
        static_cast<size_t>(input_size) > max_replace_request_bytes) return ESP_ERR_INVALID_ARG;
    *output = nullptr;
    *output_size = 0;
    cJSON *request = cJSON_ParseWithLength(reinterpret_cast<const char *>(input), static_cast<size_t>(input_size));
    if (!request || !cJSON_IsObject(request)) { cJSON_Delete(request); return ESP_ERR_INVALID_ARG; }
    const cJSON *op = cJSON_GetObjectItemCaseSensitive(request, "op");
    char operation[32]{};
    if (cJSON_IsString(op) && op->valuestring && std::strlen(op->valuestring) < sizeof(operation))
        std::strcpy(operation, op->valuestring);
    esp_err_t result = ESP_ERR_INVALID_ARG;
    bool include_commit_status = false;
    bool response_pending = false;
    bool response_complete = false;
    uint32_t response_request_id = 0;
    if (std::strcmp(operation, "replace-begin") == 0) {
        result = initialized ? transaction.begin() : ESP_ERR_INVALID_STATE;
    }
    else if (std::strcmp(operation, "replace-put") == 0) {
        Item item{};
        result = decode_item(request, item) ? transaction.put(item, record_id) : ESP_ERR_INVALID_ARG;
    } else if (std::strcmp(operation, "replace-commit") == 0) {
        result = submit_layout_commit(response_request_id);
        include_commit_status = result == ESP_OK;
        response_pending = result == ESP_OK;
    } else if (std::strcmp(operation, "replace-status") == 0) {
        const cJSON *request_id_json = cJSON_GetObjectItemCaseSensitive(request, "requestId");
        if (!cJSON_IsNumber(request_id_json) || request_id_json->valuedouble != request_id_json->valueint ||
            request_id_json->valueint <= 0) {
            result = ESP_ERR_INVALID_ARG;
        } else {
            response_request_id = static_cast<uint32_t>(request_id_json->valueint);
            esp_err_t stored_result = ESP_OK;
            result = read_layout_commit(response_request_id, response_pending,
                response_complete, stored_result);
            include_commit_status = result == ESP_OK;
            if (result == ESP_OK && response_complete) result = stored_result;
        }
    } else if (std::strcmp(operation, "replace-abort") == 0) {
        transaction.abort();
        result = ESP_OK;
    }
    cJSON_Delete(request);
    const char *error = result == ESP_OK ? nullptr : error_name(result);
    cJSON *response = cJSON_CreateObject();
    if (!response) return ESP_ERR_NO_MEM;
    bool ok = cJSON_AddBoolToObject(response, "ok", result == ESP_OK) != nullptr;
    if (ok) ok = cJSON_AddStringToObject(response, "op", operation) != nullptr;
    if (ok && error) ok = cJSON_AddStringToObject(response, "error", error) != nullptr;
    if (ok && include_commit_status) ok =
        cJSON_AddNumberToObject(response, "requestId", response_request_id) != nullptr &&
        cJSON_AddBoolToObject(response, "pending", response_pending) != nullptr &&
        cJSON_AddBoolToObject(response, "complete", response_complete) != nullptr;
    char *json = ok ? cJSON_PrintUnformatted(response) : nullptr;
    cJSON_Delete(response);
    if (!json) return ESP_ERR_NO_MEM;
    *output = reinterpret_cast<uint8_t *>(json);
    *output_size = static_cast<ssize_t>(std::strlen(json));
    return ESP_OK;
}
} // namespace

esp_err_t init() {
    if (initialized) return ESP_OK;
    const esp_err_t result = settings.load(NVS_KEY, validate_store);
    if (result == ESP_OK) initialized = true;
    return result;
}

bool ready() { return initialized; }
esp_err_t replace_begin() { return initialized ? transaction.begin() : ESP_ERR_INVALID_STATE; }
esp_err_t replace_put(const Item &item) {
    return initialized && valid_item(item) ? transaction.put(item, record_id) : ESP_ERR_INVALID_ARG;
}
esp_err_t replace_commit() { return initialized ? transaction.commit(commit_items) : ESP_ERR_INVALID_STATE; }
void replace_abort() { transaction.abort(); }
esp_err_t copy_snapshot(Snapshot &snapshot) {
    if (component_config::ready()) {
        uint32_t revision = 0;
        return component_config::copy_layout(snapshot, revision);
    }
    if (!initialized) {
        const esp_err_t result = init();
        if (result != ESP_OK) return result;
    }
    settings.read([&](const Snapshot &stored, uint32_t) { snapshot = stored; });
    if (snapshot.schema == 0 && snapshot.count == 0) return ESP_OK;
    return valid_snapshot(snapshot, false) ? ESP_OK : ESP_ERR_INVALID_STATE;
}
esp_err_t has_items(bool &has_items) {
    has_items = false;
    if (component_config::ready()) {
        return component_config::has_layout_items(has_items);
    }
    if (!initialized) {
        const esp_err_t result = init();
        if (result != ESP_OK) return result;
    }
    settings.read([&](const Snapshot &stored, uint32_t) {
        has_items = stored.count != 0;
    });
    return ESP_OK;
}
esp_err_t copy_clock_id(char (&id)[id_capacity]) {
    id[0]='\0';
    if (component_config::ready()) {
        return component_config::copy_clock_id(id);
    }
    if(!initialized) return ESP_ERR_INVALID_STATE;
    bool duplicate=false;
    settings.read([&](const Snapshot &stored, uint32_t) {
        for(size_t i=0;i<stored.count;++i) {
            const auto &item=stored.items[i];
            if(!item.enabled || std::strcmp(item.kind,"clock")!=0) continue;
            if(id[0]) { duplicate=true; break; }
            std::strncpy(id,item.id,id_capacity-1);
        }
    });
    if(duplicate) { id[0]='\0'; return ESP_ERR_INVALID_STATE; }
    return ESP_OK;
}
esp_err_t build_component_index(const Snapshot &snapshot,
                                dashboard_field_index::Component *components,
                                size_t capacity, size_t &count) {
    count = 0;
    if (snapshot.schema == 0 && snapshot.revision == 0 && snapshot.count == 0) return ESP_OK;
    if (!valid_snapshot(snapshot)) return ESP_ERR_INVALID_STATE;
    if (!dashboard_field_index::build(snapshot, components, capacity, count))
        return ESP_ERR_INVALID_SIZE;
    return ESP_OK;
}
esp_err_t register_endpoint() {
    if (!initialized) return ESP_ERR_INVALID_STATE;
    return wifi_prov_mgr_endpoint_register("dashboard-layout", endpoint, nullptr);
}
} // namespace dashboard_layout
