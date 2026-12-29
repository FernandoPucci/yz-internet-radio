#pragma once

#include "esp_err.h"
#include "station_manager/station_model.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define APPLICATION_DISCOVERY_NAME_MAX_LEN 96U
#define APPLICATION_DISCOVERY_TAG_MAX_LEN 96U
#define APPLICATION_DISCOVERY_COUNTRY_CODE_MAX_LEN 2U
#define APPLICATION_DISCOVERY_MAX_RESULTS 20U
#define APPLICATION_DISCOVERY_COUNTRY_MAX_LEN 64U
#define APPLICATION_DISCOVERY_CODEC_MAX_LEN 32U
#define APPLICATION_DISCOVERY_ERR_BASE 0x7200
#define APPLICATION_DISCOVERY_ERR_CANCELLED \
    (APPLICATION_DISCOVERY_ERR_BASE + 1)
#define APPLICATION_DISCOVERY_ERR_DEADLINE \
    (APPLICATION_DISCOVERY_ERR_BASE + 2)
#define APPLICATION_DISCOVERY_ERR_RESULT_EXPIRED \
    (APPLICATION_DISCOVERY_ERR_BASE + 3)

typedef struct application_discovery_page application_discovery_page_t;

typedef struct {
    char name[APPLICATION_DISCOVERY_NAME_MAX_LEN + 1U];
    char country_code[APPLICATION_DISCOVERY_COUNTRY_CODE_MAX_LEN + 1U];
    char tag[APPLICATION_DISCOVERY_TAG_MAX_LEN + 1U];
    uint32_t offset;
    uint32_t limit;
} application_discovery_query_t;

typedef struct {
    size_t count;
    uint32_t offset;
    uint32_t limit;
    bool has_more;
} application_discovery_page_info_t;

typedef enum {
    APPLICATION_DISCOVERY_IDLE = 0,
    APPLICATION_DISCOVERY_LOADING,
    APPLICATION_DISCOVERY_CANCELLING,
    APPLICATION_DISCOVERY_READY,
    APPLICATION_DISCOVERY_EMPTY,
    APPLICATION_DISCOVERY_CANCELLED,
    APPLICATION_DISCOVERY_TIMEOUT,
    APPLICATION_DISCOVERY_ERROR,
} application_discovery_phase_t;

typedef struct {
    application_discovery_phase_t phase;
    uint64_t discovery_request_id;
    uint32_t page_generation;
    uint32_t offset;
    uint32_t limit;
    size_t count;
    bool has_more;
    bool page_valid;
    esp_err_t last_error;
} application_discovery_state_t;

typedef struct {
    uint64_t discovery_request_id;
    uint32_t page_generation;
    uint16_t result_index;
} application_station_token_t;

typedef enum {
    APPLICATION_STATION_COMPATIBILITY_UNKNOWN = 0,
    APPLICATION_STATION_COMPATIBILITY_COMPATIBLE,
    APPLICATION_STATION_COMPATIBILITY_INCOMPATIBLE,
} application_station_compatibility_t;

typedef enum {
    APPLICATION_STATION_DELIVERY_UNKNOWN = 0,
    APPLICATION_STATION_DELIVERY_DIRECT_STREAM,
    APPLICATION_STATION_DELIVERY_HLS,
} application_station_delivery_t;

typedef struct {
    application_station_token_t token;
    station_id_t station_id;
    char name[APPLICATION_DISCOVERY_NAME_MAX_LEN + 1U];
    char country_code[APPLICATION_DISCOVERY_COUNTRY_CODE_MAX_LEN + 1U];
    char country[APPLICATION_DISCOVERY_COUNTRY_MAX_LEN + 1U];
    char tags[APPLICATION_DISCOVERY_TAG_MAX_LEN + 1U];
    char codec[APPLICATION_DISCOVERY_CODEC_MAX_LEN + 1U];
    uint32_t bitrate_bps;
    bool bitrate_valid;
    application_station_delivery_t delivery;
    application_station_compatibility_t compatibility;
} application_station_view_t;

typedef struct {
    esp_err_t (*search)(
        const application_discovery_query_t *query,
        uint64_t discovery_request_id,
        uint64_t deadline_us,
        application_discovery_page_t **page,
        void *context);
    esp_err_t (*page_get_info)(
        const application_discovery_page_t *page,
        application_discovery_page_info_t *info,
        void *context);
    esp_err_t (*page_copy_station)(
        const application_discovery_page_t *page,
        size_t index,
        application_station_view_t *view,
        void *context);
    /*
     * Copies the normalized domain model without exposing page-owned memory.
     * This callback is optional for read-only discovery backends and required
     * by Controller operations that select or favorite a remote result.
     */
    esp_err_t (*page_copy_station_model)(
        const application_discovery_page_t *page,
        size_t index,
        station_t *station,
        void *context);
    void (*page_release)(
        application_discovery_page_t *page,
        void *context);
    esp_err_t (*cancel)(uint64_t discovery_request_id, void *context);
    void *context;
} application_discovery_backend_t;
