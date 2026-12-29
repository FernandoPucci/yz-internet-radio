#pragma once

#include "station_storage/station_storage.h"

#include <stddef.h>
#include <stdint.h>

esp_err_t station_storage_encode(
    const station_manager_snapshot_t *snapshot,
    uint64_t generation,
    char **document,
    size_t *length);

esp_err_t station_storage_decode(
    const char *document,
    size_t length,
    station_manager_snapshot_t *snapshot,
    uint64_t *generation);
