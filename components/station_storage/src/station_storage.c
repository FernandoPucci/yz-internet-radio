#include "station_storage/station_storage.h"

#ifndef STATION_STORAGE_HOST_TEST
#include "esp_log.h"
#include "esp_partition.h"
#include "esp_vfs_fat.h"
#else
#define ESP_LOGW(tag, format, ...) ((void)(tag), (void)(format))
#define ESP_LOGE(tag, format, ...) ((void)(tag), (void)(format))
#endif
#include "station_storage_codec.h"
#include "station_storage_internal.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef STATION_STORAGE_HOST_TEST
#include <sys/stat.h>
#endif
#include <unistd.h>

static const char *TAG = "station_storage";

#ifdef STATION_STORAGE_HOST_TEST
#define STATION_STORAGE_HOST_ROOT "/tmp/opencode/yz-station-storage-fs"
#define STATION_STORAGE_HOST_FINAL_A \
    STATION_STORAGE_HOST_ROOT "/STA_A.JSN"
#define STATION_STORAGE_HOST_FINAL_B \
    STATION_STORAGE_HOST_ROOT "/STA_B.JSN"
#define STATION_STORAGE_HOST_TEMP_A \
    STATION_STORAGE_HOST_ROOT "/STA_A.NEW"
#define STATION_STORAGE_HOST_TEMP_B \
    STATION_STORAGE_HOST_ROOT "/STA_B.NEW"
#endif

static const char *const s_final_paths[] = {
#ifdef STATION_STORAGE_HOST_TEST
    STATION_STORAGE_HOST_FINAL_A,
    STATION_STORAGE_HOST_FINAL_B,
#else
    STATION_STORAGE_BASE_PATH "/STA_A.JSN",
    STATION_STORAGE_BASE_PATH "/STA_B.JSN",
#endif
};

static const char *const s_temp_paths[] = {
#ifdef STATION_STORAGE_HOST_TEST
    STATION_STORAGE_HOST_TEMP_A,
    STATION_STORAGE_HOST_TEMP_B,
#else
    STATION_STORAGE_BASE_PATH "/STA_A.NEW",
    STATION_STORAGE_BASE_PATH "/STA_B.NEW",
#endif
};

static esp_err_t storage_lock(station_storage_t *storage)
{
#ifdef STATION_STORAGE_HOST_TEST
    return pthread_mutex_lock(&storage->mutex) == 0 ? ESP_OK : ESP_FAIL;
#else
    return xSemaphoreTake(storage->mutex, portMAX_DELAY) == pdTRUE
               ? ESP_OK
               : ESP_FAIL;
#endif
}

static void storage_unlock(station_storage_t *storage)
{
#ifdef STATION_STORAGE_HOST_TEST
    (void)pthread_mutex_unlock(&storage->mutex);
#else
    (void)xSemaphoreGive(storage->mutex);
#endif
}

static esp_err_t transaction_lock(station_storage_t *storage)
{
#ifdef STATION_STORAGE_HOST_TEST
    return pthread_mutex_lock(&storage->transaction_mutex) == 0
               ? ESP_OK
               : ESP_FAIL;
#else
    return xSemaphoreTake(
               storage->transaction_mutex,
               portMAX_DELAY) == pdTRUE
               ? ESP_OK
               : ESP_FAIL;
#endif
}

static void transaction_unlock(station_storage_t *storage)
{
#ifdef STATION_STORAGE_HOST_TEST
    (void)pthread_mutex_unlock(&storage->transaction_mutex);
#else
    (void)xSemaphoreGive(storage->transaction_mutex);
#endif
}

static esp_err_t read_slot(
    uint8_t slot,
    station_manager_snapshot_t *snapshot,
    uint64_t *generation);

static esp_err_t inspect_slots_locked(
    station_storage_t *storage,
    station_manager_snapshot_t *candidates,
    uint64_t generations[2],
    bool *has_valid,
    uint8_t *active_slot,
    bool *had_invalid,
    bool *had_unsupported,
    uint8_t *unsupported_mask)
{
    (void)storage;
    const esp_err_t errors[2] = {
        read_slot(0U, &candidates[0], &generations[0]),
        read_slot(1U, &candidates[1], &generations[1]),
    };
    const bool valid_a = errors[0] == ESP_OK;
    const bool valid_b = errors[1] == ESP_OK;
    *had_invalid =
        (errors[0] != ESP_OK && errors[0] != ESP_ERR_NOT_FOUND) ||
        (errors[1] != ESP_OK && errors[1] != ESP_ERR_NOT_FOUND);
    *had_unsupported =
        errors[0] == ESP_ERR_NOT_SUPPORTED ||
        errors[1] == ESP_ERR_NOT_SUPPORTED;
    *unsupported_mask = 0U;
    if (errors[0] == ESP_ERR_NOT_SUPPORTED) {
        *unsupported_mask |= 1U;
    }
    if (errors[1] == ESP_ERR_NOT_SUPPORTED) {
        *unsupported_mask |= 2U;
    }
    *has_valid = valid_a || valid_b;
    *active_slot = 0U;

    if (!*has_valid) {
        if (*had_unsupported) {
            return ESP_ERR_NOT_SUPPORTED;
        }
        return *had_invalid ? ESP_ERR_INVALID_CRC : ESP_ERR_NOT_FOUND;
    }
    if (valid_a && valid_b &&
        generations[0] == generations[1] &&
        memcmp(&candidates[0], &candidates[1], sizeof(candidates[0])) != 0) {
        *had_invalid = true;
        return ESP_ERR_INVALID_CRC;
    }
    *active_slot =
        valid_a && (!valid_b || generations[0] >= generations[1])
            ? 0U
            : 1U;
    return ESP_OK;
}

static void set_last_error(
    station_storage_t *storage,
    esp_err_t error)
{
    storage->status.last_error = error;
}

#ifndef STATION_STORAGE_HOST_TEST
static bool partition_is_blank(void)
{
    const esp_partition_t *partition = esp_partition_find_first(
        ESP_PARTITION_TYPE_DATA,
        ESP_PARTITION_SUBTYPE_ANY,
        STATION_STORAGE_PARTITION_LABEL);
    if (partition == NULL) {
        return false;
    }

    uint8_t buffer[512];
    if (esp_partition_read(partition, 0U, buffer, sizeof(buffer)) != ESP_OK) {
        return false;
    }
    for (size_t index = 0U; index < sizeof(buffer); ++index) {
        if (buffer[index] != 0xFFU) {
            return false;
        }
    }
    return true;
}
#endif

static esp_err_t mount_filesystem(station_storage_t *storage)
{
#ifdef STATION_STORAGE_HOST_TEST
    (void)storage;
    if (mkdir(STATION_STORAGE_HOST_ROOT, 0700) != 0 &&
        errno != EEXIST) {
        return ESP_FAIL;
    }
    return ESP_OK;
#else
    esp_vfs_fat_mount_config_t config =
        VFS_FAT_MOUNT_DEFAULT_CONFIG();
    config.format_if_mount_failed = false;
    config.max_files = 4;
    config.allocation_unit_size = 4096U;

    esp_err_t err = esp_vfs_fat_spiflash_mount_rw_wl(
        STATION_STORAGE_BASE_PATH,
        STATION_STORAGE_PARTITION_LABEL,
        &config,
        &storage->wl_handle);
    if (err == ESP_OK) {
        return ESP_OK;
    }

    /*
     * A newly added partition is erased flash. Only that unambiguous state
     * may be formatted automatically; a non-blank mount failure is reported
     * without erasing potentially recoverable snapshots.
     */
    if (!partition_is_blank()) {
        return err;
    }

    esp_vfs_fat_mount_config_t format_config = config;
    format_config.format_if_mount_failed = true;
    err = esp_vfs_fat_spiflash_format_cfg_rw_wl(
        STATION_STORAGE_BASE_PATH,
        STATION_STORAGE_PARTITION_LABEL,
        &format_config);
    if (err != ESP_OK) {
        return err;
    }
    return esp_vfs_fat_spiflash_mount_rw_wl(
        STATION_STORAGE_BASE_PATH,
        STATION_STORAGE_PARTITION_LABEL,
        &config,
        &storage->wl_handle);
#endif
}

static esp_err_t read_document(
    const char *path,
    station_manager_snapshot_t *snapshot,
    uint64_t *generation)
{
    FILE *file = fopen(path, "rb");
    if (file == NULL) {
        return errno == ENOENT ? ESP_ERR_NOT_FOUND : ESP_FAIL;
    }
    if (fseek(file, 0L, SEEK_END) != 0) {
        (void)fclose(file);
        return ESP_FAIL;
    }
    const long end = ftell(file);
    if (end <= 0L ||
        (uint64_t)end > STATION_STORAGE_MAX_DOCUMENT_BYTES) {
        (void)fclose(file);
        return ESP_ERR_INVALID_SIZE;
    }
    if (fseek(file, 0L, SEEK_SET) != 0) {
        (void)fclose(file);
        return ESP_FAIL;
    }

    const size_t length = (size_t)end;
    char *document = malloc(length + 1U);
    if (document == NULL) {
        (void)fclose(file);
        return ESP_ERR_NO_MEM;
    }
    const size_t read_length = fread(document, 1U, length, file);
    const int close_result = fclose(file);
    if (read_length != length || close_result != 0) {
        free(document);
        return ESP_FAIL;
    }
    document[length] = '\0';
    const esp_err_t err = station_storage_decode(
        document,
        length,
        snapshot,
        generation);
    free(document);
    return err;
}

static esp_err_t write_document(
    const char *path,
    const char *document,
    size_t length)
{
    FILE *file = fopen(path, "wb");
    if (file == NULL) {
        return ESP_FAIL;
    }
    const size_t written = fwrite(document, 1U, length, file);
    if (written != length || fflush(file) != 0) {
        (void)fclose(file);
        return ESP_FAIL;
    }
    const int descriptor = fileno(file);
    if (descriptor < 0 || fsync(descriptor) != 0) {
        (void)fclose(file);
        return ESP_FAIL;
    }
    return fclose(file) == 0 ? ESP_OK : ESP_FAIL;
}

static esp_err_t remove_if_present(const char *path)
{
    if (remove(path) == 0 || errno == ENOENT) {
        return ESP_OK;
    }
    return ESP_FAIL;
}

static esp_err_t read_slot(
    uint8_t slot,
    station_manager_snapshot_t *snapshot,
    uint64_t *generation)
{
    return read_document(s_final_paths[slot], snapshot, generation);
}

esp_err_t station_storage_create(station_storage_t **storage)
{
    if (storage == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    *storage = NULL;

    station_storage_t *created = calloc(1U, sizeof(*created));
    if (created == NULL) {
        return ESP_ERR_NO_MEM;
    }
#ifdef STATION_STORAGE_HOST_TEST
    if (pthread_mutex_init(&created->mutex, NULL) != 0) {
#else
    created->mutex = xSemaphoreCreateMutex();
    if (created->mutex == NULL) {
#endif
        free(created);
        return ESP_ERR_NO_MEM;
    }
#ifdef STATION_STORAGE_HOST_TEST
    if (pthread_mutex_init(&created->transaction_mutex, NULL) != 0) {
        (void)pthread_mutex_destroy(&created->mutex);
        free(created);
        return ESP_ERR_NO_MEM;
    }
#else
    created->transaction_mutex = xSemaphoreCreateMutex();
    if (created->transaction_mutex == NULL) {
        vSemaphoreDelete(created->mutex);
        free(created);
        return ESP_ERR_NO_MEM;
    }
#endif
    created->status.last_error = ESP_ERR_INVALID_STATE;
    *storage = created;
    return ESP_OK;
}

esp_err_t station_storage_initialize(station_storage_t *storage)
{
    if (storage == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (storage_lock(storage) != ESP_OK) {
        return ESP_FAIL;
    }
    if (storage->initialized) {
        storage_unlock(storage);
        return ESP_ERR_INVALID_STATE;
    }
    const esp_err_t err = mount_filesystem(storage);
    if (err != ESP_OK) {
        storage->status.mounted = false;
        set_last_error(storage, err);
        ESP_LOGW(TAG, "station storage unavailable: %s", esp_err_to_name(err));
        storage_unlock(storage);
        return err;
    }
    storage->initialized = true;
    storage->status = (station_storage_status_t) {
        .mounted = true,
        .last_error = ESP_OK,
    };
    storage_unlock(storage);
    return ESP_OK;
}

esp_err_t station_storage_deinitialize(station_storage_t *storage)
{
    if (storage == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (storage_lock(storage) != ESP_OK) {
        return ESP_FAIL;
    }
    if (!storage->initialized) {
        storage_unlock(storage);
        return ESP_OK;
    }
#ifdef STATION_STORAGE_HOST_TEST
    const esp_err_t err = ESP_OK;
#else
    const esp_err_t err = esp_vfs_fat_spiflash_unmount_rw_wl(
        STATION_STORAGE_BASE_PATH,
        storage->wl_handle);
#endif
    if (err == ESP_OK) {
        storage->initialized = false;
        storage->status.mounted = false;
    }
    set_last_error(storage, err);
    storage_unlock(storage);
    return err;
}

esp_err_t station_storage_destroy(station_storage_t *storage)
{
    if (storage == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    esp_err_t err = station_storage_deinitialize(storage);
    if (err != ESP_OK) {
        return err;
    }
#ifdef STATION_STORAGE_HOST_TEST
    (void)pthread_mutex_destroy(&storage->mutex);
    (void)pthread_mutex_destroy(&storage->transaction_mutex);
#else
    vSemaphoreDelete(storage->mutex);
    vSemaphoreDelete(storage->transaction_mutex);
#endif
    free(storage);
    return ESP_OK;
}

esp_err_t station_storage_load(
    station_storage_t *storage,
    station_manager_snapshot_t *snapshot,
    station_storage_status_t *status)
{
    if (storage == NULL || snapshot == NULL || status == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (storage_lock(storage) != ESP_OK) {
        return ESP_FAIL;
    }
    if (!storage->initialized) {
        storage_unlock(storage);
        return ESP_ERR_INVALID_STATE;
    }

    station_manager_snapshot_t *candidates = calloc(
        2U,
        sizeof(*candidates));
    if (candidates == NULL) {
        storage_unlock(storage);
        return ESP_ERR_NO_MEM;
    }
    uint64_t generations[2] = {0U, 0U};
    bool has_valid = false;
    uint8_t active_slot = 0U;
    bool had_invalid = false;
    bool had_unsupported = false;
    uint8_t unsupported_mask = 0U;
    const esp_err_t inspection_error = inspect_slots_locked(
        storage,
        candidates,
        generations,
        &has_valid,
        &active_slot,
        &had_invalid,
        &had_unsupported,
        &unsupported_mask);

    station_storage_status_t result = storage->status;
    result.has_valid_snapshot = false;
    result.had_invalid_snapshot = had_invalid;
    result.had_unsupported_schema = had_unsupported;
    result.recovery_required =
        result.had_invalid_snapshot || result.had_unsupported_schema;

    if (inspection_error != ESP_OK) {
        result.last_error = inspection_error;
        storage->status = result;
        *status = result;
        free(candidates);
        storage_unlock(storage);
        return result.last_error;
    }

    *snapshot = candidates[active_slot];
    result.has_valid_snapshot = true;
    result.active_slot = active_slot;
    result.generation = generations[active_slot];
    result.last_error = ESP_OK;
    storage->status = result;
    *status = result;
    free(candidates);
    storage_unlock(storage);
    return ESP_OK;
}

esp_err_t station_storage_save(
    station_storage_t *storage,
    const station_manager_snapshot_t *snapshot)
{
    if (storage == NULL || snapshot == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    esp_err_t err = station_manager_validate_snapshot(snapshot);
    if (err != ESP_OK) {
        return err;
    }
    if (storage_lock(storage) != ESP_OK) {
        return ESP_FAIL;
    }
    if (!storage->initialized) {
        storage_unlock(storage);
        return ESP_ERR_INVALID_STATE;
    }

    station_manager_snapshot_t *candidates = calloc(
        2U,
        sizeof(*candidates));
    if (candidates == NULL) {
        storage_unlock(storage);
        return ESP_ERR_NO_MEM;
    }
    uint64_t generations[2] = {0U, 0U};
    bool has_valid = false;
    uint8_t active_slot = 0U;
    bool had_invalid = false;
    bool had_unsupported = false;
    uint8_t unsupported_mask = 0U;
    err = inspect_slots_locked(
        storage,
        candidates,
        generations,
        &has_valid,
        &active_slot,
        &had_invalid,
        &had_unsupported,
        &unsupported_mask);
    if (err != ESP_OK && err != ESP_ERR_NOT_FOUND) {
        set_last_error(storage, err);
        free(candidates);
        storage_unlock(storage);
        return err;
    }

    const uint64_t generation =
        has_valid ? generations[active_slot] + 1U : 1U;
    if (generation == 0U) {
        set_last_error(storage, ESP_ERR_INVALID_SIZE);
        free(candidates);
        storage_unlock(storage);
        return ESP_ERR_INVALID_SIZE;
    }
    const uint8_t target =
        has_valid
            ? (uint8_t)(active_slot ^ 1U)
            : 0U;
    if ((unsupported_mask & (uint8_t)(1U << target)) != 0U) {
        set_last_error(storage, ESP_ERR_NOT_SUPPORTED);
        free(candidates);
        storage_unlock(storage);
        return ESP_ERR_NOT_SUPPORTED;
    }

    char *document = NULL;
    size_t length = 0U;
    err = station_storage_encode(
        snapshot,
        generation,
        &document,
        &length);
    if (err != ESP_OK) {
        set_last_error(storage, err);
        free(candidates);
        storage_unlock(storage);
        return err;
    }

    err = write_document(s_temp_paths[target], document, length);
    if (err == ESP_OK) {
        station_manager_snapshot_t *verified_snapshot = calloc(
            1U,
            sizeof(*verified_snapshot));
        if (verified_snapshot == NULL) {
            err = ESP_ERR_NO_MEM;
        }
        uint64_t verified_generation = 0U;
        if (err == ESP_OK) {
            err = read_document(
                s_temp_paths[target],
                verified_snapshot,
                &verified_generation);
            if (err == ESP_OK &&
                (verified_generation != generation ||
                 memcmp(
                     verified_snapshot,
                     snapshot,
                     sizeof(*verified_snapshot)) != 0)) {
                err = ESP_ERR_INVALID_CRC;
            }
        }
        free(verified_snapshot);
    }
    if (err == ESP_OK) {
        err = remove_if_present(s_final_paths[target]);
    }
    if (err == ESP_OK &&
        rename(s_temp_paths[target], s_final_paths[target]) != 0) {
        err = ESP_FAIL;
    }
    if (err == ESP_OK) {
        station_manager_snapshot_t *verified_snapshot = calloc(
            1U,
            sizeof(*verified_snapshot));
        if (verified_snapshot == NULL) {
            err = ESP_ERR_NO_MEM;
        }
        uint64_t verified_generation = 0U;
        if (err == ESP_OK) {
            err = read_slot(
                target,
                verified_snapshot,
                &verified_generation);
            if (err == ESP_OK &&
                (verified_generation != generation ||
                 memcmp(
                     verified_snapshot,
                     snapshot,
                     sizeof(*verified_snapshot)) != 0)) {
                err = ESP_ERR_INVALID_CRC;
            }
        }
        free(verified_snapshot);
    }
    free(document);
    free(candidates);

    if (err == ESP_OK) {
        storage->status.has_valid_snapshot = true;
        storage->status.active_slot = target;
        storage->status.generation = generation;
        storage->status.had_invalid_snapshot = had_invalid;
        storage->status.had_unsupported_schema = had_unsupported;
        storage->status.recovery_required = had_invalid || had_unsupported;
        storage->status.last_error = ESP_OK;
    } else {
        set_last_error(storage, err);
    }
    storage_unlock(storage);
    return err;
}

esp_err_t station_storage_get_status(
    station_storage_t *storage,
    station_storage_status_t *status)
{
    if (storage == NULL || status == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (storage_lock(storage) != ESP_OK) {
        return ESP_FAIL;
    }
    *status = storage->status;
    storage_unlock(storage);
    return ESP_OK;
}

esp_err_t station_storage_commit_manager_mutation(
    station_storage_t *storage,
    station_manager_t *manager,
    station_storage_mutation_t mutation,
    void *context)
{
    if (storage == NULL || manager == NULL || mutation == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (transaction_lock(storage) != ESP_OK) {
        return ESP_FAIL;
    }

    station_manager_snapshot_t *before = calloc(1U, sizeof(*before));
    station_manager_snapshot_t *candidate = calloc(1U, sizeof(*candidate));
    station_manager_snapshot_t *rollback = calloc(1U, sizeof(*rollback));
    if (before == NULL || candidate == NULL || rollback == NULL) {
        free(before);
        free(candidate);
        free(rollback);
        transaction_unlock(storage);
        return ESP_ERR_NO_MEM;
    }

    esp_err_t err = station_manager_export_snapshot(manager, before);
    if (err != ESP_OK) {
        free(before);
        free(candidate);
        free(rollback);
        transaction_unlock(storage);
        return err;
    }

    err = mutation(manager, context);
    const esp_err_t export_error =
        station_manager_export_snapshot(manager, candidate);
    if (export_error != ESP_OK) {
        err = export_error;
    }

    if (err == ESP_OK) {
        err = station_storage_save(storage, candidate);
    }

    if (err != ESP_OK) {
        if (export_error == ESP_OK &&
            candidate->next_dynamic_sequence >
                before->next_dynamic_sequence) {
            *rollback = *before;
            rollback->next_dynamic_sequence =
                candidate->next_dynamic_sequence;
        } else {
            *rollback = *before;
        }
        const esp_err_t rollback_error =
            station_manager_replace_snapshot(manager, rollback);
        if (rollback_error != ESP_OK) {
            ESP_LOGE(
                TAG,
                "station manager rollback failed: %s",
                esp_err_to_name(rollback_error));
            err = rollback_error;
        }
    }
    free(before);
    free(candidate);
    free(rollback);
    transaction_unlock(storage);
    return err;
}
