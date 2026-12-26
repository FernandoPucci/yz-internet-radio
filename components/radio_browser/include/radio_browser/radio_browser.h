#pragma once

#include "esp_err.h"
#include "station_manager/station_manager.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define RADIO_BROWSER_MAX_MIRRORS 8U
#define RADIO_BROWSER_MIRROR_URL_MAX_LEN 127U
#define RADIO_BROWSER_MAX_RESULTS 20U
#define RADIO_BROWSER_MAX_QUERY_LEN 96U
#define RADIO_BROWSER_DEFAULT_LIMIT 20U
#define RADIO_BROWSER_MAX_RESPONSE_BYTES (256U * 1024U)
#define RADIO_BROWSER_USER_AGENT_MAX_LEN 63U
#define RADIO_BROWSER_MAX_WIRE_RESULTS (RADIO_BROWSER_MAX_RESULTS + 1U)
#define RADIO_BROWSER_DEFAULT_CONNECTION_TIMEOUT_MS 10000U
#define RADIO_BROWSER_MAX_CONNECTION_TIMEOUT_MS 60000U
#define RADIO_BROWSER_DEFAULT_OPERATION_TIMEOUT_MS 30000U
#define RADIO_BROWSER_MAX_OPERATION_TIMEOUT_MS 120000U

#define RADIO_BROWSER_ERR_BASE 0x7100
#define RADIO_BROWSER_ERR_CANCELLED (RADIO_BROWSER_ERR_BASE + 1)
#define RADIO_BROWSER_ERR_DEADLINE (RADIO_BROWSER_ERR_BASE + 2)

typedef struct radio_browser radio_browser_t;

typedef struct {
    char url[RADIO_BROWSER_MIRROR_URL_MAX_LEN + 1U];
} radio_browser_mirror_t;

typedef struct {
    uint32_t connection_timeout_ms;
    uint32_t operation_timeout_ms;
    uint32_t max_response_bytes;
    char user_agent[RADIO_BROWSER_USER_AGENT_MAX_LEN + 1U];
} radio_browser_config_t;

typedef struct {
    const char *name;
    const char *country_code;
    const char *tag;
    uint32_t offset;
    uint32_t limit;
    bool hide_broken;
} radio_browser_search_request_t;

typedef struct {
    station_t station;
} radio_browser_result_t;

typedef struct {
    radio_browser_result_t results[RADIO_BROWSER_MAX_RESULTS];
    size_t count;
    uint32_t offset;
    uint32_t limit;
    bool has_more;
    esp_err_t last_error;
} radio_browser_search_response_t;

void radio_browser_config_default(radio_browser_config_t *config);

esp_err_t radio_browser_create(
    radio_browser_t **browser,
    const radio_browser_config_t *config);
esp_err_t radio_browser_initialize(radio_browser_t *browser);
esp_err_t radio_browser_deinitialize(radio_browser_t *browser);
/*
 * Deinitialization prevents new operations; an operation already in progress
 * is allowed to finish. Destroy waits for those operations. The caller must
 * not start a new operation after destroy begins.
 */
esp_err_t radio_browser_destroy(radio_browser_t *browser);

/*
 * Requests cooperative cancellation of all operations active at the time of
 * the call. The current HTTP read may finish its socket timeout first.
 */
esp_err_t radio_browser_cancel(radio_browser_t *browser);

/*
 * Cancels only the operation identified by request_id. A stale cancellation
 * cannot invalidate a later operation.
 */
esp_err_t radio_browser_cancel_request(
    radio_browser_t *browser,
    uint64_t request_id);

/*
 * Discovers current HTTPS mirrors through /json/servers. If discovery fails,
 * the built-in mirrors remain available for a later search attempt.
 */
esp_err_t radio_browser_discover(radio_browser_t *browser);

esp_err_t radio_browser_search(
    radio_browser_t *browser,
    const radio_browser_search_request_t *request,
    radio_browser_search_response_t *response);

esp_err_t radio_browser_search_until(
    radio_browser_t *browser,
    const radio_browser_search_request_t *request,
    radio_browser_search_response_t *response,
    uint64_t deadline_us);

esp_err_t radio_browser_search_until_request(
    radio_browser_t *browser,
    uint64_t request_id,
    const radio_browser_search_request_t *request,
    radio_browser_search_response_t *response,
    uint64_t deadline_us);

esp_err_t radio_browser_get_mirrors(
    radio_browser_t *browser,
    radio_browser_mirror_t *mirrors,
    size_t capacity,
    size_t *count);

/*
 * These operations only affect the RAM state of StationManager. Persistence
 * must be performed by the caller through the StationStorage transaction API
 * after promotion.
 */
esp_err_t radio_browser_select_temporary(
    station_manager_t *manager,
    const radio_browser_result_t *result);

esp_err_t radio_browser_promote_selected(
    station_manager_t *manager,
    station_id_t *promoted_id);
