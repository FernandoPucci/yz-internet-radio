#include "config_manager/config_manager.h"

#include "esp_log.h"
#include "esp_system.h"
#include "nvs.h"
#include "nvs_flash.h"

#include <stdlib.h>
#include <string.h>

#define CAPACITY_TEST_ITERATIONS 1000U
#define TEST_NAMESPACE "config_hw_test"
#define TEST_PHASE_KEY "phase"
#define TEST_PHASE_INITIAL 0U
#define TEST_PHASE_WAITING_FOR_POWER_CYCLE 1U

static const char *TAG = "config_hw_test";

static uint64_t read_u64_le(const uint8_t *buffer)
{
    uint64_t value = 0U;
    for (size_t i = 0U; i < sizeof(value); ++i) {
        value |= (uint64_t)buffer[12U + i] << (8U * i);
    }
    return value;
}

static esp_err_t get_test_phase(uint32_t *phase)
{
    nvs_handle_t handle;
    esp_err_t err = nvs_open(TEST_NAMESPACE, NVS_READWRITE, &handle);
    if (err != ESP_OK) {
        return err;
    }
    err = nvs_get_u32(handle, TEST_PHASE_KEY, phase);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        *phase = TEST_PHASE_INITIAL;
        err = ESP_OK;
    }
    nvs_close(handle);
    return err;
}

static esp_err_t set_test_phase(uint32_t phase)
{
    nvs_handle_t handle;
    esp_err_t err = nvs_open(TEST_NAMESPACE, NVS_READWRITE, &handle);
    if (err != ESP_OK) {
        return err;
    }
    err = nvs_set_u32(handle, TEST_PHASE_KEY, phase);
    if (err == ESP_OK) {
        err = nvs_commit(handle);
    }
    nvs_close(handle);
    return err;
}

static esp_err_t read_slot_generation(
    nvs_handle_t handle,
    const char *key,
    uint64_t *generation)
{
    size_t size = 0U;
    esp_err_t err = nvs_get_blob(handle, key, NULL, &size);
    if (err != ESP_OK) {
        return err;
    }
    if (size < 20U) {
        return ESP_ERR_INVALID_SIZE;
    }

    uint8_t *record = malloc(size);
    if (record == NULL) {
        return ESP_ERR_NO_MEM;
    }
    size_t record_size = size;
    err = nvs_get_blob(handle, key, record, &record_size);
    if (err != ESP_OK || record_size != size) {
        free(record);
        return err == ESP_OK ? ESP_ERR_INVALID_SIZE : err;
    }
    *generation = read_u64_le(record);
    free(record);
    return *generation == 0U ? ESP_ERR_INVALID_STATE : ESP_OK;
}

/*
 * Replace the newest slot with an invalid record. This models a power-loss
 * outcome in which the target slot is not readable while the previous slot
 * remains intact. It intentionally bypasses ConfigManager because this is a
 * test-only fault-injection project.
 */
static esp_err_t corrupt_newest_slot(void)
{
    nvs_handle_t handle;
    esp_err_t err = nvs_open_from_partition(
        "config",
        "yz_config",
        NVS_READWRITE,
        &handle);
    if (err != ESP_OK) {
        return err;
    }

    uint64_t generation_a = 0U;
    uint64_t generation_b = 0U;
    err = read_slot_generation(handle, "slot_a", &generation_a);
    if (err == ESP_OK) {
        err = read_slot_generation(handle, "slot_b", &generation_b);
    }
    if (err == ESP_OK) {
        const char *newest_key =
            generation_a >= generation_b ? "slot_a" : "slot_b";
        const uint8_t invalid_record[] = {
            0xdeU, 0xadU, 0xbeU, 0xefU, 0x00U, 0x01U,
        };
        err = nvs_set_blob(
            handle,
            newest_key,
            invalid_record,
            sizeof(invalid_record));
        if (err == ESP_OK) {
            err = nvs_commit(handle);
        }
    }
    nvs_close(handle);
    return err;
}

static bool reset_reason_is_power_related(esp_reset_reason_t reason)
{
    return reason == ESP_RST_POWERON ||
           reason == ESP_RST_BROWNOUT ||
           reason == ESP_RST_EXT;
}

static bool reset_reason_is_usb_related(esp_reset_reason_t reason)
{
    return reason == ESP_RST_USB;
}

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
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES ||
        err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_LOGE(
            TAG,
            "test marker NVS requires explicit maintenance: %s",
            esp_err_to_name(err));
        return;
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "test marker NVS initialization failed: %s",
                 esp_err_to_name(err));
        return;
    }

    uint32_t test_phase = TEST_PHASE_INITIAL;
    err = get_test_phase(&test_phase);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "test phase read failed: %s", esp_err_to_name(err));
        return;
    }

    err = config_manager_init();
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

    if (test_phase == TEST_PHASE_INITIAL) {
        err = set_test_phase(TEST_PHASE_WAITING_FOR_POWER_CYCLE);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "test phase write failed: %s", esp_err_to_name(err));
            return;
        }
        ESP_LOGW(
            TAG,
            "profiles are ready; turn board power OFF, wait, then turn it ON");
        return;
    }

    esp_reset_reason_t reset_reason = esp_reset_reason();
    ESP_LOGI(
        TAG,
        "power-cycle phase resumed: reset_reason=%d power_related=%s "
        "usb_related=%s",
        (int)reset_reason,
        reset_reason_is_power_related(reset_reason) ? "true" : "false",
        reset_reason_is_usb_related(reset_reason) ? "true" : "false");
    if (!reset_reason_is_power_related(reset_reason) &&
        !reset_reason_is_usb_related(reset_reason)) {
        ESP_LOGE(
            TAG,
            "power-cycle proof rejected; remove board power and run again");
        return;
    }
    if (reset_reason_is_usb_related(reset_reason)) {
        ESP_LOGW(
            TAG,
            "USB reset reason accepted; operator must confirm physical "
            "power removal");
    }

    /*
     * Also close and reopen the partition in-process to exercise the same
     * persistence path without erasing the test data.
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

    /*
     * The snapshot before the eighth profile was created may contain seven
     * profiles. Create one more complete snapshot first so that fault
     * recovery can prove the previous full configuration is retained.
     */
    config_manager_wifi_profile_input_t stable_input;
    make_profile(&stable_input, 0U);
    stable_input.priority = profiles[0].priority;
    err = config_manager_update_wifi_profile(
        profiles[0].profile_id,
        &stable_input);
    if (err != ESP_OK) {
        ESP_LOGE(
            TAG,
            "stabilizing snapshot update failed: %s",
            esp_err_to_name(err));
        return;
    }
    err = config_manager_get_wifi_profiles(
        profiles,
        CONFIG_MANAGER_MAX_WIFI_PROFILES,
        &count);
    if (err != ESP_OK || count != CONFIG_MANAGER_MAX_WIFI_PROFILES ||
        config_manager_get_status(&status) != ESP_OK) {
        ESP_LOGE(
            TAG,
            "stabilizing snapshot verification failed: %s count=%zu",
            esp_err_to_name(err),
            count);
        return;
    }

    uint64_t generation_before_fault = status.generation;
    err = corrupt_newest_slot();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "fault injection failed: %s", esp_err_to_name(err));
        return;
    }
    err = config_manager_deinit();
    if (err == ESP_OK) {
        err = config_manager_init();
    }
    if (err != ESP_OK) {
        ESP_LOGE(
            TAG,
            "ConfigManager recovery initialization failed: %s",
            esp_err_to_name(err));
        return;
    }
    err = config_manager_get_wifi_profiles(
        profiles,
        CONFIG_MANAGER_MAX_WIFI_PROFILES,
        &count);
    if (err != ESP_OK || count != CONFIG_MANAGER_MAX_WIFI_PROFILES ||
        config_manager_get_status(&status) != ESP_OK ||
        status.code != CONFIG_MANAGER_STATUS_RECOVERED_PREVIOUS_SNAPSHOT ||
        status.generation >= generation_before_fault) {
        ESP_LOGE(
            TAG,
            "fault recovery verification failed: err=%s count=%zu status=%d "
            "generation=%llu previous=%llu",
            esp_err_to_name(err),
            count,
            (int)status.code,
            (unsigned long long)status.generation,
            (unsigned long long)generation_before_fault);
        return;
    }
    ESP_LOGI(
        TAG,
        "fault recovery passed: previous generation=%llu profiles=%zu",
        (unsigned long long)status.generation,
        count);

    err = set_test_phase(TEST_PHASE_INITIAL);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "test phase reset failed: %s", esp_err_to_name(err));
        return;
    }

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
