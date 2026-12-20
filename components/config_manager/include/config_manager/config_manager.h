#pragma once

#include "esp_err.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define CONFIG_MANAGER_SCHEMA_VERSION 1U
#define CONFIG_MANAGER_MAX_WIFI_PROFILES 8U
#define CONFIG_MANAGER_WIFI_SSID_MAX_LEN 32U
#define CONFIG_MANAGER_WIFI_PASSWORD_MAX_LEN 63U

typedef enum {
    CONFIG_MANAGER_WIFI_SECURITY_OPEN = 0,
    CONFIG_MANAGER_WIFI_SECURITY_WPA2_PSK = 1,
} config_manager_wifi_security_type_t;

typedef struct {
    uint8_t ssid[CONFIG_MANAGER_WIFI_SSID_MAX_LEN];
    size_t ssid_len;
    uint8_t password[CONFIG_MANAGER_WIFI_PASSWORD_MAX_LEN];
    size_t password_len;
    uint8_t priority;
    config_manager_wifi_security_type_t security_type;
    bool hidden;
} config_manager_wifi_profile_input_t;

/*
 * This view deliberately contains no credential field.
 */
typedef struct {
    uint32_t profile_id;
    uint8_t ssid[CONFIG_MANAGER_WIFI_SSID_MAX_LEN];
    size_t ssid_len;
    uint8_t priority;
    config_manager_wifi_security_type_t security_type;
    bool hidden;
} config_manager_wifi_profile_view_t;

typedef enum {
    CONFIG_MANAGER_STATUS_UNINITIALIZED = 0,
    CONFIG_MANAGER_STATUS_PERSISTED,
    CONFIG_MANAGER_STATUS_DEFAULTS_IN_MEMORY,
    CONFIG_MANAGER_STATUS_RECOVERED_PREVIOUS_SNAPSHOT,
    CONFIG_MANAGER_STATUS_CORRUPT_DATA,
    CONFIG_MANAGER_STATUS_SCHEMA_UNSUPPORTED,
    CONFIG_MANAGER_STATUS_RECOVERY_REQUIRED,
    CONFIG_MANAGER_STATUS_STORAGE_ERROR,
} config_manager_status_code_t;

typedef struct {
    config_manager_status_code_t code;
    uint16_t schema_version;
    uint64_t generation;
    size_t wifi_profile_count;
    esp_err_t last_error;
    bool storage_ready;
    /*
     * Always false in the current development configuration. This field is
     * exposed so callers cannot mistake API-level secrecy for encryption at
     * rest.
     */
    bool credentials_encrypted;
} config_manager_status_t;

esp_err_t config_manager_init(void);
esp_err_t config_manager_deinit(void);

esp_err_t config_manager_get_status(config_manager_status_t *status);

esp_err_t config_manager_get_wifi_profiles(
    config_manager_wifi_profile_view_t *profiles,
    size_t capacity,
    size_t *count);

esp_err_t config_manager_get_wifi_profile(
    uint32_t profile_id,
    config_manager_wifi_profile_view_t *profile);

esp_err_t config_manager_add_wifi_profile(
    const config_manager_wifi_profile_input_t *profile,
    uint32_t *profile_id);

esp_err_t config_manager_update_wifi_profile(
    uint32_t profile_id,
    const config_manager_wifi_profile_input_t *profile);

esp_err_t config_manager_remove_wifi_profile(uint32_t profile_id);
