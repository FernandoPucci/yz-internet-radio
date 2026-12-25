#include "config_manager/config_manager.h"
#include "config_manager/config_manager_credentials.h"

#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>

#define MAINTENANCE_PROFILE_ID 1U

static void secure_clear(void *buffer, size_t size)
{
    volatile uint8_t *bytes = (volatile uint8_t *)buffer;
    while (size-- > 0U) {
        *bytes++ = 0U;
    }
}

/*
 * The ESP-IDF UART VFS can report EWOULDBLOCK while no byte is currently
 * available. Treat that as "wait for serial input", not as end-of-file.
 * Without this polling, getchar() may abort before the operator types.
 */
static int read_serial_character(void)
{
    for (;;) {
        errno = 0;
        int character = getchar();
        if (character != EOF) {
            return character;
        }
        if (errno == EAGAIN || errno == EWOULDBLOCK) {
            clearerr(stdin);
            vTaskDelay(pdMS_TO_TICKS(10U));
            continue;
        }
        clearerr(stdin);
        return EOF;
    }
}

/*
 * Reads a printable serial line without echoing anything from the firmware.
 * CR is ignored so both CRLF and LF terminals are accepted.
 */
static bool read_serial_line(
    uint8_t *buffer,
    size_t capacity,
    size_t *length)
{
    if (buffer == NULL || length == NULL || capacity == 0U) {
        return false;
    }

    memset(buffer, 0, capacity);
    *length = 0U;
    bool overflow = false;
    bool invalid_character = false;

    for (;;) {
        int character = read_serial_character();
        if (character == EOF) {
            secure_clear(buffer, capacity);
            return false;
        }
        if (character == '\r') {
            continue;
        }
        if (character == '\n') {
            break;
        }
        if (character == '\b' || character == 0x7f) {
            if (*length > 0U) {
                --(*length);
                buffer[*length] = 0U;
            }
            continue;
        }
        if (character < 0x20 || character > 0x7e) {
            invalid_character = true;
            continue;
        }
        if (*length >= capacity) {
            overflow = true;
            continue;
        }
        buffer[*length] = (uint8_t)character;
        ++(*length);
    }

    if (overflow || invalid_character) {
        secure_clear(buffer, capacity);
        *length = 0U;
        return false;
    }
    return true;
}

static esp_err_t verify_profile(
    const config_manager_wifi_profile_input_t *expected)
{
    if (expected == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    config_manager_wifi_profile_view_t view;
    memset(&view, 0, sizeof(view));
    esp_err_t err = config_manager_get_wifi_profile(
        MAINTENANCE_PROFILE_ID,
        &view);
    if (err != ESP_OK) {
        secure_clear(&view, sizeof(view));
        return err;
    }

    const bool metadata_match =
        view.profile_id == MAINTENANCE_PROFILE_ID &&
        view.ssid_len == expected->ssid_len &&
        memcmp(view.ssid, expected->ssid, expected->ssid_len) == 0 &&
        view.priority == expected->priority &&
        view.security_type == expected->security_type &&
        view.hidden == expected->hidden;
    secure_clear(&view, sizeof(view));
    if (!metadata_match) {
        return ESP_ERR_INVALID_STATE;
    }

    uint8_t credential[CONFIG_MANAGER_WIFI_PASSWORD_MAX_LEN];
    memset(credential, 0, sizeof(credential));
    size_t credential_length = 0U;
    err = config_manager_get_wifi_credential(
        MAINTENANCE_PROFILE_ID,
        credential,
        sizeof(credential),
        &credential_length);
    const bool credential_match =
        err == ESP_OK &&
        credential_length == expected->password_len &&
        memcmp(credential, expected->password, expected->password_len) == 0;
    secure_clear(credential, sizeof(credential));
    if (err != ESP_OK) {
        return err;
    }
    return credential_match ? ESP_OK : ESP_ERR_INVALID_STATE;
}

static void report_error(const char *operation, esp_err_t err)
{
    printf("%s failed: %s\n", operation, esp_err_to_name(err));
}

void app_main(void)
{
    config_manager_wifi_profile_input_t input;
    config_manager_wifi_profile_view_t existing;
    uint8_t confirmation[8];
    memset(&input, 0, sizeof(input));
    memset(&existing, 0, sizeof(existing));
    memset(confirmation, 0, sizeof(confirmation));

    bool manager_initialized = false;
    bool profile_exists = false;
    esp_err_t result = config_manager_init();
    if (result != ESP_OK) {
        config_manager_status_t status;
        const bool context_initialized =
            config_manager_get_status(&status) == ESP_OK;
        if (!context_initialized) {
            report_error("config_manager_init", result);
            goto cleanup;
        }
        manager_initialized = true;
        if (!status.storage_ready ||
            (result != ESP_ERR_INVALID_CRC &&
             result != ESP_ERR_NOT_SUPPORTED)) {
            report_error("config_manager_init", result);
            goto cleanup;
        }

        printf(
            "persisted Wi-Fi configuration is invalid (%s).\n"
            "This will erase only the ConfigManager partition at 0x10000.\n"
            "Type RESET and press Enter to recreate profile 1, or anything "
            "else to cancel:\n> ",
            esp_err_to_name(result));
        fflush(stdout);
        size_t confirmation_length = 0U;
        if (!read_serial_line(
                confirmation,
                sizeof(confirmation),
                &confirmation_length) ||
            confirmation_length != 5U ||
            memcmp(confirmation, "RESET", 5U) != 0) {
            printf("recovery cancelled; no persistent data was changed\n");
            goto cleanup;
        }
        secure_clear(confirmation, sizeof(confirmation));
        result = config_manager_reset_persistent_storage();
        if (result != ESP_OK) {
            report_error("config_manager_reset_persistent_storage", result);
            goto cleanup;
        }
        printf("ConfigManager partition reset; profile 1 will be created\n");
    } else {
        manager_initialized = true;
    }

    result = config_manager_get_wifi_profile(
        MAINTENANCE_PROFILE_ID,
        &existing);
    if (result == ESP_ERR_NOT_FOUND) {
        size_t profile_count = 0U;
        result = config_manager_get_wifi_profiles(
            NULL,
            0U,
            &profile_count);
        if (result != ESP_OK) {
            report_error("config_manager_get_wifi_profiles", result);
            goto cleanup;
        }
        if (profile_count != 0U) {
            printf(
                "profile 1 not found while %u other profile(s) exist; "
                "no update performed\n",
                (unsigned)profile_count);
            goto cleanup;
        }
        printf("profile 1 not found; an empty configuration will create it\n");
        input.priority = 0U;
    } else if (result != ESP_OK) {
        report_error("config_manager_get_wifi_profile", result);
        goto cleanup;
    } else {
        profile_exists = true;
        input.priority = existing.priority;
    }
    input.security_type = CONFIG_MANAGER_WIFI_SECURITY_WPA2_PSK;
    input.hidden = false;

    printf(
        "profile 1 detected; enter SSID (1..%u printable bytes):\n",
        (unsigned)CONFIG_MANAGER_WIFI_SSID_MAX_LEN);
    printf("> ");
    fflush(stdout);
    if (!read_serial_line(
            input.ssid,
            sizeof(input.ssid),
            &input.ssid_len) ||
        input.ssid_len == 0U ||
        input.ssid_len > CONFIG_MANAGER_WIFI_SSID_MAX_LEN) {
        printf("invalid SSID input; no update performed\n");
        goto cleanup;
    }

    printf(
        "enter WPA2-PSK password (8..%u bytes; input is not echoed):\n",
        (unsigned)CONFIG_MANAGER_WIFI_PASSWORD_MAX_LEN);
    printf("> ");
    fflush(stdout);
    if (!read_serial_line(
            input.password,
            sizeof(input.password),
            &input.password_len) ||
        input.password_len < 8U ||
        input.password_len > CONFIG_MANAGER_WIFI_PASSWORD_MAX_LEN) {
        printf("invalid WPA2-PSK input; no update performed\n");
        goto cleanup;
    }

    uint32_t profile_id = MAINTENANCE_PROFILE_ID;
    if (profile_exists) {
        result = config_manager_update_wifi_profile(
            MAINTENANCE_PROFILE_ID,
            &input);
    } else {
        result = config_manager_add_wifi_profile(
            &input,
            &profile_id);
    }
    if (result != ESP_OK) {
        report_error(
            profile_exists
                ? "config_manager_update_wifi_profile"
                : "config_manager_add_wifi_profile",
            result);
        goto cleanup;
    }
    if (profile_id != MAINTENANCE_PROFILE_ID) {
        printf(
            "unexpected profile id %u; expected %u\n",
            (unsigned)profile_id,
            (unsigned)MAINTENANCE_PROFILE_ID);
        goto cleanup;
    }
    printf(
        profile_exists
            ? "profile 1 update returned ESP_OK\n"
            : "profile 1 creation returned ESP_OK\n");

    result = verify_profile(&input);
    if (result != ESP_OK) {
        report_error("profile 1 verification", result);
        goto cleanup;
    }
    printf("profile 1 verification passed in RAM\n");

    result = config_manager_deinit();
    manager_initialized = false;
    if (result != ESP_OK) {
        report_error("config_manager_deinit", result);
        goto cleanup;
    }

    result = config_manager_init();
    if (result != ESP_OK) {
        report_error("config_manager_init after reopen", result);
        goto cleanup;
    }
    manager_initialized = true;

    result = verify_profile(&input);
    if (result != ESP_OK) {
        report_error("profile 1 persistence verification", result);
        goto cleanup;
    }
    printf("profile 1 persistence verification passed after reopen\n");
    printf("maintenance completed; no Wi-Fi operation was requested\n");

cleanup:
    secure_clear(&existing, sizeof(existing));
    secure_clear(&input, sizeof(input));
    secure_clear(confirmation, sizeof(confirmation));
    if (manager_initialized) {
        esp_err_t deinit_result = config_manager_deinit();
        if (deinit_result != ESP_OK) {
            report_error("config_manager_deinit cleanup", deinit_result);
        }
    }
}
