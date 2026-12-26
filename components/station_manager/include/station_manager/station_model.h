#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define STATION_MANAGER_MAX_FAVORITES 50U
#define STATION_NAME_MAX_LEN 96U
#define STATION_URL_MAX_LEN 511U
#define STATION_COUNTRY_CODE_MAX_LEN 2U
#define STATION_COUNTRY_MAX_LEN 64U
#define STATION_LANGUAGE_MAX_LEN 32U
#define STATION_MAX_TAGS 8U
#define STATION_TAG_MAX_LEN 32U
#define STATION_CODEC_MAX_LEN 32U
#define STATION_PROVIDER_ID_MAX_LEN 64U

typedef uint64_t station_id_t;

typedef enum {
    STATION_SOURCE_FACTORY = 0,
    STATION_SOURCE_MANUAL,
    STATION_SOURCE_RADIO_BROWSER,
} station_source_t;

typedef enum {
    STATION_DELIVERY_UNKNOWN = 0,
    STATION_DELIVERY_DIRECT_STREAM,
    STATION_DELIVERY_HLS,
} station_delivery_t;

typedef struct {
    station_id_t id;
    char name[STATION_NAME_MAX_LEN + 1U];
    char stream_url[STATION_URL_MAX_LEN + 1U];
    char source_url[STATION_URL_MAX_LEN + 1U];
    char country_code[STATION_COUNTRY_CODE_MAX_LEN + 1U];
    char country[STATION_COUNTRY_MAX_LEN + 1U];
    char language[STATION_LANGUAGE_MAX_LEN + 1U];
    char tags[STATION_MAX_TAGS][STATION_TAG_MAX_LEN + 1U];
    char codec[STATION_CODEC_MAX_LEN + 1U];
    uint32_t bitrate_bps;
    station_delivery_t delivery;
    station_source_t source;
    char provider_id[STATION_PROVIDER_ID_MAX_LEN + 1U];
    bool favorite;
} station_t;
