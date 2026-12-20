#pragma once

#include "config_manager.h"

/*
 * Restricted contract for a future connectivity service.
 *
 * Generic profile queries never return this data. The separation is an
 * architectural boundary against accidental exposure, not a cryptographic
 * privilege boundary inside a monolithic firmware image.
 */
esp_err_t config_manager_get_wifi_credential(
    uint32_t profile_id,
    uint8_t *password,
    size_t capacity,
    size_t *length);

/*
 * Destructive maintenance operation. Normal boot and normal CRUD paths never
 * call this function. It erases only the ConfigManager-owned NVS partition.
 */
esp_err_t config_manager_reset_persistent_storage(void);
