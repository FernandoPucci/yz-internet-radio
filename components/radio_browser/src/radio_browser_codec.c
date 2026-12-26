#include "radio_browser_codec.h"

#include "cJSON.h"

#include <ctype.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static bool append_text(
    char *destination,
    size_t capacity,
    size_t *length,
    const char *text)
{
    const size_t text_length = strlen(text);
    if (*length >= capacity ||
        text_length >= capacity - *length) {
        return false;
    }
    memcpy(&destination[*length], text, text_length);
    *length += text_length;
    destination[*length] = '\0';
    return true;
}

static bool append_encoded(
    char *destination,
    size_t capacity,
    size_t *length,
    const char *text)
{
    static const char hex[] = "0123456789ABCDEF";
    for (size_t index = 0U; text[index] != '\0'; ++index) {
        const unsigned char byte = (unsigned char)text[index];
        if (isalnum(byte) || byte == '-' || byte == '.' ||
            byte == '_' || byte == '~') {
            if (*length + 1U >= capacity) {
                return false;
            }
            destination[(*length)++] = (char)byte;
        } else {
            if (*length + 3U >= capacity) {
                return false;
            }
            destination[(*length)++] = '%';
            destination[(*length)++] = hex[byte >> 4U];
            destination[(*length)++] = hex[byte & 0x0FU];
        }
        destination[*length] = '\0';
    }
    return true;
}

static bool append_uint(
    char *destination,
    size_t capacity,
    size_t *length,
    uint32_t value)
{
    char number[11];
    (void)snprintf(number, sizeof(number), "%" PRIu32, value);
    return append_text(destination, capacity, length, number);
}

static bool valid_mirror_url(const char *url)
{
    if (url == NULL || url[0] == '\0' ||
        (strncmp(url, "https://", 8U) != 0 &&
         strncmp(url, "http://", 7U) != 0)) {
        return false;
    }
    for (size_t index = 0U; url[index] != '\0'; ++index) {
        if ((unsigned char)url[index] <= 0x20U ||
            (unsigned char)url[index] == 0x7FU) {
            return false;
        }
    }
    return true;
}

static bool normalize_mirror(
    const char *source,
    char *destination,
    size_t capacity)
{
    if (!valid_mirror_url(source)) {
        return false;
    }
    const size_t length = strlen(source);
    if (length >= capacity) {
        return false;
    }
    memcpy(destination, source, length + 1U);
    while (length > 0U && destination[strlen(destination) - 1U] == '/') {
        destination[strlen(destination) - 1U] = '\0';
    }
    return destination[0] != '\0';
}

static bool mirror_exists(
    const radio_browser_mirror_t *mirrors,
    size_t count,
    const char *url)
{
    for (size_t index = 0U; index < count; ++index) {
        if (strcmp(mirrors[index].url, url) == 0) {
            return true;
        }
    }
    return false;
}

esp_err_t radio_browser_codec_build_search_url(
    const char *mirror,
    const radio_browser_search_request_t *request,
    char *url,
    size_t capacity)
{
    if (mirror == NULL || request == NULL || url == NULL || capacity == 0U) {
        return ESP_ERR_INVALID_ARG;
    }
    char base[RADIO_BROWSER_MIRROR_URL_MAX_LEN + 1U];
    if (!normalize_mirror(mirror, base, sizeof(base))) {
        return ESP_ERR_INVALID_ARG;
    }
    const uint32_t limit =
        request->limit == 0U
            ? RADIO_BROWSER_DEFAULT_LIMIT
            : request->limit > RADIO_BROWSER_MAX_RESULTS
                  ? RADIO_BROWSER_MAX_RESULTS
                  : request->limit;
    size_t length = 0U;
    url[0] = '\0';
    if (!append_text(
            url,
            capacity,
            &length,
            base) ||
        !append_text(
            url,
            capacity,
            &length,
            "/json/stations/search?")) {
        return ESP_ERR_INVALID_SIZE;
    }
    bool has_parameter = false;
#define APPEND_PARAMETER(name, value)                                      \
    do {                                                                   \
        if ((value) != NULL && (value)[0] != '\0') {                       \
            if ((has_parameter && !append_text(                           \
                    url, capacity, &length, "&")) ||                      \
                !append_text(url, capacity, &length, (name)) ||            \
                !append_text(url, capacity, &length, "=") ||               \
                !append_encoded(url, capacity, &length, (value))) {        \
                return ESP_ERR_INVALID_SIZE;                               \
            }                                                              \
            has_parameter = true;                                          \
        }                                                                  \
    } while (0)
    APPEND_PARAMETER("name", request->name);
    APPEND_PARAMETER("countrycode", request->country_code);
    APPEND_PARAMETER("tag", request->tag);
#undef APPEND_PARAMETER
    if (has_parameter && !append_text(url, capacity, &length, "&")) {
        return ESP_ERR_INVALID_SIZE;
    }
    if (!append_text(url, capacity, &length, "offset=") ||
        !append_uint(url, capacity, &length, request->offset) ||
        !append_text(url, capacity, &length, "&limit=") ||
        !append_uint(url, capacity, &length, limit) ||
        !append_text(
            url,
            capacity,
            &length,
            request->hide_broken
                ? "&hidebroken=true&order=name&reverse=false"
                : "&hidebroken=false&order=name&reverse=false")) {
        return ESP_ERR_INVALID_SIZE;
    }
    return ESP_OK;
}

esp_err_t radio_browser_codec_parse_servers(
    const char *document,
    size_t length,
    radio_browser_mirror_t *mirrors,
    size_t capacity,
    size_t *count)
{
    if (document == NULL || mirrors == NULL || count == NULL ||
        capacity == 0U || length == 0U) {
        return ESP_ERR_INVALID_ARG;
    }
    *count = 0U;
    cJSON *root = cJSON_ParseWithLength(document, length);
    if (root == NULL || !cJSON_IsArray(root)) {
        cJSON_Delete(root);
        return ESP_ERR_INVALID_RESPONSE;
    }
    const cJSON *server = NULL;
    cJSON_ArrayForEach(server, root) {
        if (*count >= capacity || *count >= RADIO_BROWSER_MAX_MIRRORS ||
            !cJSON_IsObject(server)) {
            continue;
        }
        const cJSON *url_item = cJSON_GetObjectItemCaseSensitive(
            server,
            "url");
        const cJSON *name_item = cJSON_GetObjectItemCaseSensitive(
            server,
            "name");
        char candidate[RADIO_BROWSER_MIRROR_URL_MAX_LEN + 1U];
        bool valid = false;
        if (cJSON_IsString(url_item) && url_item->valuestring != NULL) {
            valid = normalize_mirror(
                url_item->valuestring,
                candidate,
                sizeof(candidate));
        }
        if (!valid && cJSON_IsString(name_item) &&
            name_item->valuestring != NULL) {
            char from_name[RADIO_BROWSER_MIRROR_URL_MAX_LEN + 1U];
            (void)snprintf(
                from_name,
                sizeof(from_name),
                "https://%s",
                name_item->valuestring);
            valid = normalize_mirror(
                from_name,
                candidate,
                sizeof(candidate));
        }
        if (valid && !mirror_exists(mirrors, *count, candidate)) {
            (void)snprintf(
                mirrors[*count].url,
                sizeof(mirrors[*count].url),
                "%s",
                candidate);
            ++*count;
        }
    }
    cJSON_Delete(root);
    return *count > 0U ? ESP_OK : ESP_ERR_NOT_FOUND;
}

static bool copy_json_string(
    const cJSON *object,
    const char *key,
    char *destination,
    size_t capacity,
    bool required)
{
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(object, key);
    if (item == NULL || !cJSON_IsString(item) || item->valuestring == NULL) {
        return !required;
    }
    if (strlen(item->valuestring) >= capacity) {
        return false;
    }
    (void)snprintf(destination, capacity, "%s", item->valuestring);
    return true;
}

static bool is_http_url(const char *url)
{
    if (url == NULL ||
        (strncmp(url, "http://", 7U) != 0 &&
         strncmp(url, "https://", 8U) != 0)) {
        return false;
    }
    const char *authority = strstr(url, "://") + 3U;
    if (*authority == '\0') {
        return false;
    }
    for (const char *cursor = authority; *cursor != '\0'; ++cursor) {
        if (*cursor == '/' || *cursor == '?' || *cursor == '#') {
            return cursor != authority;
        }
        if ((unsigned char)*cursor <= 0x20U ||
            (unsigned char)*cursor == 0x7FU) {
            return false;
        }
    }
    return true;
}

static void trim_copy(
    char *destination,
    size_t capacity,
    const char *start,
    size_t length)
{
    while (length > 0U && isspace((unsigned char)*start)) {
        ++start;
        --length;
    }
    while (length > 0U && isspace((unsigned char)start[length - 1U])) {
        --length;
    }
    if (length >= capacity) {
        destination[0] = '\0';
        return;
    }
    memcpy(destination, start, length);
    destination[length] = '\0';
}

static bool copy_tags(const cJSON *object, station_t *station)
{
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(object, "tags");
    if (item == NULL || !cJSON_IsString(item) || item->valuestring == NULL) {
        return true;
    }
    const char *start = item->valuestring;
    size_t tag_count = 0U;
    for (const char *cursor = start;; ++cursor) {
        if (*cursor == ',' || *cursor == '\0') {
            if (tag_count >= STATION_MAX_TAGS) {
                return false;
            }
            trim_copy(
                station->tags[tag_count],
                sizeof(station->tags[tag_count]),
                start,
                (size_t)(cursor - start));
            if (station->tags[tag_count][0] != '\0') {
                ++tag_count;
            }
            if (*cursor == '\0') {
                break;
            }
            start = cursor + 1U;
        }
    }
    return true;
}

static bool parse_station(
    const cJSON *object,
    radio_browser_result_t *result)
{
    if (object == NULL || result == NULL || !cJSON_IsObject(object)) {
        return false;
    }
    station_t station = {0};
    if (!copy_json_string(
            object,
            "stationuuid",
            station.provider_id,
            sizeof(station.provider_id),
            true) ||
        !copy_json_string(
            object,
            "name",
            station.name,
            sizeof(station.name),
            true)) {
        return false;
    }
    const cJSON *resolved = cJSON_GetObjectItemCaseSensitive(
        object,
        "url_resolved");
    const cJSON *url = cJSON_GetObjectItemCaseSensitive(object, "url");
    const char *stream_url =
        cJSON_IsString(resolved) && resolved->valuestring != NULL &&
                resolved->valuestring[0] != '\0'
            ? resolved->valuestring
            : cJSON_IsString(url) && url->valuestring != NULL
                  ? url->valuestring
                  : NULL;
    if (stream_url == NULL ||
        !is_http_url(stream_url) ||
        strlen(stream_url) >= sizeof(station.stream_url)) {
        return false;
    }
    (void)snprintf(
        station.stream_url,
        sizeof(station.stream_url),
        "%s",
        stream_url);

    const cJSON *homepage = cJSON_GetObjectItemCaseSensitive(
        object,
        "homepage");
    if (cJSON_IsString(homepage) && homepage->valuestring != NULL &&
        strlen(homepage->valuestring) < sizeof(station.source_url) &&
        is_http_url(homepage->valuestring)) {
        (void)snprintf(
            station.source_url,
            sizeof(station.source_url),
            "%s",
            homepage->valuestring);
    }
    if (!copy_json_string(
            object,
            "countrycode",
            station.country_code,
            sizeof(station.country_code),
            false) ||
        !copy_json_string(
            object,
            "country",
            station.country,
            sizeof(station.country),
            false) ||
        !copy_json_string(
            object,
            "language",
            station.language,
            sizeof(station.language),
            false) ||
        !copy_json_string(
            object,
            "codec",
            station.codec,
            sizeof(station.codec),
            false) ||
        !copy_tags(object, &station)) {
        return false;
    }

    const cJSON *bitrate = cJSON_GetObjectItemCaseSensitive(
        object,
        "bitrate");
    if (bitrate != NULL && cJSON_IsNumber(bitrate)) {
        if (bitrate->valuedouble < 0.0 ||
            bitrate->valuedouble >
                (double)UINT32_MAX / 1000.0 ||
            bitrate->valuedouble != (double)(uint32_t)bitrate->valuedouble) {
            return false;
        }
        station.bitrate_bps = (uint32_t)bitrate->valuedouble * 1000U;
    }
    const cJSON *hls = cJSON_GetObjectItemCaseSensitive(object, "hls");
    station.delivery =
        (cJSON_IsTrue(hls) ||
         (cJSON_IsNumber(hls) && hls->valuedouble != 0.0))
            ? STATION_DELIVERY_HLS
            : STATION_DELIVERY_DIRECT_STREAM;
    station.source = STATION_SOURCE_RADIO_BROWSER;
    station.favorite = false;
    result->station = station;
    return true;
}

esp_err_t radio_browser_codec_parse_stations(
    const char *document,
    size_t length,
    radio_browser_search_response_t *response)
{
    if (document == NULL || response == NULL || length == 0U) {
        return ESP_ERR_INVALID_ARG;
    }
    response->count = 0U;
    response->has_more = false;
    cJSON *root = cJSON_ParseWithLength(document, length);
    if (root == NULL || !cJSON_IsArray(root)) {
        cJSON_Delete(root);
        response->last_error = ESP_ERR_INVALID_RESPONSE;
        return response->last_error;
    }
    const cJSON *item = NULL;
    cJSON_ArrayForEach(item, root) {
        if (response->count >= RADIO_BROWSER_MAX_RESULTS) {
            response->has_more = true;
            break;
        }
        radio_browser_result_t result;
        if (parse_station(item, &result)) {
            response->results[response->count++] = result;
        }
    }
    response->has_more =
        response->has_more ||
        (response->limit > 0U && response->count >= response->limit);
    cJSON_Delete(root);
    response->last_error = ESP_OK;
    return ESP_OK;
}
