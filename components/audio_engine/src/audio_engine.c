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

static bool decoder_formats_equal(
    const audio_decoder_format_t *left,
    const audio_decoder_format_t *right)
{
    return left->codec == right->codec &&
           left->sample_rate_hz == right->sample_rate_hz &&
           left->channels == right->channels &&
           left->bits_per_sample == right->bits_per_sample &&
           left->sample_format == right->sample_format &&
           left->bitrate_bps == right->bitrate_bps;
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

static esp_err_t decoder_pcm_sink(
    const uint8_t *pcm,
    size_t bytes,
    const audio_decoder_format_t *format,
    void *context)
{
    audio_engine_t *engine = (audio_engine_t *)context;
    if (engine == NULL || pcm == NULL || format == NULL ||
        engine->output == NULL ||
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

    bool format_changed = false;
    audio_engine_snapshot_t format_event_snapshot = {0};
    if (xSemaphoreTake(engine->state_mutex, pdMS_TO_TICKS(100)) ==
        pdTRUE) {
        format_changed =
            !engine->snapshot.format_valid ||
            !decoder_formats_equal(&engine->snapshot.format, format);
        engine->snapshot.format = *format;
        engine->snapshot.format_valid = true;
        engine->snapshot.decoded_pcm_bytes += bytes;
        if (format_changed) {
            format_event_snapshot = engine->snapshot;
        }
        xSemaphoreGive(engine->state_mutex);
    }
    if (format_changed) {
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
            engine->active_request_id,
            engine->active_generation);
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
            continue;
        }

        if (engine->decode_pending_size >
                engine->decode_pending_capacity ||
            received >
                engine->decode_pending_capacity -
                    engine->decode_pending_size) {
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

        while (engine->decode_pending_size > 0U &&
               engine->session_running &&
               engine->session_accepting) {
            size_t accepted = 0U;
            const esp_err_t decode_err = audio_decoder_process(
                engine->decoder,
                engine->decode_pending,
                engine->decode_pending_size,
                decoder_pcm_sink,
                engine,
                &accepted);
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
                if (accepted == 0U &&
                    engine->decode_pending_size ==
                        engine->decode_pending_capacity) {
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
                break;
            }
            if (decode_err != ESP_OK) {
                ESP_LOGE(
                    TAG,
                    "decoder process failed: error=%s(0x%08" PRIx32
                    ") accepted=%zu pending=%zu",
                    esp_err_to_name(decode_err),
                    (uint32_t)decode_err,
                    accepted,
                    engine->decode_pending_size);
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

static void control_task(void *context)
{
    audio_engine_t *engine = (audio_engine_t *)context;
    audio_engine_command_t command;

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
            for (;;) {
                engine->session_accepting = false;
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
    void *metadata_context)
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
