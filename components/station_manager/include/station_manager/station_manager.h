#pragma once

#include "esp_err.h"
#include "station_manager/station_model.h"

#include <stdbool.h>
#include <stddef.h>

typedef struct station_manager station_manager_t;

typedef struct {
    station_t favorites[STATION_MANAGER_MAX_FAVORITES];
    size_t favorite_count;
    station_id_t next_dynamic_sequence;
} station_manager_snapshot_t;

/*
 * All public operations are serialized by the manager mutex. The caller must
 * not destroy a manager while another thread is using it.
 */

/*
 * The values are component-local esp_err_t codes. They intentionally remain
 * separate from generic ESP_ERR_* values so callers can distinguish catalog
 * errors without inspecting strings.
 */
#define STATION_MANAGER_ERR_BASE 0x7000
#define STATION_MANAGER_ERR_FAVORITE_LIMIT \
    (STATION_MANAGER_ERR_BASE + 1)
#define STATION_MANAGER_ERR_DUPLICATE \
    (STATION_MANAGER_ERR_BASE + 2)
#define STATION_MANAGER_ERR_INVALID_ID \
    (STATION_MANAGER_ERR_BASE + 3)
#define STATION_MANAGER_ERR_INVALID_STATION \
    (STATION_MANAGER_ERR_BASE + 4)
#define STATION_MANAGER_ERR_SOURCE_IMMUTABLE \
    (STATION_MANAGER_ERR_BASE + 5)

esp_err_t station_manager_create(station_manager_t **manager);
esp_err_t station_manager_initialize(station_manager_t *manager);
esp_err_t station_manager_destroy(station_manager_t *manager);

esp_err_t station_manager_get_favorite_count(
    station_manager_t *manager,
    size_t *count);

esp_err_t station_manager_list_favorites(
    station_manager_t *manager,
    station_t *stations,
    size_t capacity,
    size_t *count);

esp_err_t station_manager_get(
    station_manager_t *manager,
    station_id_t id,
    station_t *station);

esp_err_t station_manager_get_favorite_at(
    station_manager_t *manager,
    size_t index,
    station_t *station);

/*
 * Adds a new favorite. The manager assigns the ID and sets favorite=true.
 * The input is copied during the call and is never retained by the manager.
 */
esp_err_t station_manager_add(
    station_manager_t *manager,
    const station_t *station,
    station_id_t *created_id);

/*
 * Updates metadata while preserving the existing internal ID.
 */
esp_err_t station_manager_update(
    station_manager_t *manager,
    station_id_t id,
    const station_t *station);

/*
 * Removes a catalog entry. This is a definitive catalog removal, not merely
 * a favorite flag change.
 */
esp_err_t station_manager_remove(
    station_manager_t *manager,
    station_id_t id);

/*
 * A temporary selection can be promoted with set_favorite(id, true). Its
 * manager-assigned ID is preserved by that promotion.
 */
esp_err_t station_manager_set_favorite(
    station_manager_t *manager,
    station_id_t id,
    bool favorite);

esp_err_t station_manager_select(
    station_manager_t *manager,
    station_id_t id);

esp_err_t station_manager_select_temporary(
    station_manager_t *manager,
    const station_t *station);

esp_err_t station_manager_get_selected(
    station_manager_t *manager,
    station_t *station);

esp_err_t station_manager_clear_selection(station_manager_t *manager);

esp_err_t station_manager_validate_snapshot(
    const station_manager_snapshot_t *snapshot);

esp_err_t station_manager_export_snapshot(
    station_manager_t *manager,
    station_manager_snapshot_t *snapshot);

esp_err_t station_manager_replace_snapshot(
    station_manager_t *manager,
    const station_manager_snapshot_t *snapshot);
