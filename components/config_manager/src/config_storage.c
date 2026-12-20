#include "config_manager_internal.h"

#include "esp_log.h"
#include "nvs_flash.h"

#include <stdlib.h>
#include <string.h>

static const char *TAG = "config_storage";
static nvs_handle_t s_handle;
static bool s_ready;

static const char *slot_key(uint8_t slot)
{
    return slot == 0U
               ? CONFIG_MANAGER_SLOT_A_KEY
               : CONFIG_MANAGER_SLOT_B_KEY;
}

static bool models_equal(
    const config_manager_model_t *left,
    const config_manager_model_t *right)
{
    return memcmp(left, right, sizeof(*left)) == 0;
}

static esp_err_t read_slot(
    uint8_t slot,
    config_manager_model_t *model)
{
    size_t size = 0U;
    esp_err_t err = nvs_get_blob(s_handle, slot_key(slot), NULL, &size);
    if (err != ESP_OK) {
        return err;
    }
    if (size == 0U || size > CONFIG_MANAGER_MAX_RECORD_SIZE) {
        return ESP_ERR_INVALID_SIZE;
    }

    uint8_t *buffer = malloc(size);
    if (buffer == NULL) {
        return ESP_ERR_NO_MEM;
    }

    size_t read_size = size;
    err = nvs_get_blob(s_handle, slot_key(slot), buffer, &read_size);
    if (err == ESP_OK && read_size != size) {
        err = ESP_ERR_INVALID_SIZE;
    }
    if (err == ESP_OK) {
        err = config_deserialize_model(buffer, size, model);
    }
    free(buffer);
    return err;
}

esp_err_t config_storage_init(void)
{
    if (s_ready) {
        return ESP_ERR_INVALID_STATE;
    }

    esp_err_t err = nvs_flash_init_partition(CONFIG_MANAGER_PARTITION_LABEL);
    if (err != ESP_OK) {
        ESP_LOGE(
            TAG,
            "config NVS initialization failed: %s; partition was not erased",
            esp_err_to_name(err));
        return err;
    }

    err = nvs_open_from_partition(
        CONFIG_MANAGER_PARTITION_LABEL,
        CONFIG_MANAGER_NAMESPACE,
        NVS_READWRITE,
        &s_handle);
    if (err != ESP_OK) {
        nvs_flash_deinit_partition(CONFIG_MANAGER_PARTITION_LABEL);
        ESP_LOGE(TAG, "config namespace open failed: %s", esp_err_to_name(err));
        return err;
    }

    s_ready = true;
    return ESP_OK;
}

esp_err_t config_storage_deinit(void)
{
    if (!s_ready) {
        return ESP_OK;
    }
    nvs_close(s_handle);
    s_handle = 0;
    s_ready = false;
    return nvs_flash_deinit_partition(CONFIG_MANAGER_PARTITION_LABEL);
}

bool config_storage_is_ready(void)
{
    return s_ready;
}

esp_err_t config_storage_load(
    config_manager_model_t *model,
    config_storage_load_info_t *info)
{
    if (!s_ready || model == NULL || info == NULL) {
        return ESP_ERR_INVALID_STATE;
    }

    memset(info, 0, sizeof(*info));
    config_manager_model_t *candidates = calloc(2U, sizeof(*candidates));
    if (candidates == NULL) {
        return ESP_ERR_NO_MEM;
    }
    esp_err_t errors[2] = {ESP_ERR_NVS_NOT_FOUND, ESP_ERR_NVS_NOT_FOUND};

    for (uint8_t slot = 0U; slot < 2U; ++slot) {
        errors[slot] = read_slot(slot, &candidates[slot]);
        if (errors[slot] == ESP_OK) {
            info->has_valid_snapshot = true;
        } else if (errors[slot] == ESP_ERR_NOT_SUPPORTED) {
            info->had_unsupported_schema = true;
        } else if (errors[slot] != ESP_ERR_NVS_NOT_FOUND) {
            info->had_invalid_slot = true;
        }
    }

    if (!info->has_valid_snapshot) {
        esp_err_t result;
        if (info->had_unsupported_schema) {
            result = ESP_ERR_NOT_SUPPORTED;
        } else if (info->had_invalid_slot) {
            result = ESP_ERR_INVALID_CRC;
        } else {
            result = ESP_ERR_NVS_NOT_FOUND;
        }
        free(candidates);
        return result;
    }

    if (errors[0] == ESP_OK &&
        errors[1] == ESP_OK &&
        candidates[0].generation == candidates[1].generation &&
        !models_equal(&candidates[0], &candidates[1])) {
        /*
         * Equal generations with different content cannot be ordered safely.
         * Preserve both records and let the caller use defaults in RAM.
         */
        info->had_invalid_slot = true;
        free(candidates);
        return ESP_ERR_INVALID_CRC;
    }

    if (errors[0] == ESP_OK &&
        (errors[1] != ESP_OK ||
         candidates[0].generation >= candidates[1].generation)) {
        *model = candidates[0];
        info->active_slot = 0U;
    } else {
        *model = candidates[1];
        info->active_slot = 1U;
    }

    free(candidates);
    return ESP_OK;
}

esp_err_t config_storage_save(
    const config_manager_model_t *model,
    uint8_t slot)
{
    if (!s_ready || model == NULL || slot > 1U) {
        return ESP_ERR_INVALID_STATE;
    }
    esp_err_t err = config_validate_model(model);
    if (err != ESP_OK) {
        return err;
    }

    uint8_t *buffer = malloc(CONFIG_MANAGER_MAX_RECORD_SIZE);
    if (buffer == NULL) {
        return ESP_ERR_NO_MEM;
    }
    size_t length = 0U;
    err = config_serialize_model(
        model,
        buffer,
        CONFIG_MANAGER_MAX_RECORD_SIZE,
        &length);
    if (err != ESP_OK) {
        free(buffer);
        return err;
    }

    err = nvs_set_blob(s_handle, slot_key(slot), buffer, length);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "config snapshot write failed: %s", esp_err_to_name(err));
        free(buffer);
        return err;
    }
    err = nvs_commit(s_handle);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "config snapshot commit failed: %s", esp_err_to_name(err));
        free(buffer);
        return err;
    }

    config_manager_model_t *verified = malloc(sizeof(*verified));
    if (verified == NULL) {
        free(buffer);
        return ESP_ERR_NO_MEM;
    }
    err = read_slot(slot, verified);
    if (err != ESP_OK || verified->generation != model->generation) {
        ESP_LOGE(TAG, "config snapshot read-back verification failed");
        err = err == ESP_OK ? ESP_ERR_INVALID_CRC : err;
    }
    free(verified);
    free(buffer);
    return err;
}

esp_err_t config_storage_reset(void)
{
    if (!s_ready) {
        return ESP_ERR_INVALID_STATE;
    }

    nvs_close(s_handle);
    s_handle = 0;
    s_ready = false;

    esp_err_t err = nvs_flash_deinit_partition(CONFIG_MANAGER_PARTITION_LABEL);
    if (err != ESP_OK) {
        return err;
    }
    err = nvs_flash_erase_partition(CONFIG_MANAGER_PARTITION_LABEL);
    if (err != ESP_OK) {
        return err;
    }
    return config_storage_init();
}
