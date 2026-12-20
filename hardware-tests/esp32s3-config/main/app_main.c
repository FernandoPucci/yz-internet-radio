#include "config_manager/config_manager.h"

#include "esp_log.h"
#include "nvs.h"

#include <string.h>

#define CAPACITY_TEST_ITERATIONS 1000U

static const char *TAG = "config_hw_test";

static void make_profile(
    config_manager_wifi_profile_input_t *profile,
    uint8_t index)
{
    memset(profile, 0, sizeof(*profile));
    profile->ssid_len = CONFIG_MANAGER_WIFI_SSID_MAX_LEN;
    profile->password_len = CONFIG_MANAGER_WIFI_PASSWORD_MAX_LEN;
    for (size_t i = 0; i < profile->ssid_len; ++i) {
        profile->ssid[i] = (uint8_t)(0x80U + index + i);
    }
    memset(profile->password, (int)('A' + index), profile->password_len);
    profile->priority = index;
    profile->security_type = CONFIG_MANAGER_WIFI_SECURITY_WPA2_PSK;
    profile->hidden = (index % 2U) != 0U;
}

void app_main(void)
{
    esp_err_t err = config_manager_init();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "ConfigManager initialization failed: %s",
                 esp_err_to_name(err));
        return;
    }

    static config_manager_wifi_profile_view_t profiles[
        CONFIG_MANAGER_MAX_WIFI_PROFILES];
    config_manager_status_t status = {0};
    size_t count = 0U;
    err = config_manager_get_wifi_profiles(
        profiles,
        CONFIG_MANAGER_MAX_WIFI_PROFILES,
        &count);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "profile query failed: %s", esp_err_to_name(err));
        return;
    }

    if (count == 0U) {
        for (uint8_t i = 0U; i < CONFIG_MANAGER_MAX_WIFI_PROFILES; ++i) {
            config_manager_wifi_profile_input_t input;
            uint32_t profile_id = 0U;
            make_profile(&input, i);
            err = config_manager_add_wifi_profile(&input, &profile_id);
            if (err != ESP_OK) {
                ESP_LOGE(TAG, "profile %u creation failed: %s",
                         (unsigned)i, esp_err_to_name(err));
                return;
            }
        }
        err = config_manager_get_wifi_profiles(
            profiles,
            CONFIG_MANAGER_MAX_WIFI_PROFILES,
            &count);
        if (err != ESP_OK || count != CONFIG_MANAGER_MAX_WIFI_PROFILES) {
            ESP_LOGE(TAG, "maximum profile set was not created");
            return;
        }
    } else if (count != CONFIG_MANAGER_MAX_WIFI_PROFILES) {
        ESP_LOGE(
            TAG,
            "unexpected persisted profile count: %zu (expected %u)",
            count,
            (unsigned)CONFIG_MANAGER_MAX_WIFI_PROFILES);
        return;
    }

    /*
     * Close and reopen the partition to exercise the persistence path used
     * after a power cycle, without erasing the test data.
     */
    err = config_manager_deinit();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "ConfigManager deinit failed: %s", esp_err_to_name(err));
        return;
    }
    err = config_manager_init();
    if (err != ESP_OK) {
        ESP_LOGE(
            TAG,
            "ConfigManager reinitialization failed: %s",
            esp_err_to_name(err));
        return;
    }
    err = config_manager_get_wifi_profiles(
        profiles,
        CONFIG_MANAGER_MAX_WIFI_PROFILES,
        &count);
    if (err != ESP_OK || count != CONFIG_MANAGER_MAX_WIFI_PROFILES) {
        ESP_LOGE(
            TAG,
            "persisted profiles were not recovered after reopen: %s count=%zu",
            esp_err_to_name(err),
            count);
        return;
    }
    if (config_manager_get_status(&status) != ESP_OK) {
        ESP_LOGE(TAG, "status query after reopen failed");
        return;
    }
    ESP_LOGI(
        TAG,
        "persistence check passed: generation=%llu profiles=%zu",
        (unsigned long long)status.generation,
        count);

    uint64_t generation_before_updates = status.generation;
    unsigned int completed_iterations = 0U;
    for (unsigned int iteration = 0U;
         iteration < CAPACITY_TEST_ITERATIONS;
         ++iteration) {
        config_manager_wifi_profile_input_t input;
        make_profile(&input, 0U);
        input.priority = (uint8_t)(iteration & 0xffU);
        err = config_manager_update_wifi_profile(
            profiles[0].profile_id,
            &input);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "capacity test stopped at iteration %u: %s",
                     iteration, esp_err_to_name(err));
            break;
        }
        ++completed_iterations;
    }

    nvs_stats_t stats = {0};
    err = nvs_get_stats("config", &stats);
    if (err == ESP_OK) {
        ESP_LOGI(
            TAG,
            "capacity test complete: used=%zu free=%zu available=%zu total=%zu",
            stats.used_entries,
            stats.free_entries,
            stats.available_entries,
            stats.total_entries);
    } else {
        ESP_LOGW(TAG, "NVS statistics unavailable: %s", esp_err_to_name(err));
    }

    if (config_manager_get_status(&status) == ESP_OK) {
        ESP_LOGI(
            TAG,
            "status=%d generation=%llu profiles=%zu storage_ready=%s",
            (int)status.code,
            (unsigned long long)status.generation,
            status.wifi_profile_count,
            status.storage_ready ? "true" : "false");
        if (completed_iterations == CAPACITY_TEST_ITERATIONS &&
            (status.generation <
             generation_before_updates + CAPACITY_TEST_ITERATIONS ||
             status.wifi_profile_count != CONFIG_MANAGER_MAX_WIFI_PROFILES ||
             !status.storage_ready)) {
            ESP_LOGE(TAG, "capacity test verification failed");
        }
    }
}
