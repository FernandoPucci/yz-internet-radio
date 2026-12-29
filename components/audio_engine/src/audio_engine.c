#include "audio_engine/audio_engine.h"

#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/stream_buffer.h"
#include "freertos/task.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *TAG = "audio_engine";

#define AUDIO_ENGINE_INTERNAL_HEAP_CAPS \
    (MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)
#define AUDIO_ENGINE_DMA_HEAP_CAPS \
    (MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA)
#define AUDIO_ENGINE_PSRAM_HEAP_CAPS \
    (MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)

#define AUDIO_ENGINE_DEFAULT_ENCODED_BUFFER_BYTES 65536U
#define AUDIO_ENGINE_DEFAULT_DECODE_CHUNK_BYTES 4096U
#define AUDIO_ENGINE_DEFAULT_PCM_CONVERSION_BYTES 16384U
#define AUDIO_ENGINE_DEFAULT_PCM_START_THRESHOLD_BYTES 262144U
#define AUDIO_ENGINE_DEFAULT_TASK_STACK_SIZE 8192U
#define AUDIO_ENGINE_DEFAULT_TASK_PRIORITY 7U
#define AUDIO_ENGINE_DEFAULT_OPERATION_TIMEOUT_MS 1000U
#define AUDIO_ENGINE_CONNECTION_WAIT_EXTRA_MS 25000U
#define AUDIO_ENGINE_COMMAND_QUEUE_LENGTH 8U
#define AUDIO_ENGINE_DECODER_SLOW_REFERENCE_US 250000U
#define AUDIO_ENGINE_DIAGNOSTICS_INTERVAL_US 5000000ULL

typedef enum {
    AUDIO_ENGINE_COMMAND_START = 0,
    AUDIO_ENGINE_COMMAND_STOP,
    AUDIO_ENGINE_COMMAND_SESSION_FAILURE,
    AUDIO_ENGINE_COMMAND_SHUTDOWN,
} audio_engine_command_type_t;

typedef struct {
    audio_engine_command_type_t type;
    esp_err_t error;
    uint32_t generation;
    uint64_t request_id;
    char stream_url[STREAM_TRANSPORT_URL_MAX_LEN];
} audio_engine_command_t;

typedef struct {
    struct audio_engine *engine;
    uint32_t generation;
    uint64_t request_id;
} audio_engine_session_context_t;

struct audio_engine {
    audio_engine_config_t config;
    audio_engine_event_sink_t event_sink;
    void *event_context;
    audio_engine_metadata_sink_t metadata_sink;
    void *metadata_context;
    audio_engine_bitrate_sink_t bitrate_sink;
    void *bitrate_context;

    SemaphoreHandle_t state_mutex;
    SemaphoreHandle_t lifecycle_mutex;
    SemaphoreHandle_t session_stopped;
    SemaphoreHandle_t control_stopped;
    QueueHandle_t command_queue;
    TaskHandle_t control_task;
    TaskHandle_t session_task;

    audio_decoder_t *decoder;
    audio_output_i2s_t *output;
    stream_transport_t *transport;
    StreamBufferHandle_t encoded_stream;
    StaticStreamBuffer_t *encoded_stream_control;
    uint8_t *encoded_stream_storage;
    uint8_t *encoded_buffer;
    uint8_t *decode_pending;
    size_t decode_pending_size;
    size_t decode_pending_capacity;
    uint8_t *pcm_buffer;

    bool initialized;
    volatile bool control_running;
    volatile bool session_running;
    volatile bool session_accepting;
    volatile bool stop_requested;
    volatile bool start_requested;
    bool session_failure_requested;
    esp_err_t session_failure_error;
    uint64_t diagnostics_session_started_at_us;
    uint32_t requested_generation;
    uint32_t active_generation;
    uint64_t active_request_id;
    audio_engine_session_context_t session_context;
    audio_engine_snapshot_t snapshot;
};

static bool session_resources_present(const audio_engine_t *engine)
{
    return engine->transport != NULL ||
           engine->decoder != NULL ||
           engine->output != NULL ||
           engine->session_task != NULL ||
           engine->encoded_stream != NULL ||
           engine->encoded_stream_control != NULL ||
           engine->encoded_stream_storage != NULL ||
           engine->encoded_buffer != NULL ||
           engine->decode_pending != NULL ||
           engine->pcm_buffer != NULL;
}

static void log_memory_snapshot(
    audio_engine_t *engine,
    const char *stage)
{
    ESP_LOGI(
        TAG,
        "memory stage=%s total_free=%zu total_largest=%zu "
        "internal_free=%zu internal_largest=%zu "
        "dma_free=%zu dma_largest=%zu "
        "psram_free=%zu psram_largest=%zu "
        "session_task=%s transport=%s decoder=%s output=%s encoded_stream=%s",
        stage,
        esp_get_free_heap_size(),
        heap_caps_get_largest_free_block(MALLOC_CAP_8BIT),
        heap_caps_get_free_size(AUDIO_ENGINE_INTERNAL_HEAP_CAPS),
        heap_caps_get_largest_free_block(AUDIO_ENGINE_INTERNAL_HEAP_CAPS),
        heap_caps_get_free_size(AUDIO_ENGINE_DMA_HEAP_CAPS),
        heap_caps_get_largest_free_block(AUDIO_ENGINE_DMA_HEAP_CAPS),
        heap_caps_get_free_size(AUDIO_ENGINE_PSRAM_HEAP_CAPS),
        heap_caps_get_largest_free_block(AUDIO_ENGINE_PSRAM_HEAP_CAPS),
        engine->session_task != NULL ? "active" : "none",
        engine->transport != NULL ? "allocated" : "none",
        engine->decoder != NULL ? "allocated" : "none",
        engine->output != NULL ? "allocated" : "none",
        engine->encoded_stream != NULL ? "allocated" : "none");
}

static void publish_event(
    audio_engine_t *engine,
    audio_engine_state_t state,
    esp_err_t error,
    const audio_engine_snapshot_t *snapshot,
    uint64_t request_id,
    uint32_t session_generation)
{
    if (engine->event_sink != NULL) {
        engine->event_sink(
            state,
            error,
            snapshot,
            request_id,
            session_generation,
            engine->event_context);
    }
}

static bool decoder_formats_structurally_equal(
    const audio_decoder_format_t *left,
    const audio_decoder_format_t *right)
{
    return left->sample_rate_hz == right->sample_rate_hz &&
           left->channels == right->channels &&
           left->bits_per_sample == right->bits_per_sample;
}

static void set_state(
    audio_engine_t *engine,
    audio_engine_state_t state,
    esp_err_t error,
    uint64_t request_id,
    uint32_t session_generation)
{
    audio_engine_snapshot_t event_snapshot = {0};
    if (xSemaphoreTake(engine->state_mutex, pdMS_TO_TICKS(100)) ==
        pdTRUE) {
        engine->snapshot.state = state;
        engine->snapshot.request_id = request_id;
        engine->snapshot.session_generation = session_generation;
        if (error != ESP_OK) {
            engine->snapshot.last_error = error;
        }
        event_snapshot = engine->snapshot;
        xSemaphoreGive(engine->state_mutex);
    }
    publish_event(
        engine,
        state,
        error,
        &event_snapshot,
        request_id,
        session_generation);

    if (state == AUDIO_ENGINE_STATE_PLAYING) {
        log_memory_snapshot(engine, "playing");
    }
}

static esp_err_t enqueue_command(
    audio_engine_t *engine,
    audio_engine_command_type_t type,
    esp_err_t error,
    uint32_t generation,
    uint64_t request_id,
    const char *stream_url)
{
    audio_engine_command_t command = {
        .type = type,
        .error = error,
        .generation = generation,
        .request_id = request_id,
    };
    if (stream_url != NULL) {
        (void)snprintf(
            command.stream_url,
            sizeof(command.stream_url),
            "%s",
            stream_url);
    }
    return xQueueSend(engine->command_queue, &command, 0) == pdPASS
               ? ESP_OK
               : ESP_ERR_TIMEOUT;
}

static void request_session_failure(
    audio_engine_t *engine,
    esp_err_t error,
    uint32_t generation)
{
    if (generation != engine->active_generation ||
        !engine->session_accepting) {
        return;
    }
    if (error == ESP_OK) {
        error = ESP_FAIL;
    }
    engine->session_accepting = false;
    engine->stop_requested = true;
    if (!engine->session_failure_requested) {
        engine->session_failure_requested = true;
        engine->session_failure_error = error;
        if (enqueue_command(
                engine,
                AUDIO_ENGINE_COMMAND_SESSION_FAILURE,
                error,
                generation,
                engine->active_request_id,
                NULL) != ESP_OK) {
            ESP_LOGE(TAG, "failed to enqueue session failure: %s",
                     esp_err_to_name(error));
        }
    }
}

static esp_err_t transport_audio_sink(
    const uint8_t *data,
    size_t bytes,
    void *context)
{
    audio_engine_session_context_t *session_context =
        (audio_engine_session_context_t *)context;
    audio_engine_t *engine =
        session_context != NULL ? session_context->engine : NULL;
    if (engine == NULL || data == NULL || bytes == 0U ||
        session_context->generation != engine->active_generation ||
        session_context->request_id != engine->active_request_id ||
        !engine->session_accepting || engine->encoded_stream == NULL) {
        return ESP_ERR_INVALID_STATE;
    }

    const size_t sent = xStreamBufferSend(
        engine->encoded_stream,
        data,
        bytes,
        pdMS_TO_TICKS(engine->config.operation_timeout_ms));
    if (!engine->session_accepting) {
        return ESP_ERR_INVALID_STATE;
    }
    return sent == bytes ? ESP_OK : ESP_ERR_TIMEOUT;
}

static void transport_event_sink(
    stream_transport_state_t state,
    esp_err_t error,
    void *context)
{
    audio_engine_session_context_t *session_context =
        (audio_engine_session_context_t *)context;
    audio_engine_t *engine =
        session_context != NULL ? session_context->engine : NULL;
    if (engine == NULL) {
        return;
    }
    if (state == STREAM_TRANSPORT_STATE_ERROR &&
        !engine->stop_requested) {
        request_session_failure(
            engine,
            error,
            session_context->generation);
    }
}

static void transport_metadata_sink(
    const char *metadata,
    size_t bytes,
    void *context)
{
    audio_engine_session_context_t *session_context =
        (audio_engine_session_context_t *)context;
    audio_engine_t *engine =
        session_context != NULL ? session_context->engine : NULL;
    if (engine == NULL || metadata == NULL || bytes == 0U ||
        session_context->generation != engine->active_generation ||
        session_context->request_id != engine->active_request_id ||
        !engine->session_accepting) {
        return;
    }
    if (engine->metadata_sink != NULL) {
        engine->metadata_sink(
            metadata,
            bytes,
            engine->metadata_context);
    }
}

static void update_engine_diagnostics(
    audio_engine_t *engine,
    size_t received_bytes,
    size_t decoder_input_bytes,
    size_t accepted_bytes,
    uint64_t process_elapsed_us,
    bool process_call)
{
    size_t encoded_used_bytes = 0U;
    if (engine->encoded_stream != NULL) {
        encoded_used_bytes =
            xStreamBufferBytesAvailable(engine->encoded_stream);
    }

    audio_decoder_diagnostics_t decoder_diagnostics = {0};
    if (engine->decoder != NULL) {
        (void)audio_decoder_get_diagnostics(
            engine->decoder,
            &decoder_diagnostics);
    }

    if (xSemaphoreTake(engine->state_mutex, pdMS_TO_TICKS(100)) !=
        pdTRUE) {
        return;
    }
    engine->snapshot.encoded_buffer_used_bytes = encoded_used_bytes;
    if (encoded_used_bytes >
        engine->snapshot.encoded_buffer_high_water_bytes) {
        engine->snapshot.encoded_buffer_high_water_bytes =
            encoded_used_bytes;
    }
    engine->snapshot.decode_pending_bytes = engine->decode_pending_size;
    if (engine->decode_pending_size >
        engine->snapshot.decode_pending_high_water_bytes) {
        engine->snapshot.decode_pending_high_water_bytes =
            engine->decode_pending_size;
    }
    engine->snapshot.encoded_bytes_received += received_bytes;
    engine->snapshot.encoded_bytes_to_decoder += decoder_input_bytes;
    engine->snapshot.encoded_bytes_accepted += accepted_bytes;
    if (process_call) {
        ++engine->snapshot.decoder_process_calls;
        engine->snapshot.decoder_process_time_us += process_elapsed_us;
        if (process_elapsed_us >
            engine->snapshot.decoder_max_process_time_us) {
            engine->snapshot.decoder_max_process_time_us =
                process_elapsed_us;
        }
        if (process_elapsed_us > AUDIO_ENGINE_DECODER_SLOW_REFERENCE_US) {
            ++engine->snapshot.decoder_slow_calls;
        }
    }
    engine->snapshot.decoder_diagnostics = decoder_diagnostics;
    xSemaphoreGive(engine->state_mutex);
}

static const char *decoder_invalid_size_reason_name(
    audio_decoder_invalid_size_reason_t reason)
{
    switch (reason) {
    case AUDIO_DECODER_INVALID_SIZE_REASON_RESYNC_FAILURE:
        return "resync_failure";
    case AUDIO_DECODER_INVALID_SIZE_REASON_RESYNC_NO_REDUCTION:
        return "resync_no_reduction";
    case AUDIO_DECODER_INVALID_SIZE_REASON_INPUT_OVERFLOW:
        return "input_overflow";
    case AUDIO_DECODER_INVALID_SIZE_REASON_GROWTH_UINT32:
        return "growth_uint32";
    case AUDIO_DECODER_INVALID_SIZE_REASON_GROWTH_CAPACITY:
        return "growth_capacity";
    case AUDIO_DECODER_INVALID_SIZE_REASON_NEEDED_SIZE_ZERO:
        return "needed_size_zero";
    case AUDIO_DECODER_INVALID_SIZE_REASON_NONE:
    default:
        return "none_or_not_invalid_size";
    }
}

static const char *decoder_adts_reject_reason_name(
    audio_decoder_adts_reject_reason_t reason)
{
    switch (reason) {
    case AUDIO_DECODER_ADTS_REJECT_HEADER_INCOMPLETE:
        return "header_incomplete";
    case AUDIO_DECODER_ADTS_REJECT_SAMPLING_FREQUENCY:
        return "sampling_frequency";
    case AUDIO_DECODER_ADTS_REJECT_HEADER_LENGTH:
        return "header_length";
    case AUDIO_DECODER_ADTS_REJECT_FRAME_LENGTH:
        return "frame_length";
    case AUDIO_DECODER_ADTS_REJECT_NONE:
    default:
        return "none";
    }
}

static esp_err_t capture_decoder_diagnostics(
    audio_engine_t *engine,
    audio_decoder_diagnostics_t *diagnostics)
{
    if (engine == NULL || diagnostics == NULL || engine->decoder == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    memset(diagnostics, 0, sizeof(*diagnostics));
    return audio_decoder_get_diagnostics(engine->decoder, diagnostics);
}

static void log_decoder_failure_diagnostics(
    esp_err_t decode_error,
    size_t accepted,
    size_t pending,
    esp_err_t capture_error,
    const audio_decoder_diagnostics_t *diagnostics)
{
    const bool captured =
        diagnostics != NULL && diagnostics->captured &&
        capture_error == ESP_OK;
    const audio_decoder_diagnostics_t empty = {0};
    const audio_decoder_diagnostics_t *value =
        diagnostics != NULL ? diagnostics : &empty;

    ESP_LOGE(
        TAG,
        "AAC_DIAGNOSTICS captured=%s capture_error=%s "
        "decoder_error=%s(0x%08" PRIx32 ") accepted=%zu pending=%zu",
        captured ? "true" : "false",
        esp_err_to_name(capture_error),
        esp_err_to_name(decode_error),
        (uint32_t)decode_error,
        accepted,
        pending);
    ESP_LOGE(
        TAG,
        "AAC_DIAGNOSTICS input_size=%zu input_capacity=%zu "
        "max_input_size=%" PRIu64 " last_received_bytes=%zu "
        "last_accepted_bytes=%zu last_process_bytes=%zu "
        "last_candidate_offset=%zu last_frame_length=%zu "
        "last_frame_length_valid=%s",
        value->input_size,
        value->input_capacity,
        value->max_input_size,
        value->last_received_bytes,
        value->last_accepted_bytes,
        value->last_process_bytes,
        value->last_candidate_offset,
        value->last_frame_length,
        value->last_frame_length_valid ? "true" : "false");
    ESP_LOGE(
        TAG,
        "AAC_DIAGNOSTICS last_adts_header_valid=%s "
        "last_adts_header=%02x%02x%02x%02x%02x%02x%02x "
        "last_adts_rejection_reason=%s(%u) "
        "invalid_size_reason=%s(%u)",
        value->last_adts_header_valid ? "true" : "false",
        value->last_adts_header[0],
        value->last_adts_header[1],
        value->last_adts_header[2],
        value->last_adts_header[3],
        value->last_adts_header[4],
        value->last_adts_header[5],
        value->last_adts_header[6],
        decoder_adts_reject_reason_name(value->last_adts_rejection_reason),
        (unsigned)value->last_adts_rejection_reason,
        decoder_invalid_size_reason_name(value->last_invalid_size_reason),
        (unsigned)value->last_invalid_size_reason);
    ESP_LOGE(
        TAG,
        "AAC_DIAGNOSTICS resync_failure=%" PRIu64
        " resync_no_reduction=%" PRIu64
        " input_overflow=%" PRIu64
        " growth_uint32=%" PRIu64
        " growth_capacity=%" PRIu64
        " needed_size_zero=%" PRIu64,
        value->invalid_size_resync_failure_count,
        value->invalid_size_resync_no_reduction_count,
        value->invalid_size_input_overflow_count,
        value->invalid_size_growth_count,
        value->invalid_size_capacity_count,
        value->invalid_size_needed_size_zero_count);
    ESP_LOGE(
        TAG,
        "AAC_DIAGNOSTICS data_lack_count=%" PRIu64
        " no_progress_count=%" PRIu64
        " last_raw_consumed=%" PRIu32
        " last_decoded_size=%" PRIu32
        " last_needed_size=%" PRIu32
        " last_library_result_valid=%s last_library_error=%" PRId32,
        value->data_lack_count,
        value->no_progress_count,
        value->last_raw_consumed,
        value->last_decoded_size,
        value->last_needed_size,
        value->last_library_result_valid ? "true" : "false",
        value->last_library_error);
}

static void log_decode_pending_overflow(
    audio_engine_t *engine,
    size_t received)
{
    audio_decoder_diagnostics_t decoder_diagnostics = {0};
    const esp_err_t diagnostics_error =
        capture_decoder_diagnostics(engine, &decoder_diagnostics);
    audio_output_i2s_snapshot_t output_snapshot = {0};
    if (engine->output != NULL) {
        (void)audio_output_i2s_get_snapshot(
            engine->output,
            &output_snapshot);
    }

    size_t encoded_used_bytes = 0U;
    if (engine->encoded_stream != NULL) {
        encoded_used_bytes =
            xStreamBufferBytesAvailable(engine->encoded_stream);
    }
    size_t encoded_high_water_bytes = 0U;
    size_t pending_high_water_bytes = 0U;
    if (xSemaphoreTake(engine->state_mutex, pdMS_TO_TICKS(100)) ==
        pdTRUE) {
        encoded_high_water_bytes =
            engine->snapshot.encoded_buffer_high_water_bytes;
        pending_high_water_bytes =
            engine->snapshot.decode_pending_high_water_bytes;
        if (diagnostics_error == ESP_OK) {
            engine->snapshot.decoder_diagnostics = decoder_diagnostics;
        }
        xSemaphoreGive(engine->state_mutex);
    }

    ESP_LOGE(
        TAG,
        "DECODE_PENDING_OVERFLOW pending=%zu capacity=%zu received=%zu "
        "encoded_used=%zu encoded_high_water=%zu "
        "pending_high_water=%zu decoder_capture=%s",
        engine->decode_pending_size,
        engine->decode_pending_capacity,
        received,
        encoded_used_bytes,
        encoded_high_water_bytes,
        pending_high_water_bytes,
        esp_err_to_name(diagnostics_error));
    ESP_LOGE(
        TAG,
        "DECODE_PENDING_OVERFLOW decoder_input=%zu/%zu "
        "decoder_max_input=%" PRIu64
        " data_lack=%" PRIu64 " no_progress=%" PRIu64
        " last_raw_consumed=%" PRIu32
        " last_decoded_size=%" PRIu32
        " last_needed_size=%" PRIu32,
        decoder_diagnostics.input_size,
        decoder_diagnostics.input_capacity,
        decoder_diagnostics.max_input_size,
        decoder_diagnostics.data_lack_count,
        decoder_diagnostics.no_progress_count,
        decoder_diagnostics.last_raw_consumed,
        decoder_diagnostics.last_decoded_size,
        decoder_diagnostics.last_needed_size);
    ESP_LOGE(
        TAG,
        "DECODE_PENDING_OVERFLOW pcm_used=%zu/%zu pcm_min=%zu "
        "pcm_max=%zu pcm_avg=%zu underflows=%" PRIu64
        " silence_blocks=%" PRIu64 " write_timeouts=%" PRIu64
        " write_failures=%" PRIu64,
        output_snapshot.pcm_buffer_used_bytes,
        output_snapshot.pcm_buffer_bytes,
        output_snapshot.pcm_buffer_min_used_bytes,
        output_snapshot.pcm_buffer_max_used_bytes,
        output_snapshot.pcm_buffer_average_used_bytes,
        output_snapshot.pcm_underflows,
        output_snapshot.pcm_silence_blocks,
        output_snapshot.write_timeouts,
        output_snapshot.write_failures);
}

static esp_err_t decoder_pcm_sink(
    const uint8_t *pcm,
    size_t bytes,
    const audio_decoder_format_t *format,
    void *context)
{
    audio_engine_session_context_t *session_context =
        (audio_engine_session_context_t *)context;
    audio_engine_t *engine =
        session_context != NULL ? session_context->engine : NULL;
    if (engine == NULL || pcm == NULL || format == NULL ||
        engine->output == NULL ||
        session_context->generation != engine->active_generation ||
        session_context->request_id != engine->active_request_id ||
        format->sample_format != AUDIO_DECODER_SAMPLE_FORMAT_S16_LE ||
        format->channels != 2U ||
        bytes % (2U * sizeof(int16_t)) != 0U) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!engine->session_accepting) {
        return ESP_ERR_INVALID_STATE;
    }

    const size_t sample_count = bytes / sizeof(int16_t);
    const size_t output_bytes = sample_count * sizeof(int32_t);
    if (output_bytes > engine->config.pcm_conversion_buffer_bytes) {
        ESP_LOGE(
            TAG,
            "PCM_CONVERSION_OVERFLOW decoded_bytes=%zu converted_bytes=%zu "
            "conversion_capacity=%zu sample_count=%zu",
            bytes,
            output_bytes,
            engine->config.pcm_conversion_buffer_bytes,
            sample_count);
        return ESP_ERR_NO_MEM;
    }

    audio_output_i2s_snapshot_t current_output;
    if (audio_output_i2s_get_snapshot(
            engine->output,
            &current_output) != ESP_OK) {
        return ESP_ERR_INVALID_STATE;
    }
    if (current_output.sample_rate_hz != format->sample_rate_hz) {
        if (current_output.state == AUDIO_OUTPUT_I2S_STATE_RUNNING) {
            esp_err_t stop_err = audio_output_i2s_stop(engine->output);
            if (stop_err != ESP_OK) {
                return stop_err;
            }
        }
        const audio_output_i2s_pcm_format_config_t output_format = {
            .sample_rate_hz = format->sample_rate_hz,
            .channels = format->channels,
            .sample_format = AUDIO_OUTPUT_I2S_PCM_FORMAT_S32_LE,
            .bits_per_sample = 32U,
            .slot_bit_width = 32U,
        };
        const esp_err_t format_err = audio_output_i2s_set_format(
            engine->output,
            &output_format);
        if (format_err != ESP_OK) {
            return format_err;
        }
        set_state(
            engine,
            AUDIO_ENGINE_STATE_BUFFERING,
            ESP_OK,
            engine->active_request_id,
            engine->active_generation);
    }

    const int16_t *input_samples = (const int16_t *)pcm;
    int32_t *output_samples = (int32_t *)engine->pcm_buffer;
    for (size_t index = 0; index < sample_count; ++index) {
        output_samples[index] = (int32_t)input_samples[index] * 65536;
    }

    const esp_err_t write_err = audio_output_i2s_write_pcm(
        engine->output,
        output_samples,
        output_bytes,
        pdMS_TO_TICKS(engine->config.operation_timeout_ms));
    if (write_err != ESP_OK) {
        return write_err;
    }

    bool structural_format_changed = false;
    bool bitrate_changed = false;
    uint32_t bitrate_bps = 0U;
    audio_engine_snapshot_t format_event_snapshot = {0};
    if (xSemaphoreTake(engine->state_mutex, pdMS_TO_TICKS(100)) ==
        pdTRUE) {
        structural_format_changed =
            !engine->snapshot.format_valid ||
            !decoder_formats_structurally_equal(
                &engine->snapshot.format,
                format);
        bitrate_changed =
            !engine->snapshot.format_valid ||
            engine->snapshot.format.bitrate_bps != format->bitrate_bps;
        engine->snapshot.format = *format;
        engine->snapshot.format_valid = true;
        engine->snapshot.decoded_pcm_bytes += bytes;
        bitrate_bps = format->bitrate_bps;
        if (structural_format_changed) {
            format_event_snapshot = engine->snapshot;
        }
        xSemaphoreGive(engine->state_mutex);
    }
    if (structural_format_changed) {
        ESP_LOGI(
            TAG,
            "decoded PCM format sample_rate=%" PRIu32
            " channels=%u bits=%u bitrate=%" PRIu32,
            format->sample_rate_hz,
            (unsigned)format->channels,
            (unsigned)format->bits_per_sample,
            format->bitrate_bps);
        /*
         * Format updates use the existing event path. The snapshot is copied
         * while protected, but the application callback must never run while
         * state_mutex is held.
         */
        publish_event(
            engine,
            format_event_snapshot.state,
            ESP_OK,
            &format_event_snapshot,
            session_context->request_id,
            session_context->generation);
    }
    if (bitrate_changed && !structural_format_changed &&
        engine->bitrate_sink != NULL) {
        engine->bitrate_sink(
            bitrate_bps,
            session_context->request_id,
            session_context->generation,
            engine->bitrate_context);
    }

    audio_output_i2s_snapshot_t output_snapshot;
    if (audio_output_i2s_get_snapshot(
            engine->output,
            &output_snapshot) == ESP_OK &&
        output_snapshot.pcm_buffer_used_bytes >=
            engine->config.pcm_start_threshold_bytes &&
        (output_snapshot.state == AUDIO_OUTPUT_I2S_STATE_READY ||
         output_snapshot.state == AUDIO_OUTPUT_I2S_STATE_STOPPED)) {
        const esp_err_t start_err = audio_output_i2s_start(engine->output);
        if (start_err != ESP_OK) {
            return start_err;
        }
        set_state(
            engine,
            AUDIO_ENGINE_STATE_PLAYING,
            ESP_OK,
            engine->active_request_id,
            engine->active_generation);
    }
    return ESP_OK;
}

static void free_session_buffers(audio_engine_t *engine);

static esp_err_t session_pipeline_start(audio_engine_t *engine)
{
    if (engine->config.encoded_buffer_bytes == SIZE_MAX) {
        return ESP_ERR_INVALID_SIZE;
    }

    audio_output_i2s_config_t output_config = engine->config.output_config;
    output_config.mode = AUDIO_OUTPUT_I2S_MODE_EXTERNAL_PCM;
    if (output_config.external_pcm_buffer_bytes == 0U) {
        return ESP_ERR_INVALID_ARG;
    }
    /*
     * Reserve and initialize all DMA-owned I2S resources before opening the
     * AAC decoder. The decoder and its registered implementation can consume
     * or fragment the small internal DMA-capable heap even though its own
     * buffers are ordinary internal allocations.
     */
    esp_err_t err = audio_output_i2s_create(&engine->output, &output_config);
    if (err != ESP_OK) {
        return err;
    }
    log_memory_snapshot(engine, "after_i2s_create_before_decoder");
    err = audio_output_i2s_initialize(engine->output);
    if (err != ESP_OK) {
        return err;
    }
    log_memory_snapshot(engine, "after_i2s_before_decoder");

    /*
     * The stream control object is an internal allocation and can consume
     * the same small DMA-capable heap used by the I2S descriptors/work
     * buffer. Allocate it only after the DMA-owned I2S resources are safely
     * reserved.
     */
    const size_t encoded_storage_bytes =
        engine->config.encoded_buffer_bytes + 1U;
    engine->encoded_stream_control = heap_caps_calloc(
        1U,
        sizeof(*engine->encoded_stream_control),
        AUDIO_ENGINE_INTERNAL_HEAP_CAPS);
    engine->encoded_stream_storage = heap_caps_malloc(
        encoded_storage_bytes,
        AUDIO_ENGINE_PSRAM_HEAP_CAPS);
    if (engine->encoded_stream_control == NULL ||
        engine->encoded_stream_storage == NULL) {
        return ESP_ERR_NO_MEM;
    }
    engine->encoded_stream = xStreamBufferCreateStatic(
        encoded_storage_bytes,
        1U,
        engine->encoded_stream_storage,
        engine->encoded_stream_control);
    if (engine->encoded_stream == NULL) {
        return ESP_ERR_NO_MEM;
    }
    log_memory_snapshot(engine, "after_encoded_stream");

    audio_decoder_config_t decoder_config;
    audio_decoder_config_default(&decoder_config);
    err = audio_decoder_create(
        &engine->decoder,
        &decoder_config);
    if (err != ESP_OK) {
        return err;
    }
    err = audio_decoder_initialize(engine->decoder);
    if (err != ESP_OK) {
        return err;
    }
    log_memory_snapshot(engine, "after_decoder");

    engine->encoded_buffer = heap_caps_malloc(
        engine->config.decode_chunk_bytes,
        AUDIO_ENGINE_PSRAM_HEAP_CAPS);
    if (engine->config.decode_chunk_bytes > SIZE_MAX / 4U) {
        return ESP_ERR_INVALID_SIZE;
    }
    engine->decode_pending_capacity =
        engine->config.decode_chunk_bytes * 4U;
    engine->decode_pending = heap_caps_malloc(
        engine->decode_pending_capacity,
        AUDIO_ENGINE_PSRAM_HEAP_CAPS);
    engine->pcm_buffer = heap_caps_malloc(
        engine->config.pcm_conversion_buffer_bytes,
        AUDIO_ENGINE_PSRAM_HEAP_CAPS);
    if (engine->encoded_buffer == NULL ||
        engine->decode_pending == NULL ||
        engine->pcm_buffer == NULL) {
        return ESP_ERR_NO_MEM;
    }

    uint8_t volume_percent = 100U;
    if (xSemaphoreTake(engine->state_mutex, pdMS_TO_TICKS(100)) ==
        pdTRUE) {
        volume_percent = engine->snapshot.volume_percent;
        xSemaphoreGive(engine->state_mutex);
    }
    err = audio_output_i2s_set_volume(engine->output, volume_percent);
    if (err != ESP_OK) {
        return err;
    }
    log_memory_snapshot(engine, "after_audio_buffers");
    return ESP_OK;
}

static void session_task(void *context)
{
    audio_engine_t *engine = (audio_engine_t *)context;
    esp_err_t err = ESP_OK;

    if (!engine->session_running || !engine->session_accepting) {
        err = ESP_ERR_INVALID_STATE;
    } else {
        err = stream_transport_wait_connected(
            engine->transport,
            pdMS_TO_TICKS(engine->config.operation_timeout_ms +
                          AUDIO_ENGINE_CONNECTION_WAIT_EXTRA_MS));
        if (err == ESP_OK) {
            log_memory_snapshot(engine, "after_tls_handshake");
        }
    }
    if (err == ESP_OK &&
        engine->session_running &&
        engine->session_accepting) {
        err = session_pipeline_start(engine);
    }
    if (err == ESP_OK &&
        engine->session_running &&
        engine->session_accepting) {
        err = stream_transport_start(engine->transport);
    }
    if (err == ESP_OK &&
        engine->session_running &&
        engine->session_accepting) {
        set_state(
            engine,
            AUDIO_ENGINE_STATE_BUFFERING,
            ESP_OK,
            engine->active_request_id,
            engine->active_generation);
    }

    while (err == ESP_OK &&
           engine->session_running &&
           engine->session_accepting) {
        const size_t received = xStreamBufferReceive(
            engine->encoded_stream,
            engine->encoded_buffer,
            engine->config.decode_chunk_bytes,
            pdMS_TO_TICKS(engine->config.operation_timeout_ms));
        if (received == 0U) {
            update_engine_diagnostics(
                engine,
                0U,
                0U,
                0U,
                0U,
                false);
            continue;
        }

        if (engine->decode_pending_size >
                engine->decode_pending_capacity ||
            received >
                engine->decode_pending_capacity -
                    engine->decode_pending_size) {
            log_decode_pending_overflow(engine, received);
            request_session_failure(
                engine,
                ESP_ERR_NO_MEM,
                engine->active_generation);
            break;
        }
        memcpy(
            engine->decode_pending + engine->decode_pending_size,
            engine->encoded_buffer,
            received);
        engine->decode_pending_size += received;
        update_engine_diagnostics(
            engine,
            received,
            0U,
            0U,
            0U,
            false);

        while (engine->decode_pending_size > 0U &&
               engine->session_running &&
               engine->session_accepting) {
            const size_t decoder_input_bytes = engine->decode_pending_size;
            size_t accepted = 0U;
            const int64_t decoder_started_us = esp_timer_get_time();
            const esp_err_t decode_err = audio_decoder_process(
                engine->decoder,
                engine->decode_pending,
                engine->decode_pending_size,
                decoder_pcm_sink,
                &engine->session_context,
                &accepted);
            const uint64_t decoder_elapsed_us =
                (uint64_t)(esp_timer_get_time() - decoder_started_us);
            update_engine_diagnostics(
                engine,
                0U,
                decoder_input_bytes,
                accepted,
                decoder_elapsed_us,
                true);
            if (accepted > engine->decode_pending_size) {
                request_session_failure(
                    engine,
                    ESP_ERR_INVALID_RESPONSE,
                    engine->active_generation);
                break;
            }
            if (accepted > 0U) {
                engine->decode_pending_size -= accepted;
                if (engine->decode_pending_size > 0U) {
                    memmove(
                        engine->decode_pending,
                        engine->decode_pending + accepted,
                        engine->decode_pending_size);
                }
            }
            if (decode_err == ESP_ERR_TIMEOUT) {
                audio_decoder_diagnostics_t timeout_diagnostics = {0};
                const bool decoder_progress =
                    capture_decoder_diagnostics(
                        engine,
                        &timeout_diagnostics) == ESP_OK &&
                    (timeout_diagnostics.last_raw_consumed > 0U ||
                     timeout_diagnostics.last_decoded_size > 0U);
                if (accepted == 0U &&
                    engine->decode_pending_size ==
                        engine->decode_pending_capacity &&
                    !decoder_progress) {
                    request_session_failure(
                        engine,
                        decode_err,
                        engine->active_generation);
                }
                /*
                 * The decoder deliberately limits each batch because
                 * HE-AAC/SBR may otherwise monopolize the CPU while the
                 * stream remains continuously readable.
                 */
                vTaskDelay(1);
                if (accepted > 0U || decoder_progress) {
                    continue;
                }
                break;
            }
            if (decode_err != ESP_OK) {
                if (decode_err == ESP_ERR_INVALID_STATE &&
                    (!engine->session_accepting || engine->stop_requested)) {
                    break;
                }
                /*
                 * Capture and copy the decoder diagnostics before the
                 * failure command can stop the session and destroy it.
                 * The event published after cleanup uses this copied value.
                 */
                audio_decoder_diagnostics_t failure_diagnostics = {0};
                const esp_err_t diagnostics_error =
                    capture_decoder_diagnostics(
                        engine,
                        &failure_diagnostics);
                if (xSemaphoreTake(
                        engine->state_mutex,
                        pdMS_TO_TICKS(100)) == pdTRUE) {
                    ++engine->snapshot.decoder_errors;
                    if (diagnostics_error == ESP_OK) {
                        engine->snapshot.decoder_diagnostics =
                            failure_diagnostics;
                    }
                    xSemaphoreGive(engine->state_mutex);
                }
                log_decoder_failure_diagnostics(
                    decode_err,
                    accepted,
                    engine->decode_pending_size,
                    diagnostics_error,
                    &failure_diagnostics);
                request_session_failure(
                    engine,
                    decode_err,
                    engine->active_generation);
                break;
            }
            if (accepted == 0U) {
                break;
            }
            /*
             * Yield even when one decoder call consumed its whole pending
             * buffer. Some AAC+ streams make each call expensive enough that
             * relying only on the batch timeout can still starve the idle task
             * and the PCM output task.
             */
            vTaskDelay(1);
        }
    }

    if (err != ESP_OK &&
        engine->session_running &&
        engine->session_accepting) {
        request_session_failure(
            engine,
            err,
            engine->active_generation);
    }
    engine->session_task = NULL;
    xSemaphoreGive(engine->session_stopped);
    vTaskDelete(NULL);
}

static void free_session_buffers(audio_engine_t *engine)
{
    if (engine->encoded_stream != NULL) {
        vStreamBufferDelete(engine->encoded_stream);
        engine->encoded_stream = NULL;
    }
    heap_caps_free(engine->encoded_stream_control);
    heap_caps_free(engine->encoded_stream_storage);
    heap_caps_free(engine->encoded_buffer);
    heap_caps_free(engine->decode_pending);
    heap_caps_free(engine->pcm_buffer);
    engine->encoded_stream_control = NULL;
    engine->encoded_stream_storage = NULL;
    engine->encoded_buffer = NULL;
    engine->decode_pending = NULL;
    engine->pcm_buffer = NULL;
    engine->decode_pending_size = 0U;
    engine->decode_pending_capacity = 0U;
}

static esp_err_t session_cleanup(
    audio_engine_t *engine,
    esp_err_t requested_error)
{
    esp_err_t cleanup_error = ESP_OK;
    bool transport_stopped = true;
    bool session_task_stopped = true;
    engine->session_accepting = false;
    engine->stop_requested = true;
    engine->session_running = false;

    if (engine->transport != NULL) {
        const esp_err_t err = stream_transport_stop(engine->transport);
        if (err != ESP_OK && cleanup_error == ESP_OK) {
            cleanup_error = err;
        }
        transport_stopped = err == ESP_OK;
    }

    if (engine->session_task != NULL) {
        xTaskAbortDelay(engine->session_task);
        if (xSemaphoreTake(
                engine->session_stopped,
                pdMS_TO_TICKS(engine->config.operation_timeout_ms)) !=
            pdTRUE) {
            session_task_stopped = false;
            if (cleanup_error == ESP_OK) {
                cleanup_error = ESP_ERR_TIMEOUT;
            }
        }
    }

    /*
     * No object owned by the session may be destroyed while either the HTTP
     * task or the PCM/decoder task is still alive. Leave the handles intact
     * so a later cleanup attempt can finish safely.
     */
    if (!transport_stopped || !session_task_stopped) {
        return cleanup_error != ESP_OK ? cleanup_error : ESP_ERR_TIMEOUT;
    }

    if (engine->transport != NULL) {
        const esp_err_t err = stream_transport_destroy(engine->transport);
        if (err != ESP_OK && cleanup_error == ESP_OK) {
            cleanup_error = err;
        }
        if (err == ESP_OK) {
            engine->transport = NULL;
        }
    }
    if (engine->decoder != NULL) {
        const esp_err_t err = audio_decoder_destroy(engine->decoder);
        if (err != ESP_OK && cleanup_error == ESP_OK) {
            cleanup_error = err;
        }
        if (err == ESP_OK) {
            engine->decoder = NULL;
        }
    }
    if (engine->output != NULL) {
        const esp_err_t err = audio_output_i2s_destroy(engine->output);
        if (err != ESP_OK && cleanup_error == ESP_OK) {
            cleanup_error = err;
        }
        if (err == ESP_OK) {
            engine->output = NULL;
        }
    }

    if (engine->transport == NULL &&
        engine->decoder == NULL &&
        engine->output == NULL) {
        free_session_buffers(engine);
        engine->active_generation = 0U;
        engine->active_request_id = 0U;
        engine->diagnostics_session_started_at_us = 0U;
    }
    if (xSemaphoreTake(engine->state_mutex, pdMS_TO_TICKS(100)) ==
        pdTRUE) {
        engine->snapshot.format_valid = false;
        memset(&engine->snapshot.format, 0, sizeof(engine->snapshot.format));
        xSemaphoreGive(engine->state_mutex);
    }
    engine->session_failure_requested = false;
    engine->session_failure_error = ESP_OK;
    engine->stop_requested = false;
    engine->session_context.engine = NULL;
    engine->session_context.request_id = 0U;
    log_memory_snapshot(
        engine,
        requested_error == ESP_OK
            ? "standby_after_cleanup"
            : "error_after_cleanup");

    if (cleanup_error != ESP_OK) {
        return cleanup_error;
    }
    return requested_error;
}

static esp_err_t session_start(
    audio_engine_t *engine,
    uint32_t generation,
    uint64_t request_id,
    const char *stream_url)
{
    stream_transport_config_t transport_config;
    stream_transport_config_default(&transport_config);
    transport_config.url = stream_url;
    transport_config.audio_sink = transport_audio_sink;
    transport_config.metadata_sink = transport_metadata_sink;
    transport_config.event_sink = transport_event_sink;
    engine->session_context.engine = engine;
    engine->session_context.generation = generation;
    engine->session_context.request_id = request_id;
    transport_config.sink_context = &engine->session_context;
    esp_err_t err = stream_transport_create(
        &engine->transport,
        &transport_config);
    if (err != ESP_OK) {
        return err;
    }
    err = stream_transport_initialize(engine->transport);
    if (err != ESP_OK) {
        return err;
    }

    engine->active_generation = generation;
    engine->active_request_id = request_id;
    engine->diagnostics_session_started_at_us =
        (uint64_t)esp_timer_get_time();
    engine->decode_pending_size = 0U;
    engine->session_failure_requested = false;
    engine->session_failure_error = ESP_OK;
    engine->stop_requested = false;
    engine->session_accepting = true;
    engine->session_running = true;
    if (xSemaphoreTake(engine->state_mutex, pdMS_TO_TICKS(100)) ==
        pdTRUE) {
        engine->snapshot.format_valid = false;
        memset(&engine->snapshot.format, 0, sizeof(engine->snapshot.format));
        engine->snapshot.decoded_pcm_bytes = 0U;
        engine->snapshot.decoder_errors = 0U;
        engine->snapshot.encoded_buffer_used_bytes = 0U;
        engine->snapshot.encoded_buffer_high_water_bytes = 0U;
        engine->snapshot.decode_pending_bytes = 0U;
        engine->snapshot.decode_pending_high_water_bytes = 0U;
        engine->snapshot.encoded_bytes_received = 0U;
        engine->snapshot.encoded_bytes_to_decoder = 0U;
        engine->snapshot.encoded_bytes_accepted = 0U;
        engine->snapshot.decoder_process_calls = 0U;
        engine->snapshot.decoder_process_time_us = 0U;
        engine->snapshot.decoder_max_process_time_us = 0U;
        engine->snapshot.decoder_slow_calls = 0U;
        memset(
            &engine->snapshot.decoder_diagnostics,
            0,
            sizeof(engine->snapshot.decoder_diagnostics));
        xSemaphoreGive(engine->state_mutex);
    }
    xSemaphoreTake(engine->session_stopped, 0);

    if (xTaskCreatePinnedToCore(
            session_task,
            "audio_session",
            engine->config.task_stack_size,
            engine,
            engine->config.task_priority,
            &engine->session_task,
            0) != pdPASS) {
        engine->session_running = false;
        engine->session_accepting = false;
        return ESP_ERR_NO_MEM;
    }
    err = stream_transport_connect(engine->transport);
    if (err != ESP_OK) {
        engine->session_running = false;
        engine->session_accepting = false;
        return err;
    }
    return ESP_OK;
}

static const char *audio_engine_state_name(audio_engine_state_t state)
{
    switch (state) {
    case AUDIO_ENGINE_STATE_CONNECTING:
        return "connecting";
    case AUDIO_ENGINE_STATE_BUFFERING:
        return "buffering";
    case AUDIO_ENGINE_STATE_PLAYING:
        return "playing";
    case AUDIO_ENGINE_STATE_STOPPING:
        return "stopping";
    case AUDIO_ENGINE_STATE_ERROR:
        return "error";
    case AUDIO_ENGINE_STATE_IDLE:
    default:
        return "idle";
    }
}

static const char *stream_transport_state_name(
    stream_transport_state_t state)
{
    switch (state) {
    case STREAM_TRANSPORT_STATE_CONNECTING:
        return "connecting";
    case STREAM_TRANSPORT_STATE_STREAMING:
        return "streaming";
    case STREAM_TRANSPORT_STATE_STOPPING:
        return "stopping";
    case STREAM_TRANSPORT_STATE_ERROR:
        return "error";
    case STREAM_TRANSPORT_STATE_IDLE:
    default:
        return "idle";
    }
}

static const char *audio_output_state_name(
    audio_output_i2s_state_t state)
{
    switch (state) {
    case AUDIO_OUTPUT_I2S_STATE_INITIALIZING:
        return "initializing";
    case AUDIO_OUTPUT_I2S_STATE_READY:
        return "ready";
    case AUDIO_OUTPUT_I2S_STATE_RUNNING:
        return "running";
    case AUDIO_OUTPUT_I2S_STATE_STOPPED:
        return "stopped";
    case AUDIO_OUTPUT_I2S_STATE_ERROR:
        return "error";
    case AUDIO_OUTPUT_I2S_STATE_UNINITIALIZED:
    default:
        return "uninitialized";
    }
}

static void log_diagnostics_snapshot(
    const audio_engine_snapshot_t *snapshot,
    uint64_t now_us,
    uint64_t session_started_at_us,
    const char *reason)
{
    const uint64_t elapsed_ms =
        session_started_at_us > 0U && now_us >= session_started_at_us
            ? (now_us - session_started_at_us) / 1000U
            : 0U;
    const audio_decoder_diagnostics_t *decoder =
        &snapshot->decoder_diagnostics;
    const audio_output_i2s_snapshot_t *output = &snapshot->output;
    const stream_transport_snapshot_t *transport = &snapshot->transport;
    const uint64_t body_idle_us =
        transport->last_body_activity_at_us > 0U &&
                now_us > transport->last_body_activity_at_us
            ? now_us - transport->last_body_activity_at_us
            : 0U;

    ESP_LOGI(
        TAG,
        "AUDIO_DIAG session=%" PRIu32 " request=%" PRIu64
        " elapsed_ms=%" PRIu64 " reason=%s state=%s "
        "format_rate=%" PRIu32 " format_channels=%u format_bits=%u "
        "format_bitrate=%" PRIu32 " encoded_rx=%" PRIu64
        " encoded_to_decoder=%" PRIu64 " encoded_accepted=%" PRIu64
        " pending=%zu pending_high=%zu decode_calls=%" PRIu64
        " decode_time_us=%" PRIu64 " decode_max_us=%" PRIu64
        " decode_slow=%" PRIu64 " transport_state=%s "
        "transport_bytes=%" PRIu64 " read_calls=%" PRIu64
        " read_bytes=%" PRIu64 " read_zero=%" PRIu64
        " read_eagain=%" PRIu64 " read_last_us=%" PRIu64
        " read_max_us=%" PRIu64 " body_last_us=%" PRIu64
        " body_max_us=%" PRIu64 " body_gap_max_us=%" PRIu64
        " body_idle_us=%" PRIu64,
        snapshot->session_generation,
        snapshot->request_id,
        elapsed_ms,
        reason,
        audio_engine_state_name(snapshot->state),
        snapshot->format_valid ? snapshot->format.sample_rate_hz : 0U,
        snapshot->format_valid ? (unsigned)snapshot->format.channels : 0U,
        snapshot->format_valid
            ? (unsigned)snapshot->format.bits_per_sample
            : 0U,
        snapshot->format_valid ? snapshot->format.bitrate_bps : 0U,
        snapshot->encoded_bytes_received,
        snapshot->encoded_bytes_to_decoder,
        snapshot->encoded_bytes_accepted,
        snapshot->decode_pending_bytes,
        snapshot->decode_pending_high_water_bytes,
        snapshot->decoder_process_calls,
        snapshot->decoder_process_time_us,
        snapshot->decoder_max_process_time_us,
        snapshot->decoder_slow_calls,
        stream_transport_state_name(transport->state),
        transport->bytes_received,
        transport->read_calls,
        transport->read_bytes,
        transport->read_zero_count,
        transport->read_eagain_count,
        transport->last_read_duration_us,
        transport->max_read_duration_us,
        transport->last_body_process_duration_us,
        transport->max_body_process_duration_us,
        transport->max_body_activity_gap_us,
        body_idle_us);

    ESP_LOGI(
        TAG,
        "DECODER_DIAG session=%" PRIu32 " request=%" PRIu64
        " elapsed_ms=%" PRIu64 " reason=%s input=%zu/%zu"
        " input_max=%" PRIu64 " received=%zu accepted=%zu"
        " process_bytes=%zu raw_consumed=%" PRIu32
        " decoded=%" PRIu32 " needed=%" PRIu32
        " data_lack=%" PRIu64 " lack_streak=%" PRIu64
        " lack_duration_us=%" PRIu64 " no_progress=%" PRIu64
        " adts_candidates=%" PRIu64 " adts_rejected=%" PRIu64
        " invalid_resync=%" PRIu64 " invalid_no_reduction=%" PRIu64
        " invalid_overflow=%" PRIu64 " invalid_growth=%" PRIu64
        " invalid_capacity=%" PRIu64 " invalid_needed_zero=%" PRIu64
        " library_max_us=%" PRIu64 " library_error=%" PRId32,
        snapshot->session_generation,
        snapshot->request_id,
        elapsed_ms,
        reason,
        decoder->input_size,
        decoder->input_capacity,
        decoder->max_input_size,
        decoder->last_received_bytes,
        decoder->last_accepted_bytes,
        decoder->last_process_bytes,
        decoder->last_raw_consumed,
        decoder->last_decoded_size,
        decoder->last_needed_size,
        decoder->data_lack_count,
        decoder->data_lack_streak,
        decoder->data_lack_streak_duration_us,
        decoder->no_progress_count,
        decoder->adts_candidate_count,
        decoder->adts_rejected_count,
        decoder->invalid_size_resync_failure_count,
        decoder->invalid_size_resync_no_reduction_count,
        decoder->invalid_size_input_overflow_count,
        decoder->invalid_size_growth_count,
        decoder->invalid_size_capacity_count,
        decoder->invalid_size_needed_size_zero_count,
        decoder->largest_process_time_us,
        decoder->last_library_error);

    ESP_LOGI(
        TAG,
        "PCM_DIAG session=%" PRIu32 " request=%" PRIu64
        " elapsed_ms=%" PRIu64 " reason=%s rate=%" PRIu32
        " state=%s dma_desc=%" PRIu32 " dma_frames=%" PRIu32
        " underflows=%" PRIu64 " empty_reads=%" PRIu64
        " silence=%" PRIu64 " partial=%" PRIu64
        " used=%zu/%zu min=%zu max=%zu avg=%zu"
        " produced=%" PRIu64 " written=%" PRIu64
        " max_gap_us=%" PRIu64 " max_write_interval_us=%" PRIu64
        " write_failures=%" PRIu64 " write_timeouts=%" PRIu64,
        snapshot->session_generation,
        snapshot->request_id,
        elapsed_ms,
        reason,
        output->sample_rate_hz,
        audio_output_state_name(output->state),
        output->dma_desc_num,
        output->dma_frame_num,
        output->pcm_underflows,
        output->pcm_empty_reads,
        output->pcm_silence_blocks,
        output->pcm_partial_blocks,
        output->pcm_buffer_used_bytes,
        output->pcm_buffer_bytes,
        output->pcm_buffer_min_used_bytes,
        output->pcm_buffer_max_used_bytes,
        output->pcm_buffer_average_used_bytes,
        output->pcm_bytes_produced,
        output->pcm_bytes_written,
        output->pcm_max_gap_us,
        output->pcm_max_write_interval_us,
        output->write_failures,
        output->write_timeouts);

    ESP_LOGI(
        TAG,
        "I2S_DIAG session=%" PRIu32 " request=%" PRIu64
        " elapsed_ms=%" PRIu64 " reason=%s component_rate=%" PRIu32
        " driver_valid=%s enabled=%s driver_rate=%" PRIu32
        " bclk=%" PRIu32 " mclk=%" PRIu32 " sclk=%" PRIu32
        " mclk_multiple=%" PRIu32 " bclk_div=%" PRIu32
        " slot_bits=%" PRIu32 " slot_mode=%" PRIu32
        " runtime_ms=%" PRIu32,
        snapshot->session_generation,
        snapshot->request_id,
        elapsed_ms,
        reason,
        output->sample_rate_hz,
        output->driver_clock_valid ? "true" : "false",
        output->driver_is_enabled ? "true" : "false",
        output->driver_sample_rate_hz,
        output->driver_bclk_hz,
        output->driver_mclk_hz,
        output->driver_sclk_hz,
        output->driver_mclk_multiple,
        output->driver_bclk_div,
        output->driver_slot_bit_width,
        output->driver_slot_mode,
        output->runtime_ms);
}

static bool capture_diagnostics_snapshot(
    audio_engine_t *engine,
    const char *reason)
{
    audio_engine_snapshot_t snapshot;
    if (audio_engine_get_snapshot(engine, &snapshot) != ESP_OK ||
        !snapshot.session_active ||
        snapshot.session_generation == 0U ||
        snapshot.session_generation != engine->active_generation) {
        return false;
    }

    log_diagnostics_snapshot(
        &snapshot,
        (uint64_t)esp_timer_get_time(),
        engine->diagnostics_session_started_at_us,
        reason);
    return true;
}

static void maybe_publish_periodic_diagnostics(
    audio_engine_t *engine,
    uint64_t *next_diagnostics_at_us)
{
    audio_engine_snapshot_t snapshot;
    if (audio_engine_get_snapshot(engine, &snapshot) != ESP_OK) {
        return;
    }
    if (!snapshot.session_active ||
        snapshot.session_generation == 0U ||
        snapshot.session_generation != engine->active_generation) {
        *next_diagnostics_at_us = 0U;
        return;
    }

    const uint64_t now_us = (uint64_t)esp_timer_get_time();
    if (*next_diagnostics_at_us != 0U &&
        now_us < *next_diagnostics_at_us) {
        return;
    }
    log_diagnostics_snapshot(
        &snapshot,
        now_us,
        engine->diagnostics_session_started_at_us,
        "periodic");
    *next_diagnostics_at_us =
        now_us + AUDIO_ENGINE_DIAGNOSTICS_INTERVAL_US;
}

static void control_task(void *context)
{
    audio_engine_t *engine = (audio_engine_t *)context;
    audio_engine_command_t command;
    uint64_t next_diagnostics_at_us = 0U;

    while (engine->control_running) {
        if (xQueueReceive(
                engine->command_queue,
                &command,
                pdMS_TO_TICKS(100)) != pdPASS) {
            /*
             * A session failure must not be lost if a burst of commands
             * temporarily fills the queue. The flag is set before the
             * producer attempts to enqueue the notification.
             */
            if (!engine->session_failure_requested ||
                engine->active_generation == 0U) {
                maybe_publish_periodic_diagnostics(
                    engine,
                    &next_diagnostics_at_us);
                continue;
            }
            command = (audio_engine_command_t) {
                .type = AUDIO_ENGINE_COMMAND_SESSION_FAILURE,
                .error = engine->session_failure_error,
                .generation = engine->active_generation,
                .request_id = engine->active_request_id,
            };
        }

        if (command.type == AUDIO_ENGINE_COMMAND_SHUTDOWN) {
            bool shutdown_diagnostics_published = false;
            for (;;) {
                engine->session_accepting = false;
                if (!shutdown_diagnostics_published) {
                    shutdown_diagnostics_published =
                        capture_diagnostics_snapshot(engine, "shutdown");
                }
                xSemaphoreTake(engine->lifecycle_mutex, portMAX_DELAY);
                const esp_err_t cleanup_err =
                    session_cleanup(engine, ESP_OK);
                const bool cleanup_complete =
                    !session_resources_present(engine);
                xSemaphoreGive(engine->lifecycle_mutex);
                if (cleanup_complete) {
                    break;
                }
                ESP_LOGE(
                    TAG,
                    "shutdown cleanup incomplete: %s; retrying",
                    esp_err_to_name(cleanup_err));
                vTaskDelay(pdMS_TO_TICKS(100));
            }
            break;
        }

        if (command.type == AUDIO_ENGINE_COMMAND_START &&
            command.generation != engine->requested_generation) {
            ESP_LOGW(
                TAG,
                "ignoring stale command type=%d generation=%" PRIu32
                " requested=%" PRIu32 " active=%" PRIu32,
                (int)command.type,
                command.generation,
                engine->requested_generation,
                engine->active_generation);
            continue;
        }

        if (command.type == AUDIO_ENGINE_COMMAND_START) {
            engine->start_requested = false;
            if (session_resources_present(engine)) {
                engine->session_accepting = false;
                (void)capture_diagnostics_snapshot(engine, "stop");
            }
            xSemaphoreTake(engine->lifecycle_mutex, portMAX_DELAY);
            if (session_resources_present(engine)) {
                const uint32_t old_generation = engine->active_generation;
                engine->session_accepting = false;
                set_state(
                    engine,
                    AUDIO_ENGINE_STATE_STOPPING,
                    ESP_OK,
                    command.request_id,
                    old_generation);
                const esp_err_t cleanup_err =
                    session_cleanup(engine, ESP_OK);
                if (cleanup_err != ESP_OK ||
                    session_resources_present(engine)) {
                    xSemaphoreGive(engine->lifecycle_mutex);
                    set_state(
                        engine,
                        AUDIO_ENGINE_STATE_ERROR,
                        cleanup_err != ESP_OK
                            ? cleanup_err
                            : ESP_ERR_INVALID_STATE,
                        command.request_id,
                        0U);
                    continue;
                }
            }
            const esp_err_t err = session_start(
                engine,
                command.generation,
                command.request_id,
                command.stream_url);
            if (err != ESP_OK) {
                (void)session_cleanup(engine, err);
            }
            xSemaphoreGive(engine->lifecycle_mutex);
            if (err != ESP_OK) {
                set_state(
                    engine,
                    AUDIO_ENGINE_STATE_ERROR,
                    err,
                    command.request_id,
                    0U);
            } else {
                set_state(
                    engine,
                    AUDIO_ENGINE_STATE_CONNECTING,
                    ESP_OK,
                    command.request_id,
                    command.generation);
            }
            continue;
        }

        if (command.type == AUDIO_ENGINE_COMMAND_STOP) {
            const uint32_t old_generation = engine->active_generation;
            (void)capture_diagnostics_snapshot(engine, "stop");
            xSemaphoreTake(engine->lifecycle_mutex, portMAX_DELAY);
            engine->session_accepting = false;
            set_state(
                engine,
                AUDIO_ENGINE_STATE_STOPPING,
                ESP_OK,
                command.request_id,
                old_generation);
            const esp_err_t err = session_cleanup(engine, ESP_OK);
            xSemaphoreGive(engine->lifecycle_mutex);
            if (err == ESP_OK) {
                set_state(
                    engine,
                    AUDIO_ENGINE_STATE_IDLE,
                    ESP_OK,
                    command.request_id,
                    0U);
                log_memory_snapshot(engine, "standby_after_stop");
            } else {
                set_state(
                    engine,
                    AUDIO_ENGINE_STATE_ERROR,
                    err,
                    command.request_id,
                    0U);
            }
            continue;
        }

        if (command.type == AUDIO_ENGINE_COMMAND_SESSION_FAILURE) {
            if (command.generation != engine->active_generation ||
                command.request_id != engine->active_request_id) {
                continue;
            }
            const esp_err_t requested_error =
                command.error != ESP_OK
                    ? command.error
                    : engine->session_failure_error;
            const uint64_t request_id = engine->active_request_id;
            const uint32_t generation = engine->active_generation;
            set_state(
                engine,
                AUDIO_ENGINE_STATE_STOPPING,
                ESP_OK,
                request_id,
                generation);
            (void)capture_diagnostics_snapshot(engine, "error");
            xSemaphoreTake(engine->lifecycle_mutex, portMAX_DELAY);
            const esp_err_t cleanup_err = session_cleanup(engine, ESP_OK);
            xSemaphoreGive(engine->lifecycle_mutex);
            set_state(
                engine,
                AUDIO_ENGINE_STATE_ERROR,
                cleanup_err != ESP_OK ? cleanup_err : requested_error,
                request_id,
                generation);
        }
    }

    engine->control_running = false;
    engine->control_task = NULL;
    xSemaphoreGive(engine->control_stopped);
    vTaskDelete(NULL);
}

void audio_engine_config_default(audio_engine_config_t *config)
{
    if (config == NULL) {
        return;
    }
    memset(config, 0, sizeof(*config));
    config->encoded_buffer_bytes =
        AUDIO_ENGINE_DEFAULT_ENCODED_BUFFER_BYTES;
    config->decode_chunk_bytes = AUDIO_ENGINE_DEFAULT_DECODE_CHUNK_BYTES;
    config->pcm_conversion_buffer_bytes =
        AUDIO_ENGINE_DEFAULT_PCM_CONVERSION_BYTES;
    config->pcm_start_threshold_bytes =
        AUDIO_ENGINE_DEFAULT_PCM_START_THRESHOLD_BYTES;
    config->task_stack_size = AUDIO_ENGINE_DEFAULT_TASK_STACK_SIZE;
    config->task_priority = AUDIO_ENGINE_DEFAULT_TASK_PRIORITY;
    config->operation_timeout_ms =
        AUDIO_ENGINE_DEFAULT_OPERATION_TIMEOUT_MS;
    audio_output_i2s_config_default(&config->output_config);
    config->output_config.mode = AUDIO_OUTPUT_I2S_MODE_EXTERNAL_PCM;
    /*
     * The normal streaming path also keeps TLS, decoder and stream state
     * alive when I2S is initialized. The normal path reserves the DMA-owned
     * PCM work buffer before the decoder is opened; this avoids depending on
     * the post-decoder largest-block value. The normal path uses 128 I2S
     * frames (1024 bytes stereo S32) to provide enough scheduling margin for
     * continuous playback. The mbedTLS allocations live in PSRAM, while
     * this DMA buffer remains in internal memory.
     */
    config->output_config.dma_desc_num = 4U;
    config->output_config.dma_frame_num = 128U;
    config->output_config.external_pcm_buffer_bytes = 524288U;
}

esp_err_t audio_engine_create(
    audio_engine_t **engine,
    const audio_engine_config_t *config,
    audio_engine_event_sink_t event_sink,
    void *event_context,
    audio_engine_metadata_sink_t metadata_sink,
    void *metadata_context,
    audio_engine_bitrate_sink_t bitrate_sink,
    void *bitrate_context)
{
    ESP_RETURN_ON_FALSE(
        engine != NULL && config != NULL && config->stream_url != NULL &&
            strlen(config->stream_url) < STREAM_TRANSPORT_URL_MAX_LEN,
        ESP_ERR_INVALID_ARG,
        TAG,
        "invalid engine arguments");
    ESP_RETURN_ON_FALSE(
        config->encoded_buffer_bytes > 0U &&
            config->decode_chunk_bytes > 0U &&
            config->pcm_conversion_buffer_bytes > 0U &&
            config->pcm_start_threshold_bytes > 0U &&
            config->task_stack_size > 0U &&
            config->operation_timeout_ms > 0U,
        ESP_ERR_INVALID_ARG,
        TAG,
        "invalid engine configuration");

    audio_engine_t *created = calloc(1, sizeof(*created));
    ESP_RETURN_ON_FALSE(
        created != NULL,
        ESP_ERR_NO_MEM,
        TAG,
        "engine allocation failed");
    created->config = *config;
    created->event_sink = event_sink;
    created->event_context = event_context;
    created->metadata_sink = metadata_sink;
    created->metadata_context = metadata_context;
    created->bitrate_sink = bitrate_sink;
    created->bitrate_context = bitrate_context;
    created->state_mutex = xSemaphoreCreateMutex();
    created->lifecycle_mutex = xSemaphoreCreateMutex();
    created->session_stopped = xSemaphoreCreateBinary();
    created->control_stopped = xSemaphoreCreateBinary();
    created->command_queue = xQueueCreate(
        AUDIO_ENGINE_COMMAND_QUEUE_LENGTH,
        sizeof(audio_engine_command_t));
    if (created->state_mutex == NULL ||
        created->lifecycle_mutex == NULL ||
        created->session_stopped == NULL ||
        created->control_stopped == NULL ||
        created->command_queue == NULL) {
        if (created->state_mutex != NULL) {
            vSemaphoreDelete(created->state_mutex);
        }
        if (created->lifecycle_mutex != NULL) {
            vSemaphoreDelete(created->lifecycle_mutex);
        }
        if (created->session_stopped != NULL) {
            vSemaphoreDelete(created->session_stopped);
        }
        if (created->control_stopped != NULL) {
            vSemaphoreDelete(created->control_stopped);
        }
        if (created->command_queue != NULL) {
            vQueueDelete(created->command_queue);
        }
        free(created);
        return ESP_ERR_NO_MEM;
    }

    created->snapshot.state = AUDIO_ENGINE_STATE_IDLE;
    created->snapshot.volume_percent = 100U;
    created->snapshot.last_error = ESP_OK;
    *engine = created;
    return ESP_OK;
}

esp_err_t audio_engine_initialize(audio_engine_t *engine)
{
    ESP_RETURN_ON_FALSE(
        engine != NULL,
        ESP_ERR_INVALID_ARG,
        TAG,
        "engine is null");
    ESP_RETURN_ON_FALSE(
        !engine->initialized,
        ESP_ERR_INVALID_STATE,
        TAG,
        "engine is already initialized");

    engine->control_running = true;
    if (xTaskCreate(
            control_task,
            "audio_control",
            engine->config.task_stack_size,
            engine,
            engine->config.task_priority,
            &engine->control_task) != pdPASS) {
        engine->control_running = false;
        return ESP_ERR_NO_MEM;
    }
    engine->initialized = true;
    log_memory_snapshot(engine, "standby_initial");
    audio_engine_snapshot_t snapshot = {0};
    if (xSemaphoreTake(engine->state_mutex, pdMS_TO_TICKS(100)) ==
        pdTRUE) {
        snapshot = engine->snapshot;
        xSemaphoreGive(engine->state_mutex);
    }
    publish_event(
        engine,
        AUDIO_ENGINE_STATE_IDLE,
        ESP_OK,
        &snapshot,
        0U,
        0U);
    return ESP_OK;
}

esp_err_t audio_engine_start(audio_engine_t *engine)
{
    if (engine == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    return audio_engine_play(
        engine,
        engine->config.stream_url,
        0U);
}

esp_err_t audio_engine_play(
    audio_engine_t *engine,
    const char *stream_url,
    uint64_t request_id)
{
    ESP_RETURN_ON_FALSE(
        engine != NULL && engine->initialized && stream_url != NULL &&
            strlen(stream_url) < STREAM_TRANSPORT_URL_MAX_LEN,
        ESP_ERR_INVALID_STATE,
        TAG,
        "engine is not initialized or URL is invalid");

    if (xSemaphoreTake(engine->lifecycle_mutex, pdMS_TO_TICKS(100)) !=
        pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }
    ++engine->requested_generation;
    if (engine->requested_generation == 0U) {
        engine->requested_generation = 1U;
    }
    const uint32_t generation = engine->requested_generation;
    engine->start_requested = true;
    if (xSemaphoreTake(engine->state_mutex, pdMS_TO_TICKS(100)) ==
        pdTRUE) {
        engine->snapshot.format_valid = false;
        memset(&engine->snapshot.format, 0, sizeof(engine->snapshot.format));
        xSemaphoreGive(engine->state_mutex);
    }
    xSemaphoreGive(engine->lifecycle_mutex);
    const esp_err_t err = enqueue_command(
        engine,
        AUDIO_ENGINE_COMMAND_START,
        ESP_OK,
        generation,
        request_id,
        stream_url);
    if (err != ESP_OK) {
        engine->start_requested = false;
    }
    return err;
}

esp_err_t audio_engine_stop(audio_engine_t *engine)
{
    return audio_engine_stop_request(engine, 0U);
}

esp_err_t audio_engine_stop_request(
    audio_engine_t *engine,
    uint64_t request_id)
{
    ESP_RETURN_ON_FALSE(
        engine != NULL && engine->initialized,
        ESP_ERR_INVALID_STATE,
        TAG,
        "engine is not initialized");

    if (xSemaphoreTake(engine->lifecycle_mutex, pdMS_TO_TICKS(100)) !=
        pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }
    const uint32_t generation = engine->active_generation != 0U
        ? engine->active_generation
        : engine->requested_generation;
    engine->session_accepting = false;
    engine->stop_requested = true;
    xSemaphoreGive(engine->lifecycle_mutex);
    const esp_err_t err = enqueue_command(
        engine,
        AUDIO_ENGINE_COMMAND_STOP,
        ESP_OK,
        generation,
        request_id,
        NULL);
    if (err != ESP_OK) {
        engine->session_accepting = true;
        engine->stop_requested = false;
    }
    return err;
}

esp_err_t audio_engine_set_volume(
    audio_engine_t *engine,
    uint8_t volume_percent)
{
    ESP_RETURN_ON_FALSE(
        engine != NULL && engine->initialized &&
            volume_percent <= 100U,
        ESP_ERR_INVALID_ARG,
        TAG,
        "invalid volume");

    xSemaphoreTake(engine->lifecycle_mutex, portMAX_DELAY);
    if (xSemaphoreTake(engine->state_mutex, pdMS_TO_TICKS(100)) !=
        pdTRUE) {
        xSemaphoreGive(engine->lifecycle_mutex);
        return ESP_ERR_TIMEOUT;
    }
    engine->snapshot.volume_percent = volume_percent;
    xSemaphoreGive(engine->state_mutex);

    audio_output_i2s_t *output = engine->output;
    esp_err_t output_error = ESP_OK;
    if (output != NULL) {
        output_error = audio_output_i2s_set_volume(output, volume_percent);
    }
    xSemaphoreGive(engine->lifecycle_mutex);
    return output_error;
}

esp_err_t audio_engine_get_snapshot(
    audio_engine_t *engine,
    audio_engine_snapshot_t *snapshot)
{
    ESP_RETURN_ON_FALSE(
        engine != NULL && snapshot != NULL,
        ESP_ERR_INVALID_ARG,
        TAG,
        "invalid snapshot arguments");

    if (xSemaphoreTake(engine->lifecycle_mutex, pdMS_TO_TICKS(100)) !=
        pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }
    if (xSemaphoreTake(engine->state_mutex, pdMS_TO_TICKS(100)) !=
        pdTRUE) {
        xSemaphoreGive(engine->lifecycle_mutex);
        return ESP_ERR_TIMEOUT;
    }
    *snapshot = engine->snapshot;
    snapshot->session_active = session_resources_present(engine);
    xSemaphoreGive(engine->state_mutex);

    memset(&snapshot->transport, 0, sizeof(snapshot->transport));
    memset(&snapshot->output, 0, sizeof(snapshot->output));
    if (engine->transport != NULL) {
        (void)stream_transport_get_snapshot(
            engine->transport,
            &snapshot->transport);
    }
    if (engine->output != NULL) {
        (void)audio_output_i2s_get_snapshot(
            engine->output,
            &snapshot->output);
    }
    xSemaphoreGive(engine->lifecycle_mutex);
    return ESP_OK;
}

esp_err_t audio_engine_destroy(audio_engine_t *engine)
{
    ESP_RETURN_ON_FALSE(
        engine != NULL,
        ESP_ERR_INVALID_ARG,
        TAG,
        "engine is null");
    if (engine->initialized && engine->control_task != NULL) {
        if (enqueue_command(
                engine,
                AUDIO_ENGINE_COMMAND_SHUTDOWN,
                ESP_OK,
                0U,
                0U,
                NULL) != ESP_OK) {
            return ESP_ERR_TIMEOUT;
        }
        if (xSemaphoreTake(
                engine->control_stopped,
                pdMS_TO_TICKS(
                    engine->config.operation_timeout_ms + 10000U)) !=
            pdTRUE) {
            return ESP_ERR_TIMEOUT;
        }
    }

    if (session_resources_present(engine)) {
        return ESP_ERR_INVALID_STATE;
    }

    if (engine->command_queue != NULL) {
        vQueueDelete(engine->command_queue);
    }
    vSemaphoreDelete(engine->state_mutex);
    vSemaphoreDelete(engine->lifecycle_mutex);
    vSemaphoreDelete(engine->session_stopped);
    vSemaphoreDelete(engine->control_stopped);
    free(engine);
    return ESP_OK;
}
