#pragma once

#include "audio_decoder/audio_decoder.h"
#include "audio_output_i2s.h"
#include "esp_err.h"
#include "stream_transport/stream_transport.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct audio_engine audio_engine_t;

typedef enum {
    AUDIO_ENGINE_STATE_IDLE = 0,
    AUDIO_ENGINE_STATE_CONNECTING,
    AUDIO_ENGINE_STATE_BUFFERING,
    AUDIO_ENGINE_STATE_PLAYING,
    AUDIO_ENGINE_STATE_STOPPING,
    AUDIO_ENGINE_STATE_ERROR,
} audio_engine_state_t;

typedef struct {
    const char *stream_url;
    audio_output_i2s_config_t output_config;
    size_t encoded_buffer_bytes;
    size_t decode_chunk_bytes;
    size_t pcm_conversion_buffer_bytes;
    size_t pcm_start_threshold_bytes;
    uint32_t task_stack_size;
    UBaseType_t task_priority;
    uint32_t operation_timeout_ms;
} audio_engine_config_t;

typedef struct {
    audio_engine_state_t state;
    bool session_active;
    uint64_t request_id;
    uint32_t session_generation;
    uint8_t volume_percent;
    bool format_valid;
    audio_decoder_format_t format;
    stream_transport_snapshot_t transport;
    audio_output_i2s_snapshot_t output;
    uint64_t decoded_pcm_bytes;
    uint64_t decoder_errors;
    size_t encoded_buffer_used_bytes;
    size_t encoded_buffer_high_water_bytes;
    size_t decode_pending_bytes;
    size_t decode_pending_high_water_bytes;
    uint64_t encoded_bytes_received;
    uint64_t encoded_bytes_to_decoder;
    uint64_t encoded_bytes_accepted;
    uint64_t decoder_process_calls;
    uint64_t decoder_process_time_us;
    uint64_t decoder_max_process_time_us;
    uint64_t decoder_slow_calls;
    audio_decoder_diagnostics_t decoder_diagnostics;
    esp_err_t last_error;
} audio_engine_snapshot_t;

typedef void (*audio_engine_event_sink_t)(
    audio_engine_state_t state,
    esp_err_t error,
    const audio_engine_snapshot_t *snapshot,
    uint64_t request_id,
    uint32_t session_generation,
    void *context);

typedef void (*audio_engine_metadata_sink_t)(
    const char *metadata,
    size_t bytes,
    void *context);

typedef void (*audio_engine_bitrate_sink_t)(
    uint32_t bitrate_bps,
    uint64_t request_id,
    uint32_t session_generation,
    void *context);

void audio_engine_config_default(audio_engine_config_t *config);

esp_err_t audio_engine_create(
    audio_engine_t **engine,
    const audio_engine_config_t *config,
    audio_engine_event_sink_t event_sink,
    void *event_context,
    audio_engine_metadata_sink_t metadata_sink,
    void *metadata_context,
    audio_engine_bitrate_sink_t bitrate_sink,
    void *bitrate_context);
esp_err_t audio_engine_initialize(audio_engine_t *engine);
esp_err_t audio_engine_start(audio_engine_t *engine);
esp_err_t audio_engine_play(
    audio_engine_t *engine,
    const char *stream_url,
    uint64_t request_id);
esp_err_t audio_engine_stop(audio_engine_t *engine);
esp_err_t audio_engine_stop_request(
    audio_engine_t *engine,
    uint64_t request_id);
esp_err_t audio_engine_set_volume(
    audio_engine_t *engine,
    uint8_t volume_percent);
esp_err_t audio_engine_get_snapshot(
    audio_engine_t *engine,
    audio_engine_snapshot_t *snapshot);
esp_err_t audio_engine_destroy(audio_engine_t *engine);
