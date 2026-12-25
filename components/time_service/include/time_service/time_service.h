#pragma once

#include "esp_err.h"
#include "freertos/FreeRTOS.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/time.h>
#include <time.h>

#define TIME_SERVICE_MAX_NTP_SERVERS 4U
#define TIME_SERVICE_TIMEZONE_ID_MAX_LEN 31U
#define TIME_SERVICE_TIMEZONE_RULE_MAX_LEN 31U
#define TIME_SERVICE_DEFAULT_TASK_STACK_SIZE 4096U
#define TIME_SERVICE_DEFAULT_TASK_PRIORITY 4U
#define TIME_SERVICE_DEFAULT_COMMAND_QUEUE_LENGTH 8U
#define TIME_SERVICE_DEFAULT_SYNC_INTERVAL_MS (60U * 60U * 1000U)

typedef struct time_service time_service_t;

typedef enum {
    TIME_SERVICE_STATE_NOT_INITIALIZED = 0,
    TIME_SERVICE_STATE_WAITING_SYNC,
    TIME_SERVICE_STATE_SYNCED,
    TIME_SERVICE_STATE_SYNC_ERROR,
} time_service_state_t;

typedef enum {
    TIME_SERVICE_NETWORK_EVENT_IPV4_LOST = 0,
    TIME_SERVICE_NETWORK_EVENT_IPV4_ACQUIRED,
} time_service_network_event_t;

typedef struct {
    uint32_t task_stack_size;
    UBaseType_t task_priority;
    uint32_t command_queue_length;
    uint32_t sync_interval_ms;

    /*
     * The logical identifier is resolved by the TimeService. The initial
     * supported identifier is "America/Sao_Paulo", mapped to "BRT3".
     */
    const char *timezone_id;

    size_t ntp_server_count;
    const char *ntp_servers[TIME_SERVICE_MAX_NTP_SERVERS];
} time_service_config_t;

typedef struct {
    time_service_state_t state;
    bool network_ready;
    bool sntp_initialized;
    bool sntp_started;
    bool has_valid_time;
    uint32_t generation;
    int64_t last_sync_timestamp_us;
    esp_err_t last_error;
    char timezone_id[TIME_SERVICE_TIMEZONE_ID_MAX_LEN + 1U];
} time_service_status_t;

typedef struct {
    bool valid;
    char text[6];
    struct tm local_time;
    time_t epoch_seconds;
    uint32_t generation;
    int64_t next_minute_monotonic_us;
} time_service_clock_snapshot_t;

void time_service_config_default(time_service_config_t *config);

esp_err_t time_service_create(
    time_service_t **service,
    const time_service_config_t *config);
esp_err_t time_service_initialize(time_service_t *service);
esp_err_t time_service_start(time_service_t *service);
esp_err_t time_service_stop(time_service_t *service);
esp_err_t time_service_deinitialize(time_service_t *service);
esp_err_t time_service_destroy(time_service_t *service);

/*
 * This operation is non-blocking. The network event is consumed by the
 * service task, which owns all esp_netif_sntp lifecycle calls.
 */
esp_err_t time_service_notify_network_event(
    time_service_t *service,
    time_service_network_event_t event);

/*
 * Only identifiers supported by the TimeService are accepted. Changing the
 * timezone is applied immediately and increments the clock generation.
 */
esp_err_t time_service_set_timezone(
    time_service_t *service,
    const char *timezone_id);
esp_err_t time_service_get_timezone(
    time_service_t *service,
    char *timezone_id,
    size_t capacity);

esp_err_t time_service_get_status(
    time_service_t *service,
    time_service_status_t *status);
esp_err_t time_service_get_clock_snapshot(
    time_service_t *service,
    time_service_clock_snapshot_t *snapshot);
