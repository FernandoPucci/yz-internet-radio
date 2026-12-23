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
    SemaphoreHandle_t stopped;
    SemaphoreHandle_t connection_done;
    SemaphoreHandle_t read_requested;
    TaskHandle_t task;
    esp_http_client_handle_t client;
    volatile bool running;
    bool initialized;
    bool read_started;
    uint32_t start_attempts;
    stream_transport_snapshot_t snapshot;
};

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

static void publish_event(
    stream_transport_t *transport,
    stream_transport_state_t state,
    esp_err_t error)
{
    if (transport->config.event_sink != NULL) {
        transport->config.event_sink(
            state,
            error,
            transport->config.sink_context);
    }
}

static void set_state(
    stream_transport_t *transport,
    stream_transport_state_t state,
    esp_err_t error)
{
    if (xSemaphoreTake(transport->state_mutex, pdMS_TO_TICKS(100)) ==
        pdTRUE) {
        transport->snapshot.state = state;
        if (error != ESP_OK) {
            transport->snapshot.last_error = error;
        }
        xSemaphoreGive(transport->state_mutex);
    }
    publish_event(transport, state, error);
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
    if (transport->client == NULL) {
        return;
    }

    esp_http_client_handle_t client = transport->client;
    const esp_err_t close_err = esp_http_client_close(client);
    log_transport_memory(
        "after_http_client_close",
        true,
        close_err);

    const esp_err_t cleanup_err = esp_http_client_cleanup(client);
    transport->client = NULL;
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
    transport->client = esp_http_client_init(&client_config);
    log_transport_memory(
        "after_http_client_init",
        true,
        transport->client != NULL ? ESP_OK : ESP_ERR_NO_MEM);
    if (transport->client == NULL) {
        return ESP_ERR_NO_MEM;
    }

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
        transport->snapshot.icy_metaint = 0U;
        transport->snapshot.icy_name_present = false;
        transport->snapshot.icy_bitrate_kbps = 0U;
        transport->snapshot.icy_name[0] = '\0';
        transport->snapshot.content_type_present = false;
        transport->snapshot.content_type[0] = '\0';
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
            ++transport->snapshot.redirect_count;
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

        if (transport->snapshot.content_type_present) {
            err = validate_content_type(transport->snapshot.content_type);
            if (err != ESP_OK) {
                ESP_LOGE(
                    TAG,
                    "invalid Content-Type header: %s",
                    transport->snapshot.content_type);
                return err;
            }
        }

        esp_err_t timeout_err = esp_http_client_set_timeout_ms(
            transport->client,
            (int)transport->config.read_timeout_ms);
        if (timeout_err != ESP_OK) {
            return timeout_err;
        }
        transport->snapshot.http_status = status;
        break;
    }

    transport->snapshot.icy_metadata_present =
        transport->snapshot.icy_metaint > 0U;
    transport->snapshot.chunked =
        esp_http_client_is_chunked_response(transport->client);
    transport->snapshot.https =
        esp_http_client_get_transport_type(transport->client) ==
        HTTP_TRANSPORT_OVER_SSL;
    (void)esp_http_client_get_url(
        transport->client,
        transport->snapshot.final_url,
        sizeof(transport->snapshot.final_url));

    stream_transport_icy_parser_initialize(
        &transport->icy_parser,
        transport->snapshot.icy_metaint);
    return ESP_OK;
}

static void transport_task(void *context)
{
    stream_transport_t *transport = (stream_transport_t *)context;
    set_state(transport, STREAM_TRANSPORT_STATE_CONNECTING, ESP_OK);
    esp_err_t err = open_client(transport);
    if (err != ESP_OK) {
        cleanup_http_client(transport);
    } else {
        set_state(transport, STREAM_TRANSPORT_STATE_STREAMING, ESP_OK);
    }

    if (xSemaphoreTake(transport->state_mutex, pdMS_TO_TICKS(100)) ==
        pdTRUE) {
        transport->snapshot.last_error = err;
        xSemaphoreGive(transport->state_mutex);
    }
    xSemaphoreGive(transport->connection_done);

    if (err == ESP_OK) {
        /*
         * Keep the TLS connection open while the caller creates the decoder,
         * I2S output and encoded buffers. No body bytes are consumed before
         * stream_transport_start(), so the audio sink cannot receive data
         * before the pipeline is ready.
         */
        while (transport->running &&
               xSemaphoreTake(
                   transport->read_requested,
                   pdMS_TO_TICKS(100)) != pdTRUE) {
        }

        stream_transport_idle_tracker_t idle_tracker;
        stream_transport_idle_tracker_initialize(
            &idle_tracker,
            esp_timer_get_time());
        while (transport->running) {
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
                    break;
                }
                vTaskDelay(pdMS_TO_TICKS(10U));
                continue;
            }
            err = ESP_FAIL;
            break;
        }
    }

    cleanup_http_client(transport);

    bool report_error = false;
    if (xSemaphoreTake(transport->state_mutex, pdMS_TO_TICKS(100)) ==
        pdTRUE) {
        report_error = transport->running && err != ESP_OK;
        transport->running = false;
        if (report_error) {
            ++transport->snapshot.read_errors;
            transport->snapshot.state = STREAM_TRANSPORT_STATE_ERROR;
            transport->snapshot.last_error = err;
        } else if (transport->snapshot.state !=
                   STREAM_TRANSPORT_STATE_ERROR) {
            transport->snapshot.state = STREAM_TRANSPORT_STATE_IDLE;
        }
        xSemaphoreGive(transport->state_mutex);
    } else {
        transport->running = false;
        report_error = err != ESP_OK;
    }

    /*
     * Keep task non-NULL until the error notification has been delivered.
     * A concurrent start therefore waits for the stopped semaphore instead
     * of starting while this task is still unwinding.
     */
    if (report_error) {
        publish_event(transport, STREAM_TRANSPORT_STATE_ERROR, err);
    }

    if (xSemaphoreTake(transport->state_mutex, pdMS_TO_TICKS(100)) ==
        pdTRUE) {
        transport->task = NULL;
        xSemaphoreGive(transport->state_mutex);
    } else {
        transport->task = NULL;
    }
    xSemaphoreGive(transport->stopped);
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
    created->stopped = xSemaphoreCreateBinary();
    created->connection_done = xSemaphoreCreateBinary();
    created->read_requested = xSemaphoreCreateBinary();
    created->read_buffer = malloc(config->read_buffer_bytes);
    if (created->lifecycle_mutex == NULL ||
        created->state_mutex == NULL ||
        created->stopped == NULL ||
        created->connection_done == NULL ||
        created->read_requested == NULL ||
        created->read_buffer == NULL) {
        if (created->lifecycle_mutex != NULL) {
            vSemaphoreDelete(created->lifecycle_mutex);
        }
        if (created->state_mutex != NULL) {
            vSemaphoreDelete(created->state_mutex);
        }
        if (created->stopped != NULL) {
            vSemaphoreDelete(created->stopped);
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
    xSemaphoreGive(transport->state_mutex);
    (void)xSemaphoreTake(transport->connection_done, 0);
    (void)xSemaphoreTake(transport->read_requested, 0);
    (void)xSemaphoreTake(transport->stopped, 0);
    transport->read_started = false;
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
            pdMS_TO_TICKS(100)) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }

    if (transport->task != NULL || transport->client != NULL) {
        xSemaphoreGive(transport->lifecycle_mutex);
        return ESP_ERR_INVALID_STATE;
    }
    esp_err_t err = reset_transport_state(transport);
    if (err != ESP_OK) {
        xSemaphoreGive(transport->lifecycle_mutex);
        return err;
    }

    ++transport->start_attempts;
    transport->running = true;
    const uint32_t attempt = transport->start_attempts;
    if (xTaskCreate(
            transport_task,
            "stream_http",
            transport->config.task_stack_size,
            transport,
            transport->config.task_priority,
            &transport->task) != pdPASS) {
        transport->running = false;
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
    if (xSemaphoreTake(transport->state_mutex, pdMS_TO_TICKS(100)) !=
        pdTRUE) {
        xSemaphoreGive(transport->lifecycle_mutex);
        return ESP_ERR_TIMEOUT;
    }
    const bool invalid_start =
        transport->task == NULL || transport->client == NULL ||
        transport->snapshot.state != STREAM_TRANSPORT_STATE_STREAMING ||
        !transport->running || transport->read_started;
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
            pdMS_TO_TICKS(100)) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }
    if (xSemaphoreTake(transport->state_mutex, pdMS_TO_TICKS(100)) !=
        pdTRUE) {
        xSemaphoreGive(transport->lifecycle_mutex);
        return ESP_ERR_TIMEOUT;
    }

    const bool task_exists = transport->task != NULL;
    bool publish_stopping = false;
    transport->running = false;
    if (task_exists &&
        transport->snapshot.state != STREAM_TRANSPORT_STATE_ERROR) {
        transport->snapshot.state = STREAM_TRANSPORT_STATE_STOPPING;
        publish_stopping = true;
    }
    xSemaphoreGive(transport->state_mutex);

    if (!task_exists) {
        cleanup_http_client(transport);
        xSemaphoreGive(transport->lifecycle_mutex);
        return ESP_OK;
    }
    if (publish_stopping) {
        publish_event(
            transport,
            STREAM_TRANSPORT_STATE_STOPPING,
            ESP_OK);
    }
    const esp_err_t wait_err =
        xSemaphoreTake(
            transport->stopped,
            pdMS_TO_TICKS(transport->config.read_timeout_ms + 1000U)) ==
            pdTRUE
            ? ESP_OK
            : ESP_ERR_TIMEOUT;
    if (wait_err != ESP_OK) {
        ESP_LOGE(
            TAG,
            "transport stop timed out waiting for task cleanup");
    }
    xSemaphoreGive(transport->lifecycle_mutex);
    return wait_err;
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

esp_err_t stream_transport_destroy(stream_transport_t *transport)
{
    ESP_RETURN_ON_FALSE(
        transport != NULL,
        ESP_ERR_INVALID_ARG,
        TAG,
        "transport is null");
    ESP_RETURN_ON_ERROR(
        stream_transport_stop(transport),
        TAG,
        "transport stop failed");
    cleanup_http_client(transport);
    vSemaphoreDelete(transport->lifecycle_mutex);
    vSemaphoreDelete(transport->state_mutex);
    vSemaphoreDelete(transport->stopped);
    vSemaphoreDelete(transport->connection_done);
    vSemaphoreDelete(transport->read_requested);
    free(transport->read_buffer);
    free(transport);
    return ESP_OK;
}
