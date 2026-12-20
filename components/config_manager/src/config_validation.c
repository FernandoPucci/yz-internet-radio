#include "config_manager_internal.h"

#include "esp_err.h"

#include <string.h>

static bool same_bytes(
    const uint8_t *left,
    size_t left_len,
    const uint8_t *right,
    size_t right_len)
{
    return left_len == right_len &&
           (left_len == 0U || memcmp(left, right, left_len) == 0);
}

esp_err_t config_validate_profile_input(
    const config_manager_wifi_profile_input_t *profile)
{
    if (profile == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (profile->ssid_len == 0U ||
        profile->ssid_len > CONFIG_MANAGER_WIFI_SSID_MAX_LEN) {
        return ESP_ERR_INVALID_SIZE;
    }
    if (profile->password_len > CONFIG_MANAGER_WIFI_PASSWORD_MAX_LEN) {
        return ESP_ERR_INVALID_SIZE;
    }

    switch (profile->security_type) {
    case CONFIG_MANAGER_WIFI_SECURITY_OPEN:
        return profile->password_len == 0U ? ESP_OK : ESP_ERR_INVALID_ARG;
    case CONFIG_MANAGER_WIFI_SECURITY_WPA2_PSK:
        if (profile->password_len < 8U) {
            return ESP_ERR_INVALID_SIZE;
        }
        return ESP_OK;
    default:
        return ESP_ERR_NOT_SUPPORTED;
    }
}

esp_err_t config_validate_model(const config_manager_model_t *model)
{
    if (model == NULL || model->schema_version != CONFIG_MANAGER_SCHEMA_VERSION ||
        model->generation == 0U ||
        model->wifi_profile_count > CONFIG_MANAGER_MAX_WIFI_PROFILES) {
        return ESP_ERR_INVALID_ARG;
    }

    for (size_t i = 0; i < model->wifi_profile_count; ++i) {
        const config_manager_wifi_profile_model_t *profile =
            &model->wifi_profiles[i];
        config_manager_wifi_profile_input_t input = {
            .ssid_len = profile->ssid_len,
            .password_len = profile->password_len,
            .priority = profile->priority,
            .security_type = profile->security_type,
            .hidden = profile->hidden,
        };
        memcpy(input.ssid, profile->ssid, profile->ssid_len);
        memcpy(input.password, profile->password, profile->password_len);

        if (profile->profile_id == 0U ||
            config_validate_profile_input(&input) != ESP_OK) {
            return ESP_ERR_INVALID_ARG;
        }

        for (size_t j = 0; j < i; ++j) {
            const config_manager_wifi_profile_model_t *other =
                &model->wifi_profiles[j];
            if (other->profile_id == profile->profile_id ||
                same_bytes(
                    other->ssid,
                    other->ssid_len,
                    profile->ssid,
                    profile->ssid_len)) {
                return ESP_ERR_INVALID_ARG;
            }
        }
    }

    return ESP_OK;
}
