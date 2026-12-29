#pragma once

#include "esp_err.h"
#include "station_manager/station_manager.h"

#include <stdbool.h>
#include <stdint.h>

#define STATION_STORAGE_SCHEMA_VERSION 1U
#define STATION_STORAGE_MAX_DOCUMENT_BYTES (192U * 1024U)
#define STATION_STORAGE_PARTITION_LABEL "stations"
#define STATION_STORAGE_BASE_PATH "/stations"

typedef struct station_storage station_storage_t;

typedef struct {
    bool mounted;
    bool has_valid_snapshot;
    bool had_invalid_snapshot;
    bool had_unsupported_schema;
    bool recovery_required;
    uint8_t active_slot;
    uint64_t generation;
    esp_err_t last_error;
} station_storage_status_t;

typedef esp_err_t (*station_storage_mutation_t)(
    station_manager_t *manager,
    void *context);

esp_err_t station_storage_create(station_storage_t **storage);
esp_err_t station_storage_initialize(station_storage_t *storage);
esp_err_t station_storage_deinitialize(station_storage_t *storage);
esp_err_t station_storage_destroy(station_storage_t *storage);

esp_err_t station_storage_load(
    station_storage_t *storage,
    station_manager_snapshot_t *snapshot,
    station_storage_status_t *status);

esp_err_t station_storage_save(
    station_storage_t *storage,
    const station_manager_snapshot_t *snapshot);

esp_err_t station_storage_get_status(
    station_storage_t *storage,
    station_storage_status_t *status);

esp_err_t station_storage_commit_manager_mutation(
    station_storage_t *storage,
    station_manager_t *manager,
    station_storage_mutation_t mutation,
    void *context);
