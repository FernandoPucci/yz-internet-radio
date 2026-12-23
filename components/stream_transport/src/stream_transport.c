#include "stream_transport/stream_transport.h"
#include "stream_transport/stream_transport_idle.h"
#include "stream_transport/stream_transport_icy.h"

#include "esp_crt_bundle.h"
#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include <inttypes.h>
#include <limits.h>
#include <errno.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>

static const char *TAG = "stream_transport";

#define STREAM_TRANSPORT_INTERNAL_HEAP_CAPS \
    (MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)
#define STREAM_TRANSPORT_DMA_HEAP_CAPS \
    (MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA)
#define STREAM_TRANSPORT_PSRAM_HEAP_CAPS \
    (MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)

#define STREAM_TRANSPORT_DEFAULT_CONNECTION_TIMEOUT_MS 10000U
#define STREAM_TRANSPORT_DEFAULT_READ_TIMEOUT_MS 5000U
#define STREAM_TRANSPORT_DEFAULT_MAX_IDLE_TIME_MS 15000U
#define STREAM_TRANSPORT_DEFAULT_MAX_REDIRECTS 5U
#define STREAM_TRANSPORT_DEFAULT_READ_BUFFER_BYTES 4096U
#define STREAM_TRANSPORT_DEFAULT_TASK_STACK_SIZE 6144U
#define STREAM_TRANSPORT_DEFAULT_TASK_PRIORITY 5U
#define STREAM_TRANSPORT_STATE_LOCK_TIMEOUT_MS 100U
#define STREAM_TRANSPORT_LIFECYCLE_LOCK_TIMEOUT_MS 100U
#define STREAM_TRANSPORT_STOP_MARGIN_MS 1000U
#define STREAM_TRANSPORT_STOP_HEADER_WINDOWS 3U
#define STREAM_TRANSPORT_GENERATION_INVALID 0U
#define STREAM_TRANSPORT_STOP_POLL_TICKS 1U

typedef enum {
    STREAM_TRANSPORT_LIFECYCLE_IDLE = 0,
    STREAM_TRANSPORT_LIFECYCLE_RUNNING,
    STREAM_TRANSPORT_LIFECYCLE_STOP_REQUESTED,
    STREAM_TRANSPORT_LIFECYCLE_CALLBACK,
    STREAM_TRANSPORT_LIFECYCLE_WAITING_COMPLETION,
    STREAM_TRANSPORT_LIFECYCLE_STOP_TIMEOUT,
    STREAM_TRANSPORT_LIFECYCLE_DESTROYING,
} stream_transport_lifecycle_phase_t;

static bool is_media_token_character(unsigned char character)
{
    return (character >= 'a' && character <= 'z') ||
           (character >= 'A' && character <= 'Z') ||
           (character >= '0' && character <= '9') ||
           character == '!' || character == '#' || character == '$' ||
           character == '%' || character == '&' || character == '\'' ||
           character == '*' || character == '+' || character == '-' ||
           character == '.' || character == '^' || character == '_' ||
           character == '`' || character == '|' || character == '~';
}

static esp_err_t validate_content_type(const char *value)
{
    if (value == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    const char *start = value;
    while (*start != '\0' &&
           isspace((unsigned char)*start)) {
        ++start;
    }
    const char *end = value + strlen(value);
    while (end > start &&
           isspace((unsigned char)end[-1])) {
        --end;
    }
    if (start == end) {
        return ESP_ERR_INVALID_RESPONSE;
    }

    const char *media_end = memchr(start, ';', (size_t)(end - start));
    if (media_end == NULL) {
        media_end = end;
    }
    while (media_end > start &&
           isspace((unsigned char)media_end[-1])) {
        --media_end;
    }

    const char *slash = memchr(start, '/', (size_t)(media_end - start));
    if (slash == NULL || slash == start || slash + 1 >= media_end) {
        return ESP_ERR_INVALID_RESPONSE;
    }
    for (const char *character = start; character < media_end; ++character) {
        if (!is_media_token_character((unsigned char)*character) &&
            *character != '/') {
            return ESP_ERR_INVALID_RESPONSE;
        }
    }

    /*
     * A present, well-formed Content-Type is advisory for streams. Reject
     * obvious HTML/API responses, but do not impose a codec allowlist here:
     * the decoder remains authoritative for the actual audio format.
     */
    const size_t media_length = (size_t)(media_end - start);
    if ((media_length >= 5U &&
         strncasecmp(start, "text/", 5U) == 0) ||
        (media_length == strlen("application/json") &&
         strncasecmp(start, "application/json", media_length) == 0) ||
        (media_length == strlen("application/xml") &&
         strncasecmp(start, "application/xml", media_length) == 0)) {
        return ESP_ERR_INVALID_RESPONSE;
    }
    return ESP_OK;
}

static esp_err_t parse_uint32_header(
    const char *value,
    uint32_t *parsed)
{
    if (value == NULL || parsed == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    while (*value != '\0' && isspace((unsigned char)*value)) {
        ++value;
    }
    if (*value == '\0' || *value == '-') {
        return ESP_ERR_INVALID_RESPONSE;
    }

    errno = 0;
    char *end = NULL;
    const unsigned long number = strtoul(value, &end, 10);
    if (errno == ERANGE || end == value || number > UINT32_MAX) {
        return ESP_ERR_INVALID_RESPONSE;
    }
    while (*end != '\0' && isspace((unsigned char)*end)) {
        ++end;
    }
    if (*end != '\0') {
        return ESP_ERR_INVALID_RESPONSE;
    }
    *parsed = (uint32_t)number;
    return ESP_OK;
}

static esp_err_t copy_trimmed_header(
    const char *value,
    char *destination,
    size_t destination_size,
    bool *present)
{
    if (value == NULL || destination == NULL || destination_size == 0U ||
        present == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    const char *start = value;
    while (*start != '\0' && isspace((unsigned char)*start)) {
        ++start;
    }
    const char *end = value + strlen(value);
    while (end > start && isspace((unsigned char)end[-1])) {
        --end;
    }
    size_t length = (size_t)(end - start);
    if (length >= destination_size) {
        length = destination_size - 1U;
    }
    memcpy(destination, start, length);
    destination[length] = '\0';
    *present = length > 0U;
    return ESP_OK;
}

struct stream_transport {
    stream_transport_config_t config;
    char url[STREAM_TRANSPORT_URL_MAX_LEN];
    uint8_t *read_buffer;
    stream_transport_icy_parser_t icy_parser;
    SemaphoreHandle_t lifecycle_mutex;
    SemaphoreHandle_t state_mutex;
    SemaphoreHandle_t callback_mutex;
    SemaphoreHandle_t connection_done;
    SemaphoreHandle_t read_requested;
    TaskHandle_t task;
    esp_http_client_handle_t client;
    atomic_bool running;
    atomic_bool stop_in_progress;
    atomic_uint_least32_t completed_generation;
    stream_transport_lifecycle_phase_t lifecycle_phase;
    uint32_t session_generation;
    uint32_t task_generation;
    uint32_t stop_generation;
    uint32_t stopping_published_generation;
    bool task_created;
    bool initialized;
    bool read_started;
    uint32_t start_attempts;
    stream_transport_snapshot_t snapshot;
};

static esp_err_t publish_event(
    stream_transport_t *transport,
    stream_transport_state_t state,
    esp_err_t error,
    int64_t deadline_us);

#define STREAM_TRANSPORT_NO_DEADLINE (-1LL)

static bool is_transport_task(const stream_transport_t *transport)
{
    /* Every caller holds lifecycle_mutex before reading the task handle. */
    return transport != NULL &&
           transport->task != NULL &&
           xTaskGetCurrentTaskHandle() == transport->task;
}

static bool generation_completed(
    const stream_transport_t *transport,
    uint32_t generation)
{
    return generation != STREAM_TRANSPORT_GENERATION_INVALID &&
           atomic_load_explicit(
               &transport->completed_generation,
               memory_order_acquire) == generation;
}

static bool add_u64_saturated(
    uint64_t left,
    uint64_t right,
    uint64_t *result)
{
    if (result == NULL || UINT64_MAX - left < right) {
        return false;
    }
    *result = left + right;
    return true;
}

static esp_err_t stop_deadline_us(
    const stream_transport_t *transport,
    int64_t start_us,
    int64_t *deadline_us)
{
    if (transport == NULL || deadline_us == NULL || start_us < 0) {
        return ESP_ERR_INVALID_ARG;
    }

    const uint64_t redirect_windows =
        (uint64_t)transport->config.max_redirects + 1U;
    const uint64_t phase_ms =
        (uint64_t)transport->config.connection_timeout_ms *
        STREAM_TRANSPORT_STOP_HEADER_WINDOWS;
    uint64_t wait_ms = 0U;
    if (!add_u64_saturated(0U, phase_ms, &wait_ms) ||
        wait_ms > UINT64_MAX / redirect_windows ||
        !add_u64_saturated(
            wait_ms * redirect_windows,
            transport->config.read_timeout_ms,
            &wait_ms) ||
        !add_u64_saturated(
            wait_ms,
            STREAM_TRANSPORT_STOP_MARGIN_MS +
                STREAM_TRANSPORT_STATE_LOCK_TIMEOUT_MS,
            &wait_ms) ||
        wait_ms > (uint64_t)INT64_MAX / 1000U) {
        return ESP_ERR_INVALID_SIZE;
    }

    const uint64_t deadline_delta_us = wait_ms * 1000U;
    if ((uint64_t)start_us >
        (uint64_t)INT64_MAX - deadline_delta_us) {
        *deadline_us = INT64_MAX;
    } else {
        *deadline_us = start_us + (int64_t)deadline_delta_us;
    }
    return ESP_OK;
}

static esp_err_t wait_for_generation(
    const stream_transport_t *transport,
    uint32_t generation,
    int64_t deadline_us)
{
    for (;;) {
        if (generation_completed(transport, generation)) {
            return ESP_OK;
        }

        const int64_t now_us = esp_timer_get_time();
        if (now_us >= deadline_us) {
            return ESP_ERR_TIMEOUT;
        }

        const int64_t remaining_us = deadline_us - now_us;
        const int64_t poll_us =
            (int64_t)STREAM_TRANSPORT_STOP_POLL_TICKS *
            (int64_t)portTICK_PERIOD_MS * 1000LL;
        vTaskDelay(
            remaining_us < poll_us
                ? STREAM_TRANSPORT_STOP_POLL_TICKS
                : pdMS_TO_TICKS(
                      STREAM_TRANSPORT_STOP_POLL_TICKS *
                      portTICK_PERIOD_MS));
    }
}

static esp_err_t finalize_snapshot_locked(
    stream_transport_t *transport,
    bool transition_to_idle)
{
    if (xSemaphoreTake(
            transport->state_mutex,
            pdMS_TO_TICKS(STREAM_TRANSPORT_STATE_LOCK_TIMEOUT_MS)) ==
        pdFALSE) {
        return ESP_ERR_TIMEOUT;
    }
    if (transition_to_idle &&
        transport->snapshot.state == STREAM_TRANSPORT_STATE_STOPPING) {
        transport->snapshot.state = STREAM_TRANSPORT_STATE_IDLE;
    }
    xSemaphoreGive(transport->state_mutex);
    return ESP_OK;
}

static esp_err_t finish_session_locked(
    stream_transport_t *transport,
    uint32_t generation)
{
    if (!generation_completed(transport, generation)) {
        return ESP_ERR_INVALID_STATE;
    }
    const esp_err_t snapshot_err =
        finalize_snapshot_locked(transport, true);
    if (snapshot_err != ESP_OK) {
        return snapshot_err;
    }
    transport->task = NULL;
    transport->task_created = false;
    transport->stop_generation = STREAM_TRANSPORT_GENERATION_INVALID;
    transport->lifecycle_phase = STREAM_TRANSPORT_LIFECYCLE_IDLE;
    atomic_store_explicit(
        &transport->stop_in_progress,
        false,
        memory_order_release);
    return ESP_OK;
}

static esp_err_t prepare_stop_locked(
    stream_transport_t *transport,
    uint32_t generation,
    bool allow_callback,
    int64_t deadline_us)
{
    if (generation_completed(transport, generation)) {
        const esp_err_t finish_err =
            finish_session_locked(transport, generation);
        if (finish_err != ESP_OK) {
            transport->lifecycle_phase =
                STREAM_TRANSPORT_LIFECYCLE_STOP_TIMEOUT;
            atomic_store_explicit(
                &transport->stop_in_progress,
                false,
                memory_order_release);
        }
        return finish_err;
    }

    if (xSemaphoreTake(
            transport->state_mutex,
            pdMS_TO_TICKS(STREAM_TRANSPORT_STATE_LOCK_TIMEOUT_MS)) !=
        pdTRUE) {
        atomic_store_explicit(
            &transport->stop_in_progress,
            false,
            memory_order_release);
        return ESP_ERR_TIMEOUT;
    }

    atomic_store_explicit(&transport->running, false, memory_order_release);
    const bool terminal_error =
        transport->snapshot.state == STREAM_TRANSPORT_STATE_ERROR;
    if (!terminal_error) {
        transport->snapshot.state = STREAM_TRANSPORT_STATE_STOPPING;
    }
    const bool publish_stopping =
        allow_callback &&
        transport->stopping_published_generation != generation &&
        !terminal_error;
    xSemaphoreGive(transport->state_mutex);

    if (terminal_error) {
        /*
         * ERROR is already the terminal result for this generation. Do not
         * publish STOPPING or allow finish_session_locked() to turn it into
         * IDLE.
         */
        transport->stopping_published_generation = generation;
    }
    if (!publish_stopping) {
        transport->lifecycle_phase =
            STREAM_TRANSPORT_LIFECYCLE_WAITING_COMPLETION;
        return ESP_OK;
    }

    /*
     * The CALLBACK phase is published while lifecycle_mutex is still held.
     * The user callback itself runs only after the mutex is released. This
     * closes the race in which connect(), start(), or a second stop() could
     * observe an intermediate state between STOP_REQUESTED and CALLBACK.
     */
    transport->lifecycle_phase = STREAM_TRANSPORT_LIFECYCLE_CALLBACK;
    xSemaphoreGive(transport->lifecycle_mutex);
    const esp_err_t callback_err = publish_event(
        transport,
        STREAM_TRANSPORT_STATE_STOPPING,
        ESP_OK,
        deadline_us);
    configASSERT(
        xSemaphoreTake(
            transport->lifecycle_mutex,
            portMAX_DELAY) == pdTRUE);

    if (callback_err != ESP_OK) {
        transport->lifecycle_phase =
            STREAM_TRANSPORT_LIFECYCLE_STOP_TIMEOUT;
        atomic_store_explicit(
            &transport->stop_in_progress,
            false,
            memory_order_release);
        return callback_err;
    }
    transport->stopping_published_generation = generation;
    if (transport->lifecycle_phase !=
            STREAM_TRANSPORT_LIFECYCLE_CALLBACK ||
        transport->stop_generation != generation) {
        return ESP_ERR_INVALID_STATE;
    }
    transport->lifecycle_phase =
        STREAM_TRANSPORT_LIFECYCLE_WAITING_COMPLETION;
    return ESP_OK;
}

static esp_err_t wait_and_finish_stop(
    stream_transport_t *transport,
    uint32_t generation,
    int64_t deadline_us)
{
    xSemaphoreGive(transport->lifecycle_mutex);
    const esp_err_t wait_err =
        wait_for_generation(transport, generation, deadline_us);
    configASSERT(
        xSemaphoreTake(
            transport->lifecycle_mutex,
            portMAX_DELAY) == pdTRUE);

    if (transport->stop_generation != generation ||
        (transport->lifecycle_phase !=
             STREAM_TRANSPORT_LIFECYCLE_WAITING_COMPLETION &&
         transport->lifecycle_phase !=
             STREAM_TRANSPORT_LIFECYCLE_STOP_TIMEOUT)) {
        return ESP_ERR_INVALID_STATE;
    }
    if (wait_err == ESP_OK &&
        generation_completed(transport, generation)) {
        const esp_err_t finish_err =
            finish_session_locked(transport, generation);
        if (finish_err != ESP_OK) {
            transport->lifecycle_phase =
                STREAM_TRANSPORT_LIFECYCLE_STOP_TIMEOUT;
            atomic_store_explicit(
                &transport->stop_in_progress,
                false,
                memory_order_release);
            xSemaphoreGive(transport->lifecycle_mutex);
            return finish_err;
        }
        xSemaphoreGive(transport->lifecycle_mutex);
        return ESP_OK;
    }

    transport->lifecycle_phase =
        STREAM_TRANSPORT_LIFECYCLE_STOP_TIMEOUT;
    atomic_store_explicit(
        &transport->stop_in_progress,
        false,
        memory_order_release);
    xSemaphoreGive(transport->lifecycle_mutex);
    ESP_LOGE(TAG, "transport stop timed out waiting for task cleanup");
    return ESP_ERR_TIMEOUT;
}

static void log_transport_memory(
    const char *stage,
    bool has_result,
    esp_err_t result)
{
    const size_t total_free = esp_get_free_heap_size();
    const size_t total_largest =
        heap_caps_get_largest_free_block(MALLOC_CAP_8BIT);
    const size_t internal_free =
        heap_caps_get_free_size(STREAM_TRANSPORT_INTERNAL_HEAP_CAPS);
    const size_t internal_largest =
        heap_caps_get_largest_free_block(STREAM_TRANSPORT_INTERNAL_HEAP_CAPS);
    const size_t dma_free =
        heap_caps_get_free_size(STREAM_TRANSPORT_DMA_HEAP_CAPS);
    const size_t dma_largest =
        heap_caps_get_largest_free_block(STREAM_TRANSPORT_DMA_HEAP_CAPS);
    const size_t psram_free =
        heap_caps_get_free_size(STREAM_TRANSPORT_PSRAM_HEAP_CAPS);
    const size_t psram_largest =
        heap_caps_get_largest_free_block(STREAM_TRANSPORT_PSRAM_HEAP_CAPS);

    ESP_LOGI(
        TAG,
        "memory stage=%s result=%s(%d) "
        "total_free=%zu total_largest=%zu "
        "internal_free=%zu internal_largest=%zu "
        "dma_free=%zu dma_largest=%zu "
        "psram_free=%zu psram_largest=%zu",
        stage,
        has_result ? esp_err_to_name(result) : "pending",
        has_result ? (int)result : 0,
        total_free,
        total_largest,
        internal_free,
        internal_largest,
        dma_free,
        dma_largest,
        psram_free,
        psram_largest);
}

static esp_err_t publish_event(
    stream_transport_t *transport,
    stream_transport_state_t state,
    esp_err_t error,
    int64_t deadline_us)
{
    if (transport->config.event_sink == NULL) {
        return ESP_OK;
    }

    if (deadline_us == STREAM_TRANSPORT_NO_DEADLINE) {
        if (xSemaphoreTake(
                transport->callback_mutex,
                portMAX_DELAY) != pdTRUE) {
            return ESP_ERR_TIMEOUT;
        }
    } else {
        for (;;) {
            const int64_t now_us = esp_timer_get_time();
            if (now_us >= deadline_us) {
                return ESP_ERR_TIMEOUT;
            }
            if (xSemaphoreTake(
                    transport->callback_mutex,
                    STREAM_TRANSPORT_STOP_POLL_TICKS) == pdTRUE) {
                if (esp_timer_get_time() >= deadline_us) {
                    xSemaphoreGive(transport->callback_mutex);
                    return ESP_ERR_TIMEOUT;
                }
                break;
            }
        }
    }

    transport->config.event_sink(
        state,
        error,
        transport->config.sink_context);
    xSemaphoreGive(transport->callback_mutex);
    return ESP_OK;
}

static bool error_wins_cancellation(stream_transport_t *transport)
{
    configASSERT(
        xSemaphoreTake(
            transport->state_mutex,
            portMAX_DELAY) == pdTRUE);
    const bool wins =
        atomic_load_explicit(&transport->running, memory_order_acquire);
    xSemaphoreGive(transport->state_mutex);
    return wins;
}

static void set_state(
    stream_transport_t *transport,
    stream_transport_state_t state,
    esp_err_t error)
{
    bool publish = false;
    if (xSemaphoreTake(transport->state_mutex, pdMS_TO_TICKS(100)) ==
        pdTRUE) {
        if (transport->snapshot.state != STREAM_TRANSPORT_STATE_STOPPING ||
            state == STREAM_TRANSPORT_STATE_STOPPING ||
            state == STREAM_TRANSPORT_STATE_ERROR) {
            transport->snapshot.state = state;
            if (error != ESP_OK) {
                transport->snapshot.last_error = error;
            }
            publish = true;
        }
        xSemaphoreGive(transport->state_mutex);
    }
    if (publish) {
        (void)publish_event(
            transport,
            state,
            error,
            STREAM_TRANSPORT_NO_DEADLINE);
    }
}

static esp_err_t http_event_handler(esp_http_client_event_t *event)
{
    stream_transport_t *transport =
        (stream_transport_t *)event->user_data;
    if (transport == NULL) {
        return ESP_OK;
    }

    if (event->event_id == HTTP_EVENT_ON_HEADER &&
        event->header_key != NULL &&
        event->header_value != NULL) {
        if (xSemaphoreTake(transport->state_mutex, pdMS_TO_TICKS(100)) !=
            pdTRUE) {
            return ESP_ERR_TIMEOUT;
        }
        esp_err_t header_error = ESP_OK;
        if (strcasecmp(event->header_key, "icy-metaint") == 0) {
            header_error = parse_uint32_header(
                event->header_value,
                &transport->snapshot.icy_metaint);
        } else if (strcasecmp(event->header_key, "icy-br") == 0) {
            header_error = parse_uint32_header(
                event->header_value,
                &transport->snapshot.icy_bitrate_kbps);
        } else if (strcasecmp(event->header_key, "icy-name") == 0) {
            header_error = copy_trimmed_header(
                event->header_value,
                transport->snapshot.icy_name,
                sizeof(transport->snapshot.icy_name),
                &transport->snapshot.icy_name_present);
        } else if (strcasecmp(event->header_key, "content-type") == 0) {
            transport->snapshot.content_type_present = true;
            snprintf(
                transport->snapshot.content_type,
                sizeof(transport->snapshot.content_type),
                "%s",
                event->header_value);
        }
        xSemaphoreGive(transport->state_mutex);
        if (header_error != ESP_OK) {
            ESP_LOGE(
                TAG,
                "invalid HTTP header %s: %s",
                event->header_key,
                event->header_value);
            return header_error;
        }
    }
    return ESP_OK;
}

static esp_err_t deliver_audio(
    stream_transport_t *transport,
    const uint8_t *data,
    size_t bytes)
{
    if (bytes == 0U) {
        return ESP_OK;
    }
    if (transport->config.audio_sink == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    const esp_err_t err = transport->config.audio_sink(
        data,
        bytes,
        transport->config.sink_context);
    if (err == ESP_OK &&
        xSemaphoreTake(transport->state_mutex, pdMS_TO_TICKS(100)) ==
            pdTRUE) {
        transport->snapshot.bytes_received += bytes;
        xSemaphoreGive(transport->state_mutex);
    }
    return err;
}

static esp_err_t icy_audio_sink(
    const uint8_t *data,
    size_t bytes,
    void *context)
{
    return deliver_audio((stream_transport_t *)context, data, bytes);
}

static void icy_metadata_sink(
    const char *metadata,
    size_t bytes,
    void *context)
{
    stream_transport_t *transport = (stream_transport_t *)context;
    if (transport->config.metadata_sink != NULL && bytes > 0U) {
        transport->config.metadata_sink(
            metadata,
            bytes,
            transport->config.sink_context);
    }
    if (xSemaphoreTake(transport->state_mutex, pdMS_TO_TICKS(100)) ==
        pdTRUE) {
        ++transport->snapshot.metadata_blocks;
        xSemaphoreGive(transport->state_mutex);
    }
}

static esp_err_t process_body(
    stream_transport_t *transport,
    const uint8_t *data,
    size_t bytes)
{
    return stream_transport_icy_parser_process(
        &transport->icy_parser,
        data,
        bytes,
        icy_audio_sink,
        icy_metadata_sink,
        transport);
}

static void cleanup_http_client(stream_transport_t *transport)
{
    esp_http_client_handle_t client = NULL;
    if (xSemaphoreTake(transport->state_mutex, portMAX_DELAY) == pdTRUE) {
        client = transport->client;
        xSemaphoreGive(transport->state_mutex);
    }
    if (client == NULL) {
        return;
    }

    const esp_err_t close_err = esp_http_client_close(client);
    log_transport_memory(
        "after_http_client_close",
        true,
        close_err);

    const esp_err_t cleanup_err = esp_http_client_cleanup(client);
    if (xSemaphoreTake(transport->state_mutex, portMAX_DELAY) == pdTRUE) {
        transport->client = NULL;
        xSemaphoreGive(transport->state_mutex);
    }
    log_transport_memory(
        "after_http_client_cleanup",
        true,
        cleanup_err);
    if (close_err != ESP_OK) {
        ESP_LOGW(
            TAG,
            "HTTP client close returned %s",
            esp_err_to_name(close_err));
    }
    if (cleanup_err != ESP_OK) {
        ESP_LOGW(
            TAG,
            "HTTP client cleanup returned %s",
            esp_err_to_name(cleanup_err));
    }
}

static esp_err_t open_client(stream_transport_t *transport)
{
    esp_http_client_config_t client_config = {
        .url = transport->url,
        .timeout_ms = (int)transport->config.connection_timeout_ms,
        .buffer_size = (int)transport->config.read_buffer_bytes,
        .buffer_size_tx = 1024,
        .max_redirection_count = (int)transport->config.max_redirects,
        .event_handler = http_event_handler,
        .user_data = transport,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .keep_alive_enable = true,
    };
    log_transport_memory(
        "before_http_client_init",
        false,
        ESP_OK);
    esp_http_client_handle_t client =
        esp_http_client_init(&client_config);
    log_transport_memory(
        "after_http_client_init",
        true,
        client != NULL ? ESP_OK : ESP_ERR_NO_MEM);
    if (client == NULL) {
        return ESP_ERR_NO_MEM;
    }
    if (xSemaphoreTake(transport->state_mutex, portMAX_DELAY) != pdTRUE) {
        (void)esp_http_client_cleanup(client);
        return ESP_ERR_TIMEOUT;
    }
    transport->client = client;
    xSemaphoreGive(transport->state_mutex);

    esp_err_t err = esp_http_client_set_header(
        transport->client,
        "Icy-MetaData",
        "1");
    if (err != ESP_OK) {
        return err;
    }
    err = esp_http_client_set_header(
        transport->client,
        "User-Agent",
        "YZ-Internet-Radio/0.1");
    if (err != ESP_OK) {
        return err;
    }
    for (uint32_t redirect = 0U;;) {
        if (xSemaphoreTake(transport->state_mutex, pdMS_TO_TICKS(100)) !=
            pdTRUE) {
            return ESP_ERR_TIMEOUT;
        }
        transport->snapshot.icy_metaint = 0U;
        transport->snapshot.icy_name_present = false;
        transport->snapshot.icy_bitrate_kbps = 0U;
        transport->snapshot.icy_name[0] = '\0';
        transport->snapshot.content_type_present = false;
        transport->snapshot.content_type[0] = '\0';
        xSemaphoreGive(transport->state_mutex);
        log_transport_memory(
            "before_http_client_open",
            false,
            ESP_OK);
        err = esp_http_client_open(transport->client, 0);
        log_transport_memory(
            "after_http_client_open",
            true,
            err);
        if (err != ESP_OK) {
            return err;
        }
        const int64_t content_length =
            esp_http_client_fetch_headers(transport->client);
        if (content_length < 0) {
            return ESP_FAIL;
        }

        const int status = esp_http_client_get_status_code(transport->client);
        if (xSemaphoreTake(transport->state_mutex, pdMS_TO_TICKS(100)) !=
            pdTRUE) {
            return ESP_ERR_TIMEOUT;
        }
        transport->snapshot.http_status = status;
        xSemaphoreGive(transport->state_mutex);
        if (status >= 300 && status < 400) {
            if (redirect >= transport->config.max_redirects) {
                ESP_LOGE(
                    TAG,
                    "HTTP redirect limit reached at status=%d",
                    status);
                return ESP_ERR_HTTP_MAX_REDIRECT;
            }
            err = esp_http_client_set_redirection(transport->client);
            if (err != ESP_OK) {
                return err;
            }
            ++redirect;
            if (xSemaphoreTake(
                    transport->state_mutex,
                    pdMS_TO_TICKS(100)) != pdTRUE) {
                return ESP_ERR_TIMEOUT;
            }
            ++transport->snapshot.redirect_count;
            xSemaphoreGive(transport->state_mutex);
            const esp_err_t close_err =
                esp_http_client_close(transport->client);
            log_transport_memory(
                "after_http_client_close_redirect",
                true,
                close_err);
            continue;
        }
        if (status < 200 || status >= 300) {
            ESP_LOGE(TAG, "HTTP status=%d", status);
            return ESP_ERR_HTTP_BASE;
        }

        bool content_type_present = false;
        char content_type[STREAM_TRANSPORT_CONTENT_TYPE_MAX_LEN];
        if (xSemaphoreTake(transport->state_mutex, pdMS_TO_TICKS(100)) !=
            pdTRUE) {
            return ESP_ERR_TIMEOUT;
        }
        content_type_present = transport->snapshot.content_type_present;
        snprintf(
            content_type,
            sizeof(content_type),
            "%s",
            transport->snapshot.content_type);
        xSemaphoreGive(transport->state_mutex);
        if (content_type_present) {
            err = validate_content_type(content_type);
            if (err != ESP_OK) {
                ESP_LOGE(
                    TAG,
                    "invalid Content-Type header: %s",
                    content_type);
                return err;
            }
        }

        esp_err_t timeout_err = esp_http_client_set_timeout_ms(
            transport->client,
            (int)transport->config.read_timeout_ms);
        if (timeout_err != ESP_OK) {
            return timeout_err;
        }
        break;
    }

    const bool chunked = esp_http_client_is_chunked_response(transport->client);
    const bool https =
        esp_http_client_get_transport_type(transport->client) ==
        HTTP_TRANSPORT_OVER_SSL;
    char final_url[STREAM_TRANSPORT_URL_MAX_LEN];
    (void)esp_http_client_get_url(
        transport->client,
        final_url,
        sizeof(final_url));
    uint32_t metaint = 0U;
    if (xSemaphoreTake(transport->state_mutex, pdMS_TO_TICKS(100)) !=
        pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }
    metaint = transport->snapshot.icy_metaint;
    transport->snapshot.icy_metadata_present = metaint > 0U;
    transport->snapshot.chunked = chunked;
    transport->snapshot.https = https;
    snprintf(
        transport->snapshot.final_url,
        sizeof(transport->snapshot.final_url),
        "%s",
        final_url);
    xSemaphoreGive(transport->state_mutex);

    stream_transport_icy_parser_initialize(
        &transport->icy_parser,
        metaint);
    return ESP_OK;
}

static void transport_task(void *context)
{
    stream_transport_t *transport = (stream_transport_t *)context;
    const uint32_t generation = transport->task_generation;
    bool error_observed_while_running = false;
    set_state(transport, STREAM_TRANSPORT_STATE_CONNECTING, ESP_OK);
    esp_err_t err = open_client(transport);
    if (err != ESP_OK) {
        error_observed_while_running =
            error_wins_cancellation(transport);
        cleanup_http_client(transport);
    } else {
        set_state(transport, STREAM_TRANSPORT_STATE_STREAMING, ESP_OK);
    }

    configASSERT(
        xSemaphoreTake(
            transport->state_mutex,
            portMAX_DELAY) == pdTRUE);
    transport->snapshot.last_error = err;
    xSemaphoreGive(transport->state_mutex);
    xSemaphoreGive(transport->connection_done);

    if (err == ESP_OK) {
        /*
         * Keep the TLS connection open while the caller creates the decoder,
         * I2S output and encoded buffers. No body bytes are consumed before
         * stream_transport_start(), so the audio sink cannot receive data
         * before the pipeline is ready.
         */
        while (atomic_load_explicit(&transport->running, memory_order_acquire) &&
               xSemaphoreTake(
                   transport->read_requested,
                   pdMS_TO_TICKS(100)) != pdTRUE) {
        }

        stream_transport_idle_tracker_t idle_tracker;
        stream_transport_idle_tracker_initialize(
            &idle_tracker,
            esp_timer_get_time());
        while (atomic_load_explicit(&transport->running, memory_order_acquire)) {
            const int read = esp_http_client_read(
                transport->client,
                (char *)transport->read_buffer,
                (int)transport->config.read_buffer_bytes);
            if (read > 0) {
                err = process_body(
                    transport,
                    transport->read_buffer,
                    (size_t)read);
                if (err != ESP_OK) {
                    error_observed_while_running =
                        error_wins_cancellation(transport);
                    break;
                }
                stream_transport_idle_tracker_record_activity(
                    &idle_tracker,
                    esp_timer_get_time());
                continue;
            }
            if (read == 0) {
                if (esp_http_client_is_complete_data_received(
                        transport->client)) {
                    err = ESP_ERR_INVALID_STATE;
                    error_observed_while_running =
                        error_wins_cancellation(transport);
                    break;
                }
            }
            if (read == 0 || read == -ESP_ERR_HTTP_EAGAIN) {
                const int64_t now_us = esp_timer_get_time();
                if (stream_transport_idle_tracker_expired(
                        &idle_tracker,
                        now_us,
                        transport->config.max_idle_time_ms)) {
                    ESP_LOGW(
                        TAG,
                        "stream idle timeout after %" PRId64 " ms",
                        (now_us - idle_tracker.last_activity_us) / 1000LL);
                    err = ESP_ERR_TIMEOUT;
                    error_observed_while_running =
                        error_wins_cancellation(transport);
                    break;
                }
                vTaskDelay(pdMS_TO_TICKS(10U));
                continue;
            }
            err = ESP_FAIL;
            error_observed_while_running =
                error_wins_cancellation(transport);
            break;
        }
    }

    cleanup_http_client(transport);

    const bool report_error =
        error_observed_while_running && err != ESP_OK;
    configASSERT(
        xSemaphoreTake(
            transport->state_mutex,
            portMAX_DELAY) == pdTRUE);
    atomic_store_explicit(
        &transport->running,
        false,
        memory_order_release);
    if (report_error) {
        ++transport->snapshot.read_errors;
        transport->snapshot.state = STREAM_TRANSPORT_STATE_ERROR;
        transport->snapshot.last_error = err;
    } else if (transport->snapshot.state !=
                   STREAM_TRANSPORT_STATE_ERROR &&
               transport->snapshot.state !=
                   STREAM_TRANSPORT_STATE_STOPPING) {
        transport->snapshot.state = STREAM_TRANSPORT_STATE_IDLE;
    }
    xSemaphoreGive(transport->state_mutex);

    if (report_error) {
        (void)publish_event(
            transport,
            STREAM_TRANSPORT_STATE_ERROR,
            err,
            STREAM_TRANSPORT_NO_DEADLINE);
    }

    /*
     * This release is the last access to transport by this task. Callers may
     * destroy the object after an acquire observes this generation. The TCB
     * and stack may still be reclaimed by the Idle task, but they no longer
     * own or access the transport object.
     */
    atomic_store_explicit(
        &transport->completed_generation,
        generation,
        memory_order_release);
    vTaskDelete(NULL);
}

void stream_transport_config_default(stream_transport_config_t *config)
{
    if (config == NULL) {
        return;
    }
    *config = (stream_transport_config_t) {
        .connection_timeout_ms =
            STREAM_TRANSPORT_DEFAULT_CONNECTION_TIMEOUT_MS,
        .read_timeout_ms = STREAM_TRANSPORT_DEFAULT_READ_TIMEOUT_MS,
        .max_idle_time_ms = STREAM_TRANSPORT_DEFAULT_MAX_IDLE_TIME_MS,
        .max_redirects = STREAM_TRANSPORT_DEFAULT_MAX_REDIRECTS,
        .read_buffer_bytes = STREAM_TRANSPORT_DEFAULT_READ_BUFFER_BYTES,
        .task_stack_size = STREAM_TRANSPORT_DEFAULT_TASK_STACK_SIZE,
        .task_priority = STREAM_TRANSPORT_DEFAULT_TASK_PRIORITY,
    };
}

esp_err_t stream_transport_create(
    stream_transport_t **transport,
    const stream_transport_config_t *config)
{
    ESP_RETURN_ON_FALSE(
        transport != NULL && config != NULL && config->url != NULL &&
            config->audio_sink != NULL,
        ESP_ERR_INVALID_ARG,
        TAG,
        "invalid transport arguments");
    ESP_RETURN_ON_FALSE(
        config->connection_timeout_ms > 0U &&
        config->read_timeout_ms > 0U &&
        config->max_idle_time_ms > 0U &&
        config->connection_timeout_ms <= INT_MAX &&
            config->read_timeout_ms <= INT_MAX &&
            config->read_buffer_bytes > 0U &&
            config->read_buffer_bytes <= INT_MAX &&
            config->task_stack_size > 0U &&
            config->max_redirects > 0U &&
            strlen(config->url) < STREAM_TRANSPORT_URL_MAX_LEN,
        ESP_ERR_INVALID_ARG,
        TAG,
        "invalid transport configuration");

    stream_transport_t *created = calloc(1, sizeof(*created));
    ESP_RETURN_ON_FALSE(
        created != NULL,
        ESP_ERR_NO_MEM,
        TAG,
        "transport allocation failed");
    created->config = *config;
    snprintf(created->url, sizeof(created->url), "%s", config->url);
    snprintf(
        created->snapshot.original_url,
        sizeof(created->snapshot.original_url),
        "%s",
        config->url);
    created->state_mutex = xSemaphoreCreateMutex();
    created->lifecycle_mutex = xSemaphoreCreateMutex();
    created->callback_mutex = xSemaphoreCreateMutex();
    created->connection_done = xSemaphoreCreateBinary();
    created->read_requested = xSemaphoreCreateBinary();
    created->read_buffer = malloc(config->read_buffer_bytes);
    if (created->lifecycle_mutex == NULL ||
        created->state_mutex == NULL ||
        created->callback_mutex == NULL ||
        created->connection_done == NULL ||
        created->read_requested == NULL ||
        created->read_buffer == NULL) {
        if (created->lifecycle_mutex != NULL) {
            vSemaphoreDelete(created->lifecycle_mutex);
        }
        if (created->state_mutex != NULL) {
            vSemaphoreDelete(created->state_mutex);
        }
        if (created->callback_mutex != NULL) {
            vSemaphoreDelete(created->callback_mutex);
        }
        if (created->connection_done != NULL) {
            vSemaphoreDelete(created->connection_done);
        }
        if (created->read_requested != NULL) {
            vSemaphoreDelete(created->read_requested);
        }
        free(created->read_buffer);
        free(created);
        return ESP_ERR_NO_MEM;
    }
    created->snapshot.state = STREAM_TRANSPORT_STATE_IDLE;
    created->snapshot.last_error = ESP_OK;
    atomic_init(&created->running, false);
    atomic_init(&created->stop_in_progress, false);
    atomic_init(
        &created->completed_generation,
        STREAM_TRANSPORT_GENERATION_INVALID);
    created->lifecycle_phase = STREAM_TRANSPORT_LIFECYCLE_IDLE;
    created->session_generation = STREAM_TRANSPORT_GENERATION_INVALID;
    created->task_generation = STREAM_TRANSPORT_GENERATION_INVALID;
    created->stop_generation = STREAM_TRANSPORT_GENERATION_INVALID;
    created->stopping_published_generation =
        STREAM_TRANSPORT_GENERATION_INVALID;
    *transport = created;
    return ESP_OK;
}

static esp_err_t reset_transport_state(stream_transport_t *transport)
{
    if (xSemaphoreTake(transport->state_mutex, pdMS_TO_TICKS(100)) !=
        pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }
    transport->snapshot.state = STREAM_TRANSPORT_STATE_IDLE;
    transport->snapshot.http_status = 0;
    transport->snapshot.https = false;
    transport->snapshot.chunked = false;
    transport->snapshot.content_type_present = false;
    transport->snapshot.icy_metadata_present = false;
    transport->snapshot.icy_metaint = 0U;
    transport->snapshot.icy_name_present = false;
    transport->snapshot.icy_bitrate_kbps = 0U;
    transport->snapshot.redirect_count = 0U;
    transport->snapshot.bytes_received = 0U;
    transport->snapshot.metadata_blocks = 0U;
    transport->snapshot.read_errors = 0U;
    transport->snapshot.last_error = ESP_OK;
    transport->snapshot.final_url[0] = '\0';
    transport->snapshot.content_type[0] = '\0';
    transport->snapshot.icy_name[0] = '\0';
    stream_transport_icy_parser_initialize(&transport->icy_parser, 0U);
    transport->read_started = false;
    xSemaphoreGive(transport->state_mutex);
    (void)xSemaphoreTake(transport->connection_done, 0);
    (void)xSemaphoreTake(transport->read_requested, 0);
    return ESP_OK;
}

esp_err_t stream_transport_initialize(stream_transport_t *transport)
{
    ESP_RETURN_ON_FALSE(
        transport != NULL,
        ESP_ERR_INVALID_ARG,
        TAG,
        "transport is null");
    if (transport->initialized) {
        return ESP_ERR_INVALID_STATE;
    }
    transport->initialized = true;
    return ESP_OK;
}

esp_err_t stream_transport_connect(stream_transport_t *transport)
{
    ESP_RETURN_ON_FALSE(
        transport != NULL && transport->initialized,
        ESP_ERR_INVALID_STATE,
        TAG,
        "transport is not initialized");
    if (xSemaphoreTake(
            transport->lifecycle_mutex,
            pdMS_TO_TICKS(STREAM_TRANSPORT_LIFECYCLE_LOCK_TIMEOUT_MS)) !=
        pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }
    if (is_transport_task(transport)) {
        xSemaphoreGive(transport->lifecycle_mutex);
        return ESP_ERR_INVALID_STATE;
    }

    if (transport->lifecycle_phase !=
            STREAM_TRANSPORT_LIFECYCLE_IDLE ||
        transport->task_created ||
        transport->task != NULL ||
        transport->client != NULL) {
        xSemaphoreGive(transport->lifecycle_mutex);
        return ESP_ERR_INVALID_STATE;
    }
    esp_err_t err = reset_transport_state(transport);
    if (err != ESP_OK) {
        xSemaphoreGive(transport->lifecycle_mutex);
        return err;
    }

    ++transport->start_attempts;
    uint32_t generation = transport->session_generation + 1U;
    if (generation == STREAM_TRANSPORT_GENERATION_INVALID) {
        generation = 1U;
    }
    atomic_store_explicit(
        &transport->completed_generation,
        STREAM_TRANSPORT_GENERATION_INVALID,
        memory_order_release);
    transport->session_generation = generation;
    transport->task_generation = generation;
    transport->stop_generation = STREAM_TRANSPORT_GENERATION_INVALID;
    transport->stopping_published_generation =
        STREAM_TRANSPORT_GENERATION_INVALID;
    atomic_store_explicit(&transport->running, true, memory_order_release);
    atomic_store_explicit(
        &transport->stop_in_progress,
        false,
        memory_order_release);
    transport->task_created = true;
    transport->lifecycle_phase = STREAM_TRANSPORT_LIFECYCLE_RUNNING;
    const uint32_t attempt = transport->start_attempts;
    if (xTaskCreate(
            transport_task,
            "stream_http",
            transport->config.task_stack_size,
            transport,
            transport->config.task_priority,
            &transport->task) != pdPASS) {
        atomic_store_explicit(
            &transport->running,
            false,
            memory_order_release);
        transport->task_created = false;
        transport->task_generation =
            STREAM_TRANSPORT_GENERATION_INVALID;
        transport->lifecycle_phase =
            STREAM_TRANSPORT_LIFECYCLE_IDLE;
        xSemaphoreGive(transport->lifecycle_mutex);
        ESP_LOGE(
            TAG,
            "transport connect attempt=%" PRIu32 " task creation failed",
            attempt);
        return ESP_ERR_NO_MEM;
    }
    xSemaphoreGive(transport->lifecycle_mutex);
    ESP_LOGI(
        TAG,
        "transport connect attempt=%" PRIu32 " task created",
        attempt);
    log_transport_memory("after_transport_connect", true, ESP_OK);
    return ESP_OK;
}

esp_err_t stream_transport_wait_connected(
    stream_transport_t *transport,
    TickType_t timeout_ticks)
{
    ESP_RETURN_ON_FALSE(
        transport != NULL && transport->initialized,
        ESP_ERR_INVALID_STATE,
        TAG,
        "transport is not initialized");
    if (xSemaphoreTake(transport->connection_done, timeout_ticks) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }

    stream_transport_snapshot_t snapshot;
    ESP_RETURN_ON_ERROR(
        stream_transport_get_snapshot(transport, &snapshot),
        TAG,
        "failed to read connection snapshot");
    return snapshot.state == STREAM_TRANSPORT_STATE_STREAMING
               ? ESP_OK
               : (snapshot.last_error != ESP_OK
                      ? snapshot.last_error
                      : ESP_FAIL);
}

esp_err_t stream_transport_start(stream_transport_t *transport)
{
    ESP_RETURN_ON_FALSE(
        transport != NULL && transport->initialized,
        ESP_ERR_INVALID_STATE,
        TAG,
        "transport is not initialized");
    if (xSemaphoreTake(transport->lifecycle_mutex, pdMS_TO_TICKS(100)) !=
        pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }
    if (is_transport_task(transport) ||
        transport->lifecycle_phase != STREAM_TRANSPORT_LIFECYCLE_RUNNING) {
        xSemaphoreGive(transport->lifecycle_mutex);
        return ESP_ERR_INVALID_STATE;
    }
    if (xSemaphoreTake(transport->state_mutex, pdMS_TO_TICKS(100)) !=
        pdTRUE) {
        xSemaphoreGive(transport->lifecycle_mutex);
        return ESP_ERR_TIMEOUT;
    }
    const bool invalid_start =
        !transport->task_created || transport->task == NULL ||
        transport->client == NULL ||
        transport->snapshot.state != STREAM_TRANSPORT_STATE_STREAMING ||
        !atomic_load_explicit(&transport->running, memory_order_acquire) ||
        transport->read_started;
    if (!invalid_start) {
        transport->read_started = true;
    }
    xSemaphoreGive(transport->state_mutex);
    if (invalid_start) {
        xSemaphoreGive(transport->lifecycle_mutex);
        return ESP_ERR_INVALID_STATE;
    }
    xSemaphoreGive(transport->lifecycle_mutex);
    xSemaphoreGive(transport->read_requested);
    log_transport_memory("after_transport_start", true, ESP_OK);
    return ESP_OK;
}

esp_err_t stream_transport_stop(stream_transport_t *transport)
{
    ESP_RETURN_ON_FALSE(
        transport != NULL,
        ESP_ERR_INVALID_ARG,
        TAG,
        "transport is null");
    if (xSemaphoreTake(
            transport->lifecycle_mutex,
            pdMS_TO_TICKS(STREAM_TRANSPORT_LIFECYCLE_LOCK_TIMEOUT_MS)) !=
        pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }
    if (is_transport_task(transport)) {
        xSemaphoreGive(transport->lifecycle_mutex);
        return ESP_ERR_INVALID_STATE;
    }

    if (transport->lifecycle_phase ==
            STREAM_TRANSPORT_LIFECYCLE_CALLBACK ||
        transport->lifecycle_phase ==
            STREAM_TRANSPORT_LIFECYCLE_WAITING_COMPLETION ||
        transport->lifecycle_phase ==
            STREAM_TRANSPORT_LIFECYCLE_DESTROYING ||
        atomic_load_explicit(
            &transport->stop_in_progress,
            memory_order_acquire)) {
        xSemaphoreGive(transport->lifecycle_mutex);
        return ESP_ERR_INVALID_STATE;
    }

    uint32_t generation = STREAM_TRANSPORT_GENERATION_INVALID;
    bool allow_callback = false;
    switch (transport->lifecycle_phase) {
    case STREAM_TRANSPORT_LIFECYCLE_RUNNING:
        if (!transport->task_created ||
            transport->task == NULL) {
            xSemaphoreGive(transport->lifecycle_mutex);
            return ESP_ERR_INVALID_STATE;
        }
        generation = transport->session_generation;
        transport->stop_generation = generation;
        allow_callback = true;
        break;
    case STREAM_TRANSPORT_LIFECYCLE_STOP_REQUESTED:
        if (!transport->task_created ||
            transport->stop_generation ==
                STREAM_TRANSPORT_GENERATION_INVALID) {
            xSemaphoreGive(transport->lifecycle_mutex);
            return ESP_ERR_INVALID_STATE;
        }
        generation = transport->stop_generation;
        allow_callback = true;
        break;
    case STREAM_TRANSPORT_LIFECYCLE_STOP_TIMEOUT:
        if (!transport->task_created ||
            transport->stop_generation ==
                STREAM_TRANSPORT_GENERATION_INVALID) {
            xSemaphoreGive(transport->lifecycle_mutex);
            return ESP_ERR_INVALID_STATE;
        }
        generation = transport->stop_generation;
        allow_callback =
            transport->stopping_published_generation != generation;
        break;
    case STREAM_TRANSPORT_LIFECYCLE_IDLE:
    default:
        xSemaphoreGive(transport->lifecycle_mutex);
        return ESP_ERR_INVALID_STATE;
    }

    if (generation != transport->session_generation) {
        xSemaphoreGive(transport->lifecycle_mutex);
        return ESP_ERR_INVALID_STATE;
    }

    if (generation_completed(transport, generation)) {
        const esp_err_t finish_err =
            finish_session_locked(transport, generation);
        if (finish_err != ESP_OK) {
            transport->lifecycle_phase =
                STREAM_TRANSPORT_LIFECYCLE_STOP_TIMEOUT;
            atomic_store_explicit(
                &transport->stop_in_progress,
                false,
                memory_order_release);
        }
        xSemaphoreGive(transport->lifecycle_mutex);
        return finish_err;
    }

    const int64_t start_us = esp_timer_get_time();
    int64_t deadline_us = 0;
    esp_err_t err = stop_deadline_us(
        transport,
        start_us,
        &deadline_us);
    if (err != ESP_OK) {
        xSemaphoreGive(transport->lifecycle_mutex);
        return err;
    }
    atomic_store_explicit(
        &transport->stop_in_progress,
        true,
        memory_order_release);
    if (transport->lifecycle_phase ==
        STREAM_TRANSPORT_LIFECYCLE_RUNNING) {
        transport->lifecycle_phase =
            STREAM_TRANSPORT_LIFECYCLE_STOP_REQUESTED;
    }
    err = prepare_stop_locked(
        transport,
        generation,
        allow_callback,
        deadline_us);
    if (err != ESP_OK) {
        xSemaphoreGive(transport->lifecycle_mutex);
        return err;
    }
    if (transport->lifecycle_phase ==
            STREAM_TRANSPORT_LIFECYCLE_IDLE &&
        !transport->task_created) {
        xSemaphoreGive(transport->lifecycle_mutex);
        return ESP_OK;
    }
    return wait_and_finish_stop(
        transport,
        generation,
        deadline_us);
}

esp_err_t stream_transport_get_snapshot(
    stream_transport_t *transport,
    stream_transport_snapshot_t *snapshot)
{
    ESP_RETURN_ON_FALSE(
        transport != NULL && snapshot != NULL,
        ESP_ERR_INVALID_ARG,
        TAG,
        "invalid snapshot arguments");
    if (xSemaphoreTake(transport->state_mutex, pdMS_TO_TICKS(100)) !=
        pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }
    *snapshot = transport->snapshot;
    xSemaphoreGive(transport->state_mutex);
    return ESP_OK;
}

static void release_transport_resources(stream_transport_t *transport)
{
    vSemaphoreDelete(transport->lifecycle_mutex);
    vSemaphoreDelete(transport->state_mutex);
    vSemaphoreDelete(transport->callback_mutex);
    vSemaphoreDelete(transport->connection_done);
    vSemaphoreDelete(transport->read_requested);
    free(transport->read_buffer);
    free(transport);
}

static esp_err_t prepare_destroy_locked(
    stream_transport_t *transport,
    uint32_t generation,
    int64_t deadline_us)
{
    if (generation_completed(transport, generation)) {
        return ESP_OK;
    }
    if (!transport->task_created || transport->task == NULL) {
        atomic_store_explicit(
            &transport->stop_in_progress,
            false,
            memory_order_release);
        return ESP_ERR_INVALID_STATE;
    }

    if (transport->stopping_published_generation == generation) {
        return ESP_OK;
    }

    if (xSemaphoreTake(
            transport->state_mutex,
            pdMS_TO_TICKS(STREAM_TRANSPORT_STATE_LOCK_TIMEOUT_MS)) !=
        pdTRUE) {
        atomic_store_explicit(
            &transport->stop_in_progress,
            false,
            memory_order_release);
        return ESP_ERR_TIMEOUT;
    }
    atomic_store_explicit(&transport->running, false, memory_order_release);
    const bool terminal_error =
        transport->snapshot.state == STREAM_TRANSPORT_STATE_ERROR;
    if (!terminal_error) {
        transport->snapshot.state = STREAM_TRANSPORT_STATE_STOPPING;
    }
    xSemaphoreGive(transport->state_mutex);

    /*
     * Keep DESTROYING visible while the callback runs. Reentrant lifecycle
     * calls therefore fail without ever observing a destroyable object.
     */
    if (terminal_error) {
        transport->stopping_published_generation = generation;
        return ESP_OK;
    }
    xSemaphoreGive(transport->lifecycle_mutex);
    const esp_err_t callback_err = publish_event(
        transport,
        STREAM_TRANSPORT_STATE_STOPPING,
        ESP_OK,
        deadline_us);
    configASSERT(
        xSemaphoreTake(
            transport->lifecycle_mutex,
            portMAX_DELAY) == pdTRUE);
    if (callback_err != ESP_OK) {
        atomic_store_explicit(
            &transport->stop_in_progress,
            false,
            memory_order_release);
        return callback_err;
    }
    transport->stopping_published_generation = generation;
    if (transport->lifecycle_phase !=
            STREAM_TRANSPORT_LIFECYCLE_DESTROYING ||
        transport->stop_generation != generation) {
        return ESP_ERR_INVALID_STATE;
    }
    return ESP_OK;
}

esp_err_t stream_transport_destroy(stream_transport_t *transport)
{
    /*
     * The caller owns the raw pointer lifetime and must exclude destroy()
     * from every other API call on this object. The lifecycle mutex protects
     * transitions while the object exists; it cannot protect a caller that
     * already holds a pointer after this function frees the object.
     */
    ESP_RETURN_ON_FALSE(
        transport != NULL,
        ESP_ERR_INVALID_ARG,
        TAG,
        "transport is null");
    if (xSemaphoreTake(
            transport->lifecycle_mutex,
            pdMS_TO_TICKS(STREAM_TRANSPORT_LIFECYCLE_LOCK_TIMEOUT_MS)) !=
        pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }
    if (is_transport_task(transport)) {
        xSemaphoreGive(transport->lifecycle_mutex);
        return ESP_ERR_INVALID_STATE;
    }

    if (transport->lifecycle_phase ==
            STREAM_TRANSPORT_LIFECYCLE_CALLBACK ||
        transport->lifecycle_phase ==
            STREAM_TRANSPORT_LIFECYCLE_WAITING_COMPLETION) {
        xSemaphoreGive(transport->lifecycle_mutex);
        return ESP_ERR_INVALID_STATE;
    }
    if (transport->lifecycle_phase ==
            STREAM_TRANSPORT_LIFECYCLE_DESTROYING &&
        atomic_load_explicit(
            &transport->stop_in_progress,
            memory_order_acquire)) {
        xSemaphoreGive(transport->lifecycle_mutex);
        return ESP_ERR_INVALID_STATE;
    }

    uint32_t generation = transport->stop_generation;
    switch (transport->lifecycle_phase) {
    case STREAM_TRANSPORT_LIFECYCLE_RUNNING:
        if (!transport->task_created ||
            transport->task == NULL) {
            xSemaphoreGive(transport->lifecycle_mutex);
            return ESP_ERR_INVALID_STATE;
        }
        generation = transport->session_generation;
        transport->stop_generation = generation;
        break;
    case STREAM_TRANSPORT_LIFECYCLE_STOP_REQUESTED:
    case STREAM_TRANSPORT_LIFECYCLE_STOP_TIMEOUT:
        if (!transport->task_created ||
            generation == STREAM_TRANSPORT_GENERATION_INVALID ||
            generation != transport->session_generation) {
            xSemaphoreGive(transport->lifecycle_mutex);
            return ESP_ERR_INVALID_STATE;
        }
        break;
    case STREAM_TRANSPORT_LIFECYCLE_DESTROYING:
        if (generation == STREAM_TRANSPORT_GENERATION_INVALID ||
            generation != transport->session_generation) {
            xSemaphoreGive(transport->lifecycle_mutex);
            return ESP_ERR_INVALID_STATE;
        }
        break;
    case STREAM_TRANSPORT_LIFECYCLE_IDLE:
        if (transport->task_created ||
            transport->task != NULL ||
            transport->client != NULL) {
            xSemaphoreGive(transport->lifecycle_mutex);
            return ESP_ERR_INVALID_STATE;
        }
        transport->lifecycle_phase =
            STREAM_TRANSPORT_LIFECYCLE_DESTROYING;
        atomic_store_explicit(
            &transport->stop_in_progress,
            true,
            memory_order_release);
        xSemaphoreGive(transport->lifecycle_mutex);
        release_transport_resources(transport);
        return ESP_OK;
    default:
        xSemaphoreGive(transport->lifecycle_mutex);
        return ESP_ERR_INVALID_STATE;
    }

    const int64_t start_us = esp_timer_get_time();
    int64_t deadline_us = 0;
    esp_err_t err = stop_deadline_us(
        transport,
        start_us,
        &deadline_us);
    if (err != ESP_OK) {
        xSemaphoreGive(transport->lifecycle_mutex);
        return err;
    }

    transport->lifecycle_phase =
        STREAM_TRANSPORT_LIFECYCLE_DESTROYING;
    atomic_store_explicit(
        &transport->stop_in_progress,
        true,
        memory_order_release);
    err = prepare_destroy_locked(
        transport,
        generation,
        deadline_us);
    if (err != ESP_OK) {
        xSemaphoreGive(transport->lifecycle_mutex);
        return err;
    }

    xSemaphoreGive(transport->lifecycle_mutex);
    const esp_err_t wait_err =
        wait_for_generation(transport, generation, deadline_us);
    configASSERT(
        xSemaphoreTake(
            transport->lifecycle_mutex,
            portMAX_DELAY) == pdTRUE);

    if (wait_err == ESP_OK &&
        generation_completed(transport, generation) &&
        transport->lifecycle_phase ==
            STREAM_TRANSPORT_LIFECYCLE_DESTROYING &&
        transport->stop_generation == generation &&
        transport->client == NULL) {
        const esp_err_t snapshot_err =
            finalize_snapshot_locked(transport, true);
        if (snapshot_err != ESP_OK) {
            atomic_store_explicit(
                &transport->stop_in_progress,
                false,
                memory_order_release);
            xSemaphoreGive(transport->lifecycle_mutex);
            return snapshot_err;
        }
        transport->task = NULL;
        transport->task_created = false;
        xSemaphoreGive(transport->lifecycle_mutex);
        release_transport_resources(transport);
        return ESP_OK;
    }

    atomic_store_explicit(
        &transport->stop_in_progress,
        false,
        memory_order_release);
    xSemaphoreGive(transport->lifecycle_mutex);
    if (wait_err == ESP_OK) {
        ESP_LOGE(
            TAG,
            "transport destroy completed without a clean HTTP client");
        return ESP_ERR_INVALID_STATE;
    }
    ESP_LOGE(TAG, "transport destroy timed out waiting for task cleanup");
    return ESP_ERR_TIMEOUT;
}
