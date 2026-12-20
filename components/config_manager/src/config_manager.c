#include "config_manager_internal.h"
#include "config_manager/config_manager_credentials.h"

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#include <stdlib.h>
#include <string.h>

static const char *TAG = "config_manager";

typedef struct {
    bool initialized;
    SemaphoreHandle_t mutex;
    config_manager_model_t model;
    uint8_t active_slot;
    config_manager_status_t status;
} config_manager_context_t;

static config_manager_context_t s_context;

static void model_defaults(config_manager_model_t *model)
{
    memset(model, 0, sizeof(*model));
    model->schema_version = CONFIG_MANAGER_SCHEMA_VERSION;
    model->generation = 1U;
}

static esp_err_t lock_context(void)
{
    if (!s_context.initialized || s_context.mutex == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    return xSemaphoreTake(s_context.mutex, portMAX_DELAY) == pdTRUE
               ? ESP_OK
               : ESP_ERR_TIMEOUT;
}

static void unlock_context(void)
{
    xSemaphoreGive(s_context.mutex);
}

static void set_status(
    config_manager_status_code_t code,
    esp_err_t error)
{
    s_context.status.code = code;
    s_context.status.schema_version = s_context.model.schema_version;
    s_context.status.generation = s_context.model.generation;
    s_context.status.wifi_profile_count = s_context.model.wifi_profile_count;
    s_context.status.last_error = error;
    s_context.status.storage_ready = config_storage_is_ready();
    s_context.status.credentials_encrypted = false;
}

static esp_err_t persist_candidate(
    const config_manager_model_t *candidate)
{
    uint8_t target_slot = s_context.active_slot == 0U ? 1U : 0U;
    esp_err_t err = config_storage_save(candidate, target_slot);
    if (err != ESP_OK) {
        set_status(CONFIG_MANAGER_STATUS_STORAGE_ERROR, err);
        return err;
    }
    s_context.model = *candidate;
    s_context.active_slot = target_slot;
    set_status(CONFIG_MANAGER_STATUS_PERSISTED, ESP_OK);
    return ESP_OK;
}

static void fill_view(
    const config_manager_wifi_profile_model_t *source,
    config_manager_wifi_profile_view_t *destination)
{
    memset(destination, 0, sizeof(*destination));
    destination->profile_id = source->profile_id;
    destination->ssid_len = source->ssid_len;
    memcpy(destination->ssid, source->ssid, source->ssid_len);
    destination->priority = source->priority;
    destination->security_type = source->security_type;
    destination->hidden = source->hidden;
}

static int find_profile(uint32_t profile_id)
{
    for (size_t i = 0; i < s_context.model.wifi_profile_count; ++i) {
        if (s_context.model.wifi_profiles[i].profile_id == profile_id) {
            return (int)i;
        }
    }
    return -1;
}

static bool ssid_exists(
    const config_manager_model_t *model,
    const uint8_t *ssid,
    size_t ssid_len,
    int ignored_index)
{
    for (size_t i = 0; i < model->wifi_profile_count; ++i) {
        if ((int)i == ignored_index) {
            continue;
        }
        if (model->wifi_profiles[i].ssid_len == ssid_len &&
            memcmp(model->wifi_profiles[i].ssid, ssid, ssid_len) == 0) {
            return true;
        }
    }
    return false;
}

esp_err_t config_manager_init(void)
{
    if (s_context.initialized) {
        return ESP_ERR_INVALID_STATE;
    }

    memset(&s_context, 0, sizeof(s_context));
    model_defaults(&s_context.model);
    s_context.status.code = CONFIG_MANAGER_STATUS_UNINITIALIZED;
    s_context.mutex = xSemaphoreCreateMutex();
    if (s_context.mutex == NULL) {
        return ESP_ERR_NO_MEM;
    }
    s_context.initialized = true;

    esp_err_t err = config_storage_init();
    if (err != ESP_OK) {
        if (err == ESP_ERR_NVS_NO_FREE_PAGES ||
            err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
            set_status(CONFIG_MANAGER_STATUS_RECOVERY_REQUIRED, err);
        } else {
            set_status(CONFIG_MANAGER_STATUS_STORAGE_ERROR, err);
        }
        return err;
    }

    config_storage_load_info_t info;
    err = config_storage_load(&s_context.model, &info);
    if (err == ESP_OK) {
        s_context.active_slot = info.active_slot;
        set_status(
            info.had_invalid_slot || info.had_unsupported_schema
                ? CONFIG_MANAGER_STATUS_RECOVERED_PREVIOUS_SNAPSHOT
                : CONFIG_MANAGER_STATUS_PERSISTED,
            ESP_OK);
        return ESP_OK;
    }

    if (err == ESP_ERR_NVS_NOT_FOUND) {
        model_defaults(&s_context.model);
        s_context.active_slot = 1U;
        err = config_storage_save(&s_context.model, 0U);
        if (err == ESP_OK) {
            s_context.active_slot = 0U;
            set_status(CONFIG_MANAGER_STATUS_PERSISTED, ESP_OK);
            return ESP_OK;
        }
        set_status(CONFIG_MANAGER_STATUS_DEFAULTS_IN_MEMORY, err);
        ESP_LOGW(
            TAG,
            "default configuration kept in RAM; persistence failed: %s",
            esp_err_to_name(err));
        return err;
    }

    model_defaults(&s_context.model);
    if (err == ESP_ERR_NOT_SUPPORTED) {
        set_status(CONFIG_MANAGER_STATUS_SCHEMA_UNSUPPORTED, err);
    } else {
        set_status(CONFIG_MANAGER_STATUS_CORRUPT_DATA, err);
    }
    ESP_LOGE(
        TAG,
        "persisted configuration was not loaded: %s; data was not erased",
        esp_err_to_name(err));
    return err;
}

esp_err_t config_manager_deinit(void)
{
    if (!s_context.initialized) {
        return ESP_OK;
    }
    esp_err_t err = lock_context();
    if (err != ESP_OK) {
        return err;
    }
    config_storage_deinit();
    unlock_context();
    vSemaphoreDelete(s_context.mutex);
    memset(&s_context, 0, sizeof(s_context));
    return ESP_OK;
}

esp_err_t config_manager_get_status(config_manager_status_t *status)
{
    if (status == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    esp_err_t err = lock_context();
    if (err != ESP_OK) {
        return err;
    }
    *status = s_context.status;
    unlock_context();
    return ESP_OK;
}

esp_err_t config_manager_get_wifi_profiles(
    config_manager_wifi_profile_view_t *profiles,
    size_t capacity,
    size_t *count)
{
    if (count == NULL || (capacity > 0U && profiles == NULL)) {
        return ESP_ERR_INVALID_ARG;
    }
    esp_err_t err = lock_context();
    if (err != ESP_OK) {
        return err;
    }
    *count = s_context.model.wifi_profile_count;
    if (capacity < *count) {
        unlock_context();
        return ESP_ERR_INVALID_SIZE;
    }
    for (size_t i = 0; i < *count; ++i) {
        fill_view(&s_context.model.wifi_profiles[i], &profiles[i]);
    }
    unlock_context();
    return ESP_OK;
}

esp_err_t config_manager_get_wifi_profile(
    uint32_t profile_id,
    config_manager_wifi_profile_view_t *profile)
{
    if (profile == NULL || profile_id == 0U) {
        return ESP_ERR_INVALID_ARG;
    }
    esp_err_t err = lock_context();
    if (err != ESP_OK) {
        return err;
    }
    int index = find_profile(profile_id);
    if (index < 0) {
        unlock_context();
        return ESP_ERR_NOT_FOUND;
    }
    fill_view(&s_context.model.wifi_profiles[index], profile);
    unlock_context();
    return ESP_OK;
}

esp_err_t config_manager_add_wifi_profile(
    const config_manager_wifi_profile_input_t *profile,
    uint32_t *profile_id)
{
    if (profile_id == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    esp_err_t err = config_validate_profile_input(profile);
    if (err != ESP_OK) {
        return err;
    }
    err = lock_context();
    if (err != ESP_OK) {
        return err;
    }
    if (!config_storage_is_ready()) {
        unlock_context();
        return s_context.status.last_error;
    }
    if (s_context.model.wifi_profile_count >=
        CONFIG_MANAGER_MAX_WIFI_PROFILES) {
        unlock_context();
        return ESP_ERR_NO_MEM;
    }
    if (ssid_exists(
            &s_context.model,
            profile->ssid,
            profile->ssid_len,
            -1)) {
        unlock_context();
        return ESP_ERR_INVALID_ARG;
    }

    uint32_t next_id = 1U;
    for (;;) {
        if (find_profile(next_id) < 0) {
            break;
        }
        if (next_id == UINT32_MAX) {
            unlock_context();
            return ESP_ERR_NO_MEM;
        }
        ++next_id;
    }

    config_manager_model_t *candidate = malloc(sizeof(*candidate));
    if (candidate == NULL) {
        unlock_context();
        return ESP_ERR_NO_MEM;
    }
    *candidate = s_context.model;
    config_manager_wifi_profile_model_t *created =
        &candidate->wifi_profiles[candidate->wifi_profile_count];
    memset(created, 0, sizeof(*created));
    created->profile_id = next_id;
    created->ssid_len = profile->ssid_len;
    memcpy(created->ssid, profile->ssid, profile->ssid_len);
    created->password_len = profile->password_len;
    memcpy(created->password, profile->password, profile->password_len);
    created->priority = profile->priority;
    created->security_type = profile->security_type;
    created->hidden = profile->hidden;
    ++candidate->wifi_profile_count;
    ++candidate->generation;

    err = persist_candidate(candidate);
    free(candidate);
    if (err == ESP_OK) {
        *profile_id = next_id;
    }
    unlock_context();
    return err;
}

esp_err_t config_manager_update_wifi_profile(
    uint32_t profile_id,
    const config_manager_wifi_profile_input_t *profile)
{
    if (profile_id == 0U) {
        return ESP_ERR_INVALID_ARG;
    }
    esp_err_t err = config_validate_profile_input(profile);
    if (err != ESP_OK) {
        return err;
    }
    err = lock_context();
    if (err != ESP_OK) {
        return err;
    }
    if (!config_storage_is_ready()) {
        unlock_context();
        return s_context.status.last_error;
    }
    int index = find_profile(profile_id);
    if (index < 0) {
        unlock_context();
        return ESP_ERR_NOT_FOUND;
    }
    if (ssid_exists(
            &s_context.model,
            profile->ssid,
            profile->ssid_len,
            index)) {
        unlock_context();
        return ESP_ERR_INVALID_ARG;
    }

    config_manager_model_t *candidate = malloc(sizeof(*candidate));
    if (candidate == NULL) {
        unlock_context();
        return ESP_ERR_NO_MEM;
    }
    *candidate = s_context.model;
    config_manager_wifi_profile_model_t *updated =
        &candidate->wifi_profiles[index];
    updated->ssid_len = profile->ssid_len;
    memset(updated->ssid, 0, sizeof(updated->ssid));
    memcpy(updated->ssid, profile->ssid, profile->ssid_len);
    updated->password_len = profile->password_len;
    memset(updated->password, 0, sizeof(updated->password));
    memcpy(updated->password, profile->password, profile->password_len);
    updated->priority = profile->priority;
    updated->security_type = profile->security_type;
    updated->hidden = profile->hidden;
    ++candidate->generation;

    err = persist_candidate(candidate);
    free(candidate);
    unlock_context();
    return err;
}

esp_err_t config_manager_remove_wifi_profile(uint32_t profile_id)
{
    if (profile_id == 0U) {
        return ESP_ERR_INVALID_ARG;
    }
    esp_err_t err = lock_context();
    if (err != ESP_OK) {
        return err;
    }
    if (!config_storage_is_ready()) {
        unlock_context();
        return s_context.status.last_error;
    }
    int index = find_profile(profile_id);
    if (index < 0) {
        unlock_context();
        return ESP_ERR_NOT_FOUND;
    }

    config_manager_model_t *candidate = malloc(sizeof(*candidate));
    if (candidate == NULL) {
        unlock_context();
        return ESP_ERR_NO_MEM;
    }
    *candidate = s_context.model;
    for (size_t i = (size_t)index;
         i + 1U < candidate->wifi_profile_count;
         ++i) {
        candidate->wifi_profiles[i] = candidate->wifi_profiles[i + 1U];
    }
    memset(
        &candidate->wifi_profiles[candidate->wifi_profile_count - 1U],
        0,
        sizeof(candidate->wifi_profiles[0]));
    --candidate->wifi_profile_count;
    ++candidate->generation;

    err = persist_candidate(candidate);
    free(candidate);
    unlock_context();
    return err;
}

esp_err_t config_manager_get_wifi_credential(
    uint32_t profile_id,
    uint8_t *password,
    size_t capacity,
    size_t *length)
{
    if (password == NULL || length == NULL || profile_id == 0U) {
        return ESP_ERR_INVALID_ARG;
    }
    esp_err_t err = lock_context();
    if (err != ESP_OK) {
        return err;
    }
    int index = find_profile(profile_id);
    if (index < 0) {
        unlock_context();
        return ESP_ERR_NOT_FOUND;
    }
    const config_manager_wifi_profile_model_t *profile =
        &s_context.model.wifi_profiles[index];
    *length = profile->password_len;
    if (capacity < profile->password_len) {
        unlock_context();
        return ESP_ERR_INVALID_SIZE;
    }
    memcpy(password, profile->password, profile->password_len);
    unlock_context();
    return ESP_OK;
}

esp_err_t config_manager_reset_persistent_storage(void)
{
    esp_err_t err = lock_context();
    if (err != ESP_OK) {
        return err;
    }
    err = config_storage_reset();
    if (err == ESP_OK) {
        model_defaults(&s_context.model);
        s_context.active_slot = 1U;
        err = config_storage_save(&s_context.model, 0U);
        if (err == ESP_OK) {
            s_context.active_slot = 0U;
            set_status(CONFIG_MANAGER_STATUS_PERSISTED, ESP_OK);
        }
    }
    if (err != ESP_OK) {
        set_status(CONFIG_MANAGER_STATUS_STORAGE_ERROR, err);
    }
    unlock_context();
    return err;
}
