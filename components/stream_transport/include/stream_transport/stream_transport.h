#pragma once

#include "esp_err.h"
#include "freertos/FreeRTOS.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define STREAM_TRANSPORT_URL_MAX_LEN 512U
#define STREAM_TRANSPORT_CONTENT_TYPE_MAX_LEN 96U
#define STREAM_TRANSPORT_ICY_NAME_MAX_LEN 128U
#define STREAM_TRANSPORT_METADATA_MAX_LEN 4080U

typedef struct stream_transport stream_transport_t;

typedef enum {
    STREAM_TRANSPORT_STATE_IDLE = 0,
    STREAM_TRANSPORT_STATE_CONNECTING,
    STREAM_TRANSPORT_STATE_STREAMING,
    STREAM_TRANSPORT_STATE_STOPPING,
    STREAM_TRANSPORT_STATE_ERROR,
} stream_transport_state_t;

typedef struct {
    stream_transport_state_t state;
    int http_status;
    bool https;
    bool chunked;
    bool content_type_present;
    bool icy_metadata_present;
    uint32_t icy_metaint;
    bool icy_name_present;
    uint32_t icy_bitrate_kbps;
    uint32_t redirect_count;
    uint64_t bytes_received;
    uint64_t metadata_blocks;
    uint64_t read_errors;
    esp_err_t last_error;
    char original_url[STREAM_TRANSPORT_URL_MAX_LEN];
    char final_url[STREAM_TRANSPORT_URL_MAX_LEN];
    char content_type[STREAM_TRANSPORT_CONTENT_TYPE_MAX_LEN];
    char icy_name[STREAM_TRANSPORT_ICY_NAME_MAX_LEN];
} stream_transport_snapshot_t;

typedef esp_err_t (*stream_transport_audio_sink_t)(
    const uint8_t *data,
    size_t bytes,
    void *context);

typedef void (*stream_transport_metadata_sink_t)(
    const char *metadata,
    size_t bytes,
    void *context);

typedef void (*stream_transport_event_sink_t)(
    stream_transport_state_t state,
    esp_err_t error,
    void *context);

typedef struct {
    const char *url;
    uint32_t connection_timeout_ms;
    uint32_t read_timeout_ms;
    /*
     * Maximum wall-clock time without receiving any body bytes. Individual
     * esp_http_client read timeouts are tolerated until this limit.
     */
    uint32_t max_idle_time_ms;
    uint32_t max_redirects;
    uint32_t read_buffer_bytes;
    uint32_t task_stack_size;
    UBaseType_t task_priority;
    stream_transport_audio_sink_t audio_sink;
    stream_transport_metadata_sink_t metadata_sink;
    stream_transport_event_sink_t event_sink;
    void *sink_context;
} stream_transport_config_t;

void stream_transport_config_default(stream_transport_config_t *config);

esp_err_t stream_transport_create(
    stream_transport_t **transport,
    const stream_transport_config_t *config);
esp_err_t stream_transport_initialize(stream_transport_t *transport);
/*
 * Starts the connection task. The task performs DNS/TCP/TLS, validates the
 * peer through the configured certificate bundle, fetches the HTTP headers,
 * and then waits for stream_transport_start() before reading the body.
 */
esp_err_t stream_transport_connect(stream_transport_t *transport);
esp_err_t stream_transport_wait_connected(
    stream_transport_t *transport,
    TickType_t timeout_ticks);
esp_err_t stream_transport_start(stream_transport_t *transport);
esp_err_t stream_transport_stop(stream_transport_t *transport);
esp_err_t stream_transport_get_snapshot(
    stream_transport_t *transport,
    stream_transport_snapshot_t *snapshot);
esp_err_t stream_transport_destroy(stream_transport_t *transport);
