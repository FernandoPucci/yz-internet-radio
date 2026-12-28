#include "station_manager/station_manager.h"

#include "station_factory.h"
#include "station_manager_internal.h"
#include "esp_err.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

#define STATION_DYNAMIC_ID_MASK 0x8000000000000000ULL
#define STATION_DYNAMIC_SEQUENCE_MAX 0x7FFFFFFFFFFFFFFFULL

_Static_assert(sizeof(station_t) == 1608U,
               "station_t layout changed; update memory estimates");

static esp_err_t manager_lock(station_manager_t *manager)
{
#ifdef STATION_MANAGER_HOST_TEST
    return pthread_mutex_lock(&manager->mutex) == 0 ? ESP_OK : ESP_FAIL;
#else
    return xSemaphoreTake(manager->mutex, portMAX_DELAY) == pdTRUE
               ? ESP_OK
               : ESP_FAIL;
#endif
}

static void manager_unlock(station_manager_t *manager)
{
#ifdef STATION_MANAGER_HOST_TEST
    (void)pthread_mutex_unlock(&manager->mutex);
#else
    (void)xSemaphoreGive(manager->mutex);
#endif
}

static size_t bounded_length(const char *value, size_t capacity)
{
    size_t length = 0U;
    if (value == NULL) {
        return capacity;
    }
    while (length < capacity && value[length] != '\0') {
        ++length;
    }
    return length;
}

static bool is_valid_utf8(const char *value, size_t length)
{
    size_t index = 0U;
    while (index < length) {
        const uint8_t first = (uint8_t)value[index];
        if (first <= 0x7FU) {
            ++index;
            continue;
        }

        size_t continuation_count;
        uint32_t codepoint;
        uint32_t minimum;
        if (first >= 0xC2U && first <= 0xDFU) {
            continuation_count = 1U;
            codepoint = first & 0x1FU;
            minimum = 0x80U;
        } else if (first >= 0xE0U && first <= 0xEFU) {
            continuation_count = 2U;
            codepoint = first & 0x0FU;
            minimum = 0x800U;
        } else if (first >= 0xF0U && first <= 0xF4U) {
            continuation_count = 3U;
            codepoint = first & 0x07U;
            minimum = 0x10000U;
        } else {
            return false;
        }

        if (index + continuation_count >= length) {
            return false;
        }
        for (size_t offset = 1U; offset <= continuation_count; ++offset) {
            const uint8_t byte = (uint8_t)value[index + offset];
            if ((byte & 0xC0U) != 0x80U) {
                return false;
            }
            codepoint = (codepoint << 6U) | (byte & 0x3FU);
        }
        if (codepoint < minimum ||
            codepoint > 0x10FFFFU ||
            (codepoint >= 0xD800U && codepoint <= 0xDFFFU)) {
            return false;
        }
        index += continuation_count + 1U;
    }
    return true;
}

static bool valid_text(
    const char *value,
    size_t capacity,
    bool required)
{
    const size_t length = bounded_length(value, capacity);
    if (value == NULL || length >= capacity || (required && length == 0U)) {
        return false;
    }
    for (size_t index = 0U; index < length; ++index) {
        if ((unsigned char)value[index] < 0x20U) {
            return false;
        }
    }
    return is_valid_utf8(value, length);
}

static bool valid_url(const char *url)
{
    if (!valid_text(url, STATION_URL_MAX_LEN + 1U, true)) {
        return false;
    }

    const size_t url_length =
        bounded_length(url, STATION_URL_MAX_LEN + 1U);
    for (size_t index = 0U; index < url_length; ++index) {
        const unsigned char byte = (unsigned char)url[index];
        if (byte <= 0x20U || byte == 0x7FU) {
            return false;
        }
    }

    const char *separator = strstr(url, "://");
    if (separator == NULL) {
        return false;
    }

    const size_t scheme_length = (size_t)(separator - url);
    const bool http =
        scheme_length == 4U &&
        tolower((unsigned char)url[0]) == 'h' &&
        tolower((unsigned char)url[1]) == 't' &&
        tolower((unsigned char)url[2]) == 't' &&
        tolower((unsigned char)url[3]) == 'p';
    const bool https =
        scheme_length == 5U &&
        tolower((unsigned char)url[0]) == 'h' &&
        tolower((unsigned char)url[1]) == 't' &&
        tolower((unsigned char)url[2]) == 't' &&
        tolower((unsigned char)url[3]) == 'p' &&
        tolower((unsigned char)url[4]) == 's';
    if (!http && !https) {
        return false;
    }

    const char *authority = separator + 3;
    const char *authority_end = strpbrk(authority, "/?#");
    if (authority_end == NULL) {
        authority_end = url + url_length;
    }
    if (authority_end == authority) {
        return false;
    }

    const char *host_start = authority;
    const char *at = NULL;
    for (const char *cursor = authority;
         cursor < authority_end;
         ++cursor) {
        if (*cursor == '@') {
            at = cursor;
        }
    }
    if (at != NULL) {
        if (at == authority) {
            return false;
        }
        host_start = at + 1;
    }
    if (host_start == authority_end) {
        return false;
    }

    if (*host_start == '[') {
        const char *closing_bracket = NULL;
        for (const char *cursor = host_start + 1;
             cursor < authority_end;
             ++cursor) {
            if (*cursor == ']') {
                closing_bracket = cursor;
                break;
            }
        }
        if (closing_bracket == NULL || closing_bracket == host_start + 1) {
            return false;
        }
        const char *port = closing_bracket + 1;
        if (port == authority_end) {
            return true;
        }
        if (*port != ':' || port + 1 == authority_end) {
            return false;
        }
        for (++port; port < authority_end; ++port) {
            if (!isdigit((unsigned char)*port)) {
                return false;
            }
        }
        return true;
    }

    const char *port_separator = NULL;
    for (const char *cursor = host_start;
         cursor < authority_end;
         ++cursor) {
        if (*cursor == ':') {
            if (port_separator != NULL) {
                return false;
            }
            port_separator = cursor;
        }
    }
    const char *host_end =
        port_separator != NULL ? port_separator : authority_end;
    if (host_end == host_start) {
        return false;
    }
    if (port_separator == NULL) {
        return true;
    }
    if (port_separator + 1 == authority_end) {
        return false;
    }
    for (const char *port = port_separator + 1;
         port < authority_end;
         ++port) {
        if (!isdigit((unsigned char)*port)) {
            return false;
        }
    }
    return true;
}

static bool valid_country_code(const char *country_code)
{
    const size_t length =
        bounded_length(country_code, STATION_COUNTRY_CODE_MAX_LEN + 1U);
    if (length == 0U) {
        return true;
    }
    if (length != STATION_COUNTRY_CODE_MAX_LEN) {
        return false;
    }
    return isalpha((unsigned char)country_code[0]) != 0 &&
           isalpha((unsigned char)country_code[1]) != 0;
}

static bool valid_id(station_id_t id)
{
    return id != 0U;
}

static esp_err_t validate_station(
    const station_t *station,
    bool require_id)
{
    if (station == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (require_id && !valid_id(station->id)) {
        return STATION_MANAGER_ERR_INVALID_ID;
    }
    if (!require_id && station->id != 0U) {
        return STATION_MANAGER_ERR_INVALID_ID;
    }
    if (!valid_text(
            station->name,
            STATION_NAME_MAX_LEN + 1U,
            true) ||
        !valid_url(station->stream_url) ||
        !valid_text(
            station->source_url,
            STATION_URL_MAX_LEN + 1U,
            false) ||
        (station->source_url[0] != '\0' &&
         !valid_url(station->source_url)) ||
        !valid_country_code(station->country_code) ||
        !valid_text(
            station->country,
            STATION_COUNTRY_MAX_LEN + 1U,
            false) ||
        !valid_text(
            station->language,
            STATION_LANGUAGE_MAX_LEN + 1U,
            false) ||
        !valid_text(
            station->codec,
            STATION_CODEC_MAX_LEN + 1U,
            false) ||
        !valid_text(
            station->provider_id,
            STATION_PROVIDER_ID_MAX_LEN + 1U,
            false)) {
        return STATION_MANAGER_ERR_INVALID_STATION;
    }
    const int64_t delivery = (int64_t)station->delivery;
    const int64_t source = (int64_t)station->source;
    if (delivery < (int64_t)STATION_DELIVERY_UNKNOWN ||
        delivery > (int64_t)STATION_DELIVERY_HLS ||
        source < (int64_t)STATION_SOURCE_FACTORY ||
        source > (int64_t)STATION_SOURCE_RADIO_BROWSER) {
        return STATION_MANAGER_ERR_INVALID_STATION;
    }

    bool empty_tag_seen = false;
    for (size_t index = 0U; index < STATION_MAX_TAGS; ++index) {
        const size_t length = bounded_length(
            station->tags[index],
            STATION_TAG_MAX_LEN + 1U);
        if (length >= STATION_TAG_MAX_LEN + 1U) {
            return STATION_MANAGER_ERR_INVALID_STATION;
        }
        if (length == 0U) {
            empty_tag_seen = true;
            continue;
        }
        if (empty_tag_seen ||
            !valid_text(
                station->tags[index],
                STATION_TAG_MAX_LEN + 1U,
                true)) {
            return STATION_MANAGER_ERR_INVALID_STATION;
        }
    }
    return ESP_OK;
}

static bool duplicate_of(
    const station_t *candidate,
    const station_t *existing)
{
    if (strcmp(candidate->stream_url, existing->stream_url) == 0) {
        return true;
    }
    return candidate->provider_id[0] != '\0' &&
           existing->provider_id[0] != '\0' &&
           candidate->source == existing->source &&
           strcmp(candidate->provider_id, existing->provider_id) == 0;
}

static bool duplicate_locked(
    const station_manager_t *manager,
    const station_t *candidate,
    station_id_t excluded_id)
{
    for (size_t index = 0U; index < manager->favorite_count; ++index) {
        const station_t *existing = &manager->favorites[index];
        if (existing->id != excluded_id &&
            duplicate_of(candidate, existing)) {
            return true;
        }
    }
    return false;
}

static bool duplicate_temporary_locked(
    const station_manager_t *manager,
    const station_t *candidate)
{
    return manager->temporary_valid &&
           duplicate_of(candidate, &manager->temporary);
}

static esp_err_t validate_snapshot_contents(
    const station_manager_snapshot_t *snapshot)
{
    if (snapshot == NULL ||
        snapshot->favorite_count > STATION_MANAGER_MAX_FAVORITES ||
        snapshot->next_dynamic_sequence == 0U ||
        snapshot->next_dynamic_sequence >
            STATION_DYNAMIC_SEQUENCE_MAX) {
        return STATION_MANAGER_ERR_INVALID_STATION;
    }

    for (size_t index = 0U;
         index < snapshot->favorite_count;
         ++index) {
        const station_t *station = &snapshot->favorites[index];
        esp_err_t err = validate_station(station, true);
        if (err != ESP_OK) {
            return err;
        }
        if (!station->favorite) {
            return STATION_MANAGER_ERR_INVALID_STATION;
        }
        if ((station->id & STATION_DYNAMIC_ID_MASK) == 0U &&
            station->source != STATION_SOURCE_FACTORY) {
            return STATION_MANAGER_ERR_INVALID_ID;
        }
        if ((station->id & STATION_DYNAMIC_ID_MASK) != 0U) {
            const station_id_t sequence =
                station->id & STATION_DYNAMIC_SEQUENCE_MAX;
            if (sequence == 0U ||
                sequence >= snapshot->next_dynamic_sequence) {
                return STATION_MANAGER_ERR_INVALID_ID;
            }
        }
        for (size_t previous = 0U; previous < index; ++previous) {
            if (snapshot->favorites[previous].id == station->id ||
                duplicate_of(
                    &snapshot->favorites[previous],
                    station)) {
                return STATION_MANAGER_ERR_DUPLICATE;
            }
        }
    }
    return ESP_OK;
}

static bool id_in_use_locked(
    const station_manager_t *manager,
    station_id_t id)
{
    if (manager->temporary_valid && manager->temporary.id == id) {
        return true;
    }
    for (size_t index = 0U; index < manager->favorite_count; ++index) {
        if (manager->favorites[index].id == id) {
            return true;
        }
    }
    return false;
}

esp_err_t station_manager_validate_snapshot(
    const station_manager_snapshot_t *snapshot)
{
    return validate_snapshot_contents(snapshot);
}

static esp_err_t allocate_dynamic_id_locked(
    station_manager_t *manager,
    station_id_t *id)
{
    if (id == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    while (manager->next_dynamic_sequence <=
           STATION_DYNAMIC_SEQUENCE_MAX) {
        const station_id_t sequence = manager->next_dynamic_sequence++;
        const station_id_t candidate = STATION_DYNAMIC_ID_MASK | sequence;
        if (!id_in_use_locked(manager, candidate)) {
            *id = candidate;
            return ESP_OK;
        }
    }
    return ESP_ERR_INVALID_SIZE;
}

static size_t find_favorite_locked(
    const station_manager_t *manager,
    station_id_t id)
{
    for (size_t index = 0U; index < manager->favorite_count; ++index) {
        if (manager->favorites[index].id == id) {
            return index;
        }
    }
    return manager->favorite_count;
}

static void remove_favorite_at_locked(
    station_manager_t *manager,
    size_t index)
{
    const size_t remaining = manager->favorite_count - index - 1U;
    if (remaining > 0U) {
        memmove(
            &manager->favorites[index],
            &manager->favorites[index + 1U],
            remaining * sizeof(manager->favorites[0]));
    }
    --manager->favorite_count;
}

static esp_err_t lock_initialized(station_manager_t *manager)
{
    if (manager == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (manager_lock(manager) != ESP_OK) {
        return ESP_FAIL;
    }
    if (!manager->initialized) {
        manager_unlock(manager);
        return ESP_ERR_INVALID_STATE;
    }
    return ESP_OK;
}

esp_err_t station_manager_create(station_manager_t **manager)
{
    if (manager == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    *manager = NULL;

    station_manager_t *created = calloc(1U, sizeof(*created));
    if (created == NULL) {
        return ESP_ERR_NO_MEM;
    }
#ifdef STATION_MANAGER_HOST_TEST
    if (pthread_mutex_init(&created->mutex, NULL) != 0) {
        free(created);
        return ESP_ERR_NO_MEM;
    }
#else
    created->mutex = xSemaphoreCreateMutex();
    if (created->mutex == NULL) {
        free(created);
        return ESP_ERR_NO_MEM;
    }
#endif
    *manager = created;
    return ESP_OK;
}

esp_err_t station_manager_initialize(station_manager_t *manager)
{
    if (manager == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (manager_lock(manager) != ESP_OK) {
        return ESP_FAIL;
    }
    if (manager->initialized) {
        manager_unlock(manager);
        return ESP_ERR_INVALID_STATE;
    }

    memset(manager->favorites, 0, sizeof(manager->favorites));
    memset(&manager->temporary, 0, sizeof(manager->temporary));
    manager->favorite_count = 0U;
    manager->selected_id = 0U;
    manager->next_dynamic_sequence = 1U;
    manager->selected = false;
    manager->temporary_valid = false;

    const size_t factory_count = station_factory_count();
    if (factory_count > STATION_MANAGER_MAX_FAVORITES) {
        manager_unlock(manager);
        return STATION_MANAGER_ERR_FAVORITE_LIMIT;
    }
    for (size_t index = 0U; index < factory_count; ++index) {
        station_t factory_station;
        station_factory_get(index, &factory_station);
        if (validate_station(&factory_station, true) != ESP_OK ||
            id_in_use_locked(manager, factory_station.id) ||
            duplicate_locked(manager, &factory_station, 0U)) {
            manager_unlock(manager);
            return STATION_MANAGER_ERR_INVALID_STATION;
        }
        manager->favorites[manager->favorite_count++] = factory_station;
    }
    manager->initialized = true;
    manager_unlock(manager);
    return ESP_OK;
}

esp_err_t station_manager_destroy(station_manager_t *manager)
{
    if (manager == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
#ifdef STATION_MANAGER_HOST_TEST
    (void)pthread_mutex_destroy(&manager->mutex);
#else
    vSemaphoreDelete(manager->mutex);
#endif
    free(manager);
    return ESP_OK;
}

esp_err_t station_manager_get_favorite_count(
    station_manager_t *manager,
    size_t *count)
{
    if (count == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    esp_err_t err = lock_initialized(manager);
    if (err != ESP_OK) {
        return err;
    }
    *count = manager->favorite_count;
    manager_unlock(manager);
    return ESP_OK;
}

esp_err_t station_manager_list_favorites(
    station_manager_t *manager,
    station_t *stations,
    size_t capacity,
    size_t *count)
{
    if (count == NULL || (stations == NULL && capacity > 0U)) {
        return ESP_ERR_INVALID_ARG;
    }
    esp_err_t err = lock_initialized(manager);
    if (err != ESP_OK) {
        return err;
    }
    *count = manager->favorite_count;
    if (capacity < manager->favorite_count) {
        manager_unlock(manager);
        return ESP_ERR_INVALID_SIZE;
    }
    if (manager->favorite_count > 0U) {
        memcpy(
            stations,
            manager->favorites,
            manager->favorite_count * sizeof(manager->favorites[0]));
    }
    manager_unlock(manager);
    return ESP_OK;
}

esp_err_t station_manager_get(
    station_manager_t *manager,
    station_id_t id,
    station_t *station)
{
    if (station == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!valid_id(id)) {
        return STATION_MANAGER_ERR_INVALID_ID;
    }
    esp_err_t err = lock_initialized(manager);
    if (err != ESP_OK) {
        return err;
    }
    const size_t index = find_favorite_locked(manager, id);
    if (index == manager->favorite_count) {
        manager_unlock(manager);
        return ESP_ERR_NOT_FOUND;
    }
    *station = manager->favorites[index];
    manager_unlock(manager);
    return ESP_OK;
}

esp_err_t station_manager_get_favorite_at(
    station_manager_t *manager,
    size_t index,
    station_t *station)
{
    if (station == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    esp_err_t err = lock_initialized(manager);
    if (err != ESP_OK) {
        return err;
    }
    if (index >= manager->favorite_count) {
        manager_unlock(manager);
        return ESP_ERR_NOT_FOUND;
    }
    *station = manager->favorites[index];
    manager_unlock(manager);
    return ESP_OK;
}

esp_err_t station_manager_add(
    station_manager_t *manager,
    const station_t *station,
    station_id_t *created_id)
{
    if (station == NULL || created_id == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (station->id != 0U) {
        return STATION_MANAGER_ERR_INVALID_ID;
    }
    station_t candidate = *station;
    candidate.favorite = true;
    esp_err_t err = validate_station(&candidate, false);
    if (err != ESP_OK) {
        return err;
    }
    if (candidate.source == STATION_SOURCE_FACTORY) {
        return STATION_MANAGER_ERR_INVALID_STATION;
    }

    err = lock_initialized(manager);
    if (err != ESP_OK) {
        return err;
    }
    if (duplicate_locked(manager, &candidate, 0U) ||
        duplicate_temporary_locked(manager, &candidate)) {
        manager_unlock(manager);
        return STATION_MANAGER_ERR_DUPLICATE;
    }
    if (manager->favorite_count >= STATION_MANAGER_MAX_FAVORITES) {
        manager_unlock(manager);
        return STATION_MANAGER_ERR_FAVORITE_LIMIT;
    }
    err = allocate_dynamic_id_locked(manager, &candidate.id);
    if (err == ESP_OK) {
        manager->favorites[manager->favorite_count++] = candidate;
        *created_id = candidate.id;
    }
    manager_unlock(manager);
    return err;
}

esp_err_t station_manager_update(
    station_manager_t *manager,
    station_id_t id,
    const station_t *station)
{
    if (station == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!valid_id(id)) {
        return STATION_MANAGER_ERR_INVALID_ID;
    }
    station_t candidate = *station;
    candidate.id = id;
    candidate.favorite = true;
    esp_err_t err = validate_station(&candidate, true);
    if (err != ESP_OK) {
        return err;
    }

    err = lock_initialized(manager);
    if (err != ESP_OK) {
        return err;
    }
    const size_t index = find_favorite_locked(manager, id);
    if (index == manager->favorite_count) {
        manager_unlock(manager);
        return ESP_ERR_NOT_FOUND;
    }
    if (candidate.source != manager->favorites[index].source) {
        manager_unlock(manager);
        return STATION_MANAGER_ERR_SOURCE_IMMUTABLE;
    }
    if (duplicate_locked(manager, &candidate, id)) {
        manager_unlock(manager);
        return STATION_MANAGER_ERR_DUPLICATE;
    }
    manager->favorites[index] = candidate;
    manager_unlock(manager);
    return ESP_OK;
}

esp_err_t station_manager_remove(
    station_manager_t *manager,
    station_id_t id)
{
    if (!valid_id(id)) {
        return STATION_MANAGER_ERR_INVALID_ID;
    }
    esp_err_t err = lock_initialized(manager);
    if (err != ESP_OK) {
        return err;
    }
    const size_t index = find_favorite_locked(manager, id);
    if (index == manager->favorite_count) {
        manager_unlock(manager);
        return ESP_ERR_NOT_FOUND;
    }
    if (manager->selected && manager->selected_id == id) {
        manager->selected = false;
        manager->selected_id = 0U;
        manager->temporary_valid = false;
    }
    remove_favorite_at_locked(manager, index);
    manager_unlock(manager);
    return ESP_OK;
}

esp_err_t station_manager_set_favorite(
    station_manager_t *manager,
    station_id_t id,
    bool favorite)
{
    if (!valid_id(id)) {
        return STATION_MANAGER_ERR_INVALID_ID;
    }
    esp_err_t err = lock_initialized(manager);
    if (err != ESP_OK) {
        return err;
    }

    const size_t index = find_favorite_locked(manager, id);
    if (favorite) {
        if (index != manager->favorite_count) {
            manager_unlock(manager);
            return ESP_OK;
        }
        if (!manager->temporary_valid || manager->temporary.id != id) {
            manager_unlock(manager);
            return ESP_ERR_NOT_FOUND;
        }
        if (manager->favorite_count >= STATION_MANAGER_MAX_FAVORITES) {
            manager_unlock(manager);
            return STATION_MANAGER_ERR_FAVORITE_LIMIT;
        }
        if (duplicate_locked(manager, &manager->temporary, 0U)) {
            manager_unlock(manager);
            return STATION_MANAGER_ERR_DUPLICATE;
        }
        manager->temporary.favorite = true;
        manager->favorites[manager->favorite_count++] = manager->temporary;
        manager->temporary_valid = false;
        manager_unlock(manager);
        return ESP_OK;
    }

    if (index == manager->favorite_count &&
        manager->temporary_valid &&
        manager->temporary.id == id) {
        manager_unlock(manager);
        return ESP_OK;
    }
    if (index == manager->favorite_count) {
        manager_unlock(manager);
        return ESP_ERR_NOT_FOUND;
    }
    if (manager->selected && manager->selected_id == id) {
        manager->temporary = manager->favorites[index];
        manager->temporary.favorite = false;
        manager->temporary_valid = true;
    }
    remove_favorite_at_locked(manager, index);
    manager_unlock(manager);
    return ESP_OK;
}

esp_err_t station_manager_select(
    station_manager_t *manager,
    station_id_t id)
{
    if (!valid_id(id)) {
        return STATION_MANAGER_ERR_INVALID_ID;
    }
    esp_err_t err = lock_initialized(manager);
    if (err != ESP_OK) {
        return err;
    }
    if (find_favorite_locked(manager, id) == manager->favorite_count) {
        manager_unlock(manager);
        return ESP_ERR_NOT_FOUND;
    }
    manager->selected_id = id;
    manager->selected = true;
    manager->temporary_valid = false;
    manager_unlock(manager);
    return ESP_OK;
}

esp_err_t station_manager_select_temporary(
    station_manager_t *manager,
    const station_t *station)
{
    if (station == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    station_t candidate = *station;
    candidate.id = 0U;
    candidate.favorite = false;
    esp_err_t err = validate_station(&candidate, false);
    if (err != ESP_OK) {
        return err;
    }

    err = lock_initialized(manager);
    if (err != ESP_OK) {
        return err;
    }
    err = allocate_dynamic_id_locked(manager, &candidate.id);
    if (err == ESP_OK) {
        manager->temporary = candidate;
        manager->temporary_valid = true;
        manager->selected_id = candidate.id;
        manager->selected = true;
    }
    manager_unlock(manager);
    return err;
}

esp_err_t station_manager_get_selected(
    station_manager_t *manager,
    station_t *station)
{
    if (station == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    esp_err_t err = lock_initialized(manager);
    if (err != ESP_OK) {
        return err;
    }
    if (!manager->selected) {
        manager_unlock(manager);
        return ESP_ERR_NOT_FOUND;
    }
    if (manager->temporary_valid) {
        *station = manager->temporary;
        manager_unlock(manager);
        return ESP_OK;
    }
    const size_t index = find_favorite_locked(
        manager,
        manager->selected_id);
    if (index == manager->favorite_count) {
        manager_unlock(manager);
        return ESP_ERR_NOT_FOUND;
    }
    *station = manager->favorites[index];
    manager_unlock(manager);
    return ESP_OK;
}

esp_err_t station_manager_clear_selection(station_manager_t *manager)
{
    esp_err_t err = lock_initialized(manager);
    if (err != ESP_OK) {
        return err;
    }
    manager->selected = false;
    manager->selected_id = 0U;
    manager->temporary_valid = false;
    memset(&manager->temporary, 0, sizeof(manager->temporary));
    manager_unlock(manager);
    return ESP_OK;
}

esp_err_t station_manager_export_snapshot(
    station_manager_t *manager,
    station_manager_snapshot_t *snapshot)
{
    if (snapshot == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    esp_err_t err = lock_initialized(manager);
    if (err != ESP_OK) {
        return err;
    }
    memset(snapshot, 0, sizeof(*snapshot));
    snapshot->favorite_count = manager->favorite_count;
    snapshot->next_dynamic_sequence = manager->next_dynamic_sequence;
    if (manager->favorite_count > 0U) {
        memcpy(
            snapshot->favorites,
            manager->favorites,
            manager->favorite_count * sizeof(manager->favorites[0]));
    }
    manager_unlock(manager);
    return ESP_OK;
}

esp_err_t station_manager_replace_snapshot(
    station_manager_t *manager,
    const station_manager_snapshot_t *snapshot)
{
    esp_err_t err = validate_snapshot_contents(snapshot);
    if (err != ESP_OK) {
        return err;
    }
    err = lock_initialized(manager);
    if (err != ESP_OK) {
        return err;
    }
    memset(manager->favorites, 0, sizeof(manager->favorites));
    if (snapshot->favorite_count > 0U) {
        memcpy(
            manager->favorites,
            snapshot->favorites,
            snapshot->favorite_count * sizeof(manager->favorites[0]));
    }
    manager->favorite_count = snapshot->favorite_count;
    manager->next_dynamic_sequence = snapshot->next_dynamic_sequence;
    manager->selected_id = 0U;
    manager->selected = false;
    manager->temporary_valid = false;
    memset(&manager->temporary, 0, sizeof(manager->temporary));
    manager_unlock(manager);
    return ESP_OK;
}
