#pragma once

#include "config_manager/config_manager.h"
#include "nvs.h"

#include <stdbool.h>
#include <stdint.h>

#define CONFIG_MANAGER_PARTITION_LABEL "config"
#define CONFIG_MANAGER_NAMESPACE "yz_config"
#define CONFIG_MANAGER_SLOT_A_KEY "slot_a"
#define CONFIG_MANAGER_SLOT_B_KEY "slot_b"
#define CONFIG_MANAGER_RECORD_MAGIC 0x59434647U
#define CONFIG_MANAGER_RECORD_FORMAT_VERSION 1U
#define CONFIG_MANAGER_RECORD_HEADER_SIZE 32U
#define CONFIG_MANAGER_MAX_RECORD_SIZE 4096U
#define CONFIG_MANAGER_WIFI_SECTION_TYPE 1U

typedef struct {
    uint32_t profile_id;
    uint8_t ssid[CONFIG_MANAGER_WIFI_SSID_MAX_LEN];
    size_t ssid_len;
    uint8_t password[CONFIG_MANAGER_WIFI_PASSWORD_MAX_LEN];
    size_t password_len;
    uint8_t priority;
    config_manager_wifi_security_type_t security_type;
    bool hidden;
} config_manager_wifi_profile_model_t;

typedef struct {
    uint16_t schema_version;
    uint64_t generation;
    size_t wifi_profile_count;
    config_manager_wifi_profile_model_t
        wifi_profiles[CONFIG_MANAGER_MAX_WIFI_PROFILES];
} config_manager_model_t;

typedef struct {
    bool had_invalid_slot;
    bool had_unsupported_schema;
    bool has_valid_snapshot;
    uint8_t active_slot;
} config_storage_load_info_t;

esp_err_t config_validate_profile_input(
    const config_manager_wifi_profile_input_t *profile);
esp_err_t config_validate_model(const config_manager_model_t *model);

esp_err_t config_serialize_model(
    const config_manager_model_t *model,
    uint8_t *buffer,
    size_t capacity,
    size_t *length);

esp_err_t config_deserialize_model(
    const uint8_t *buffer,
    size_t length,
    config_manager_model_t *model);

esp_err_t config_migrate_model(config_manager_model_t *model);

esp_err_t config_storage_init(void);
esp_err_t config_storage_deinit(void);
esp_err_t config_storage_load(
    config_manager_model_t *model,
    config_storage_load_info_t *info);
esp_err_t config_storage_save(
    const config_manager_model_t *model,
    uint8_t slot);
esp_err_t config_storage_reset(void);
bool config_storage_is_ready(void);
