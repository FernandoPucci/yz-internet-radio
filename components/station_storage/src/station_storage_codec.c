#include "station_storage_codec.h"

#include "cJSON.h"

#include <ctype.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint32_t crc32_update(uint32_t crc, uint8_t byte)
{
    crc ^= byte;
    for (unsigned int bit = 0U; bit < 8U; ++bit) {
        crc = (crc & 1U) != 0U
                  ? (crc >> 1U) ^ 0xEDB88320U
                  : crc >> 1U;
    }
    return crc;
}

static uint32_t crc32(const char *data, size_t length)
{
    uint32_t value = 0xFFFFFFFFU;
    for (size_t index = 0U; index < length; ++index) {
        value = crc32_update(value, (uint8_t)data[index]);
    }
    return value ^ 0xFFFFFFFFU;
}

static bool copy_string(
    const cJSON *object,
    const char *key,
    char *destination,
    size_t capacity,
    bool required)
{
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(object, key);
    if (item == NULL) {
        return !required;
    }
    if (!cJSON_IsString(item) || item->valuestring == NULL) {
        return false;
    }
    const size_t length = strlen(item->valuestring);
    if (length >= capacity) {
        return false;
    }
    memcpy(destination, item->valuestring, length + 1U);
    return true;
}

static bool parse_decimal_u64(
    const cJSON *item,
    uint64_t *value,
    bool require_positive)
{
    if (item == NULL || !cJSON_IsString(item) || item->valuestring == NULL) {
        return false;
    }
    const char *text = item->valuestring;
    const size_t length = strlen(text);
    if (length == 0U || (length > 1U && text[0] == '0')) {
        return false;
    }
    uint64_t result = 0U;
    for (size_t index = 0U; index < length; ++index) {
        if (text[index] < '0' || text[index] > '9') {
            return false;
        }
        const uint64_t digit = (uint64_t)(text[index] - '0');
        if (result > (UINT64_MAX - digit) / 10U) {
            return false;
        }
        result = result * 10U + digit;
    }
    if (require_positive && result == 0U) {
        return false;
    }
    *value = result;
    return true;
}

static bool parse_hex_id(const cJSON *item, station_id_t *id)
{
    if (item == NULL || !cJSON_IsString(item) || item->valuestring == NULL ||
        strlen(item->valuestring) != 16U) {
        return false;
    }
    station_id_t result = 0U;
    for (size_t index = 0U; index < 16U; ++index) {
        const unsigned char character =
            (unsigned char)item->valuestring[index];
        uint8_t nibble;
        if (character >= '0' && character <= '9') {
            nibble = (uint8_t)(character - '0');
        } else if (character >= 'a' && character <= 'f') {
            nibble = (uint8_t)(character - 'a' + 10U);
        } else if (character >= 'A' && character <= 'F') {
            nibble = (uint8_t)(character - 'A' + 10U);
        } else {
            return false;
        }
        result = (result << 4U) | nibble;
    }
    *id = result;
    return result != 0U;
}

static bool parse_enum(
    const cJSON *object,
    const char *key,
    const char *const *names,
    size_t name_count,
    int *value)
{
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(object, key);
    if (item == NULL || !cJSON_IsString(item) || item->valuestring == NULL) {
        return false;
    }
    for (size_t index = 0U; index < name_count; ++index) {
        if (strcmp(item->valuestring, names[index]) == 0) {
            *value = (int)index;
            return true;
        }
    }
    return false;
}

static bool parse_station(
    const cJSON *object,
    station_t *station)
{
    if (object == NULL || !cJSON_IsObject(object) || station == NULL) {
        return false;
    }
    memset(station, 0, sizeof(*station));

    if (!parse_hex_id(
            cJSON_GetObjectItemCaseSensitive(object, "id"),
            &station->id) ||
        !copy_string(
            object,
            "name",
            station->name,
            sizeof(station->name),
            true) ||
        !copy_string(
            object,
            "stream_url",
            station->stream_url,
            sizeof(station->stream_url),
            true) ||
        !copy_string(
            object,
            "source_url",
            station->source_url,
            sizeof(station->source_url),
            true) ||
        !copy_string(
            object,
            "country_code",
            station->country_code,
            sizeof(station->country_code),
            true) ||
        !copy_string(
            object,
            "country",
            station->country,
            sizeof(station->country),
            true) ||
        !copy_string(
            object,
            "language",
            station->language,
            sizeof(station->language),
            true) ||
        !copy_string(
            object,
            "codec",
            station->codec,
            sizeof(station->codec),
            true) ||
        !copy_string(
            object,
            "provider_id",
            station->provider_id,
            sizeof(station->provider_id),
            true)) {
        return false;
    }

    const cJSON *bitrate = cJSON_GetObjectItemCaseSensitive(
        object,
        "bitrate_bps");
    if (bitrate == NULL || !cJSON_IsNumber(bitrate) ||
        bitrate->valuedouble < 0.0 ||
        bitrate->valuedouble > (double)UINT32_MAX ||
        bitrate->valuedouble != (double)(uint32_t)bitrate->valuedouble) {
        return false;
    }
    station->bitrate_bps = (uint32_t)bitrate->valuedouble;

    static const char *const delivery_names[] = {
        "unknown",
        "direct_stream",
        "hls",
    };
    static const char *const source_names[] = {
        "factory",
        "manual",
        "radio_browser",
    };
    int delivery = 0;
    int source = 0;
    if (!parse_enum(
            object,
            "delivery",
            delivery_names,
            sizeof(delivery_names) / sizeof(delivery_names[0]),
            &delivery) ||
        !parse_enum(
            object,
            "source",
            source_names,
            sizeof(source_names) / sizeof(source_names[0]),
            &source)) {
        return false;
    }
    station->delivery = (station_delivery_t)delivery;
    station->source = (station_source_t)source;

    const cJSON *tags = cJSON_GetObjectItemCaseSensitive(object, "tags");
    if (tags == NULL || !cJSON_IsArray(tags) ||
        (size_t)cJSON_GetArraySize(tags) > STATION_MAX_TAGS) {
        return false;
    }
    int tag_index = 0;
    const cJSON *tag = NULL;
    cJSON_ArrayForEach(tag, tags) {
        if (!cJSON_IsString(tag) || tag->valuestring == NULL ||
            strlen(tag->valuestring) >= STATION_TAG_MAX_LEN + 1U) {
            return false;
        }
        memcpy(
            station->tags[tag_index],
            tag->valuestring,
            strlen(tag->valuestring) + 1U);
        ++tag_index;
    }

    const cJSON *favorite = cJSON_GetObjectItemCaseSensitive(
        object,
        "favorite");
    if (favorite == NULL || !cJSON_IsTrue(favorite)) {
        return false;
    }
    station->favorite = true;
    return true;
}

static cJSON *station_to_json(const station_t *station)
{
    static const char *const delivery_names[] = {
        "unknown",
        "direct_stream",
        "hls",
    };
    static const char *const source_names[] = {
        "factory",
        "manual",
        "radio_browser",
    };
    char id[17];
    (void)snprintf(id, sizeof(id), "%016" PRIX64, station->id);

    cJSON *object = cJSON_CreateObject();
    if (object == NULL ||
        !cJSON_AddStringToObject(object, "id", id) ||
        !cJSON_AddStringToObject(object, "name", station->name) ||
        !cJSON_AddStringToObject(
            object,
            "stream_url",
            station->stream_url) ||
        !cJSON_AddStringToObject(
            object,
            "source_url",
            station->source_url) ||
        !cJSON_AddStringToObject(
            object,
            "country_code",
            station->country_code) ||
        !cJSON_AddStringToObject(object, "country", station->country) ||
        !cJSON_AddStringToObject(
            object,
            "language",
            station->language)) {
        cJSON_Delete(object);
        return NULL;
    }

    cJSON *tags = cJSON_CreateArray();
    if (tags == NULL || !cJSON_AddItemToObject(object, "tags", tags)) {
        cJSON_Delete(tags);
        cJSON_Delete(object);
        return NULL;
    }
    for (size_t index = 0U; index < STATION_MAX_TAGS; ++index) {
        if (station->tags[index][0] == '\0') {
            break;
        }
        cJSON *tag = cJSON_CreateString(station->tags[index]);
        if (tag == NULL || !cJSON_AddItemToArray(tags, tag)) {
            cJSON_Delete(tag);
            cJSON_Delete(object);
            return NULL;
        }
    }
    if (!cJSON_AddStringToObject(object, "codec", station->codec) ||
        !cJSON_AddNumberToObject(
            object,
            "bitrate_bps",
            (double)station->bitrate_bps) ||
        !cJSON_AddStringToObject(
            object,
            "delivery",
            delivery_names[station->delivery]) ||
        !cJSON_AddStringToObject(
            object,
            "source",
            source_names[station->source]) ||
        !cJSON_AddStringToObject(
            object,
            "provider_id",
            station->provider_id) ||
        !cJSON_AddTrueToObject(object, "favorite")) {
        cJSON_Delete(object);
        return NULL;
    }
    return object;
}

static cJSON *snapshot_to_json(
    const station_manager_snapshot_t *snapshot,
    uint64_t generation)
{
    char generation_text[21];
    char next_sequence_text[21];
    (void)snprintf(
        generation_text,
        sizeof(generation_text),
        "%" PRIu64,
        generation);
    (void)snprintf(
        next_sequence_text,
        sizeof(next_sequence_text),
        "%" PRIu64,
        snapshot->next_dynamic_sequence);

    cJSON *root = cJSON_CreateObject();
    cJSON *favorites = cJSON_CreateArray();
    if (root == NULL || favorites == NULL ||
        !cJSON_AddNumberToObject(
            root,
            "schema_version",
            STATION_STORAGE_SCHEMA_VERSION) ||
        !cJSON_AddStringToObject(
            root,
            "generation",
            generation_text) ||
        !cJSON_AddStringToObject(
            root,
            "next_dynamic_sequence",
            next_sequence_text) ||
        !cJSON_AddItemToObject(root, "favorites", favorites)) {
        cJSON_Delete(favorites);
        cJSON_Delete(root);
        return NULL;
    }
    for (size_t index = 0U; index < snapshot->favorite_count; ++index) {
        cJSON *station = station_to_json(&snapshot->favorites[index]);
        if (station == NULL || !cJSON_AddItemToArray(favorites, station)) {
            cJSON_Delete(station);
            cJSON_Delete(root);
            return NULL;
        }
    }
    return root;
}

static esp_err_t print_json(
    cJSON *root,
    char **document,
    size_t *length)
{
    char *printed = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    if (printed == NULL) {
        return ESP_ERR_NO_MEM;
    }
    const size_t printed_length = strlen(printed);
    if (printed_length > STATION_STORAGE_MAX_DOCUMENT_BYTES) {
        free(printed);
        return ESP_ERR_INVALID_SIZE;
    }
    *document = printed;
    *length = printed_length;
    return ESP_OK;
}

static esp_err_t encode_without_crc(
    const station_manager_snapshot_t *snapshot,
    uint64_t generation,
    char **document,
    size_t *length)
{
    return print_json(
        snapshot_to_json(snapshot, generation),
        document,
        length);
}

esp_err_t station_storage_encode(
    const station_manager_snapshot_t *snapshot,
    uint64_t generation,
    char **document,
    size_t *length)
{
    if (document == NULL || length == NULL || generation == 0U) {
        return ESP_ERR_INVALID_ARG;
    }
    *document = NULL;
    *length = 0U;
    esp_err_t err = station_manager_validate_snapshot(snapshot);
    if (err != ESP_OK) {
        return err;
    }

    char *without_crc = NULL;
    size_t without_crc_length = 0U;
    err = encode_without_crc(
        snapshot,
        generation,
        &without_crc,
        &without_crc_length);
    if (err != ESP_OK) {
        return err;
    }
    const uint32_t checksum = crc32(without_crc, without_crc_length);

    cJSON *root = cJSON_ParseWithLength(
        without_crc,
        without_crc_length);
    free(without_crc);
    char checksum_text[9];
    (void)snprintf(
        checksum_text,
        sizeof(checksum_text),
        "%08" PRIX32,
        checksum);
    if (root == NULL ||
        !cJSON_AddStringToObject(root, "crc32", checksum_text)) {
        cJSON_Delete(root);
        return ESP_ERR_NO_MEM;
    }
    return print_json(root, document, length);
}

static bool parse_crc(const cJSON *item, uint32_t *checksum)
{
    if (item == NULL || !cJSON_IsString(item) || item->valuestring == NULL ||
        strlen(item->valuestring) != 8U) {
        return false;
    }
    uint32_t result = 0U;
    for (size_t index = 0U; index < 8U; ++index) {
        const unsigned char character =
            (unsigned char)item->valuestring[index];
        uint8_t nibble;
        if (character >= '0' && character <= '9') {
            nibble = (uint8_t)(character - '0');
        } else if (character >= 'a' && character <= 'f') {
            nibble = (uint8_t)(character - 'a' + 10U);
        } else if (character >= 'A' && character <= 'F') {
            nibble = (uint8_t)(character - 'A' + 10U);
        } else {
            return false;
        }
        result = (result << 4U) | nibble;
    }
    *checksum = result;
    return true;
}

esp_err_t station_storage_decode(
    const char *document,
    size_t length,
    station_manager_snapshot_t *snapshot,
    uint64_t *generation)
{
    if (document == NULL || snapshot == NULL || generation == NULL ||
        length == 0U || length > STATION_STORAGE_MAX_DOCUMENT_BYTES) {
        return ESP_ERR_INVALID_ARG;
    }
    cJSON *root = cJSON_ParseWithLength(document, length);
    if (root == NULL || !cJSON_IsObject(root)) {
        cJSON_Delete(root);
        return ESP_ERR_INVALID_RESPONSE;
    }

    const cJSON *schema = cJSON_GetObjectItemCaseSensitive(
        root,
        "schema_version");
    if (schema == NULL || !cJSON_IsNumber(schema) ||
        schema->valuedouble != STATION_STORAGE_SCHEMA_VERSION) {
        cJSON_Delete(root);
        return ESP_ERR_NOT_SUPPORTED;
    }
    const cJSON *generation_item = cJSON_GetObjectItemCaseSensitive(
        root,
        "generation");
    const cJSON *next_item = cJSON_GetObjectItemCaseSensitive(
        root,
        "next_dynamic_sequence");
    uint64_t parsed_generation = 0U;
    uint64_t next_sequence = 0U;
    if (!parse_decimal_u64(
            generation_item,
            &parsed_generation,
            true) ||
        !parse_decimal_u64(next_item, &next_sequence, true)) {
        cJSON_Delete(root);
        return ESP_ERR_INVALID_RESPONSE;
    }

    const cJSON *favorites = cJSON_GetObjectItemCaseSensitive(
        root,
        "favorites");
    if (favorites == NULL || !cJSON_IsArray(favorites) ||
        cJSON_GetArraySize(favorites) < 0 ||
        (size_t)cJSON_GetArraySize(favorites) >
            STATION_MANAGER_MAX_FAVORITES) {
        cJSON_Delete(root);
        return ESP_ERR_INVALID_SIZE;
    }

    station_manager_snapshot_t *parsed = calloc(1U, sizeof(*parsed));
    if (parsed == NULL) {
        cJSON_Delete(root);
        return ESP_ERR_NO_MEM;
    }
    parsed->next_dynamic_sequence = next_sequence;
    const cJSON *item = NULL;
    cJSON_ArrayForEach(item, favorites) {
        if (!parse_station(
                item,
                &parsed->favorites[parsed->favorite_count])) {
            free(parsed);
            cJSON_Delete(root);
            return ESP_ERR_INVALID_RESPONSE;
        }
        ++parsed->favorite_count;
    }
    const cJSON *crc_item = cJSON_GetObjectItemCaseSensitive(
        root,
        "crc32");
    uint32_t supplied_crc = 0U;
    if (!parse_crc(crc_item, &supplied_crc)) {
        free(parsed);
        cJSON_Delete(root);
        return ESP_ERR_INVALID_CRC;
    }
    cJSON_Delete(root);

    char *canonical_without_crc = NULL;
    size_t canonical_length = 0U;
    esp_err_t err = encode_without_crc(
        parsed,
        parsed_generation,
        &canonical_without_crc,
        &canonical_length);
    if (err != ESP_OK) {
        free(parsed);
        return err;
    }
    const uint32_t calculated_crc = crc32(
        canonical_without_crc,
        canonical_length);
    free(canonical_without_crc);
    if (calculated_crc != supplied_crc) {
        free(parsed);
        return ESP_ERR_INVALID_CRC;
    }
    err = station_manager_validate_snapshot(parsed);
    if (err != ESP_OK) {
        free(parsed);
        return err;
    }
    *snapshot = *parsed;
    *generation = parsed_generation;
    free(parsed);
    return ESP_OK;
}
