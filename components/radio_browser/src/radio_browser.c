#include "radio_browser/radio_browser.h"

#ifndef RADIO_BROWSER_HOST_TEST
#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#else
#define ESP_LOGW(tag, format, ...) ((void)(tag), (void)(format))
#include <time.h>
#endif
#include "radio_browser_codec.h"
#include "radio_browser_internal.h"

#include <stdio.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>

static const char *TAG = "radio_browser";

static const char *const s_default_mirrors[] = {
    "https://de1.api.radio-browser.info",
    "https://at1.api.radio-browser.info",
    "https://nl1.api.radio-browser.info",
};

#ifdef RADIO_BROWSER_HOST_TEST
static pthread_mutex_t s_host_http_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t s_host_http_condition = PTHREAD_COND_INITIALIZER;
static bool s_host_http_blocked;
static bool s_host_http_entered;

void radio_browser_host_test_block_http(bool blocked)
{
    (void)pthread_mutex_lock(&s_host_http_mutex);
    s_host_http_blocked = blocked;
    if (blocked) {
        s_host_http_entered = false;
    }
    if (!blocked) {
        (void)pthread_cond_broadcast(&s_host_http_condition);
    }
    (void)pthread_mutex_unlock(&s_host_http_mutex);
}

void radio_browser_host_test_wait_http_entered(void)
{
    (void)pthread_mutex_lock(&s_host_http_mutex);
    while (!s_host_http_entered) {
        (void)pthread_cond_wait(
            &s_host_http_condition,
            &s_host_http_mutex);
    }
    (void)pthread_mutex_unlock(&s_host_http_mutex);
}
#endif

static esp_err_t browser_lock(radio_browser_t *browser)
{
#ifdef RADIO_BROWSER_HOST_TEST
    return pthread_mutex_lock(&browser->mutex) == 0 ? ESP_OK : ESP_FAIL;
#else
    return xSemaphoreTake(browser->mutex, portMAX_DELAY) == pdTRUE
               ? ESP_OK
               : ESP_FAIL;
#endif
}

static void browser_unlock(radio_browser_t *browser)
{
#ifdef RADIO_BROWSER_HOST_TEST
    (void)pthread_mutex_unlock(&browser->mutex);
#else
    (void)xSemaphoreGive(browser->mutex);
#endif
}

static esp_err_t operation_enter(
    radio_browser_t *browser,
    bool require_initialized,
    uint64_t *cancel_generation,
    uint64_t request_id)
{
    if (browser_lock(browser) != ESP_OK) {
        return ESP_FAIL;
    }
    if (browser->destroying ||
        (require_initialized && !browser->initialized)) {
        browser_unlock(browser);
        return ESP_ERR_INVALID_STATE;
    }
    if (request_id != 0U &&
        browser->cancelled_request_id == request_id) {
        browser->cancelled_request_id = 0U;
        browser_unlock(browser);
        return RADIO_BROWSER_ERR_CANCELLED;
    }
#ifndef RADIO_BROWSER_HOST_TEST
    if (browser->active_operations == 0U) {
        (void)xSemaphoreTake(browser->idle_signal, 0U);
    }
#endif
    ++browser->active_operations;
    if (cancel_generation != NULL) {
        *cancel_generation = browser->cancel_generation;
    }
    if (request_id != 0U) {
        browser->active_request_id = request_id;
    }
    browser_unlock(browser);
    return ESP_OK;
}

static uint64_t monotonic_time_us(void)
{
#ifdef RADIO_BROWSER_HOST_TEST
    struct timespec time;
    (void)clock_gettime(CLOCK_MONOTONIC, &time);
    return (uint64_t)time.tv_sec * 1000000ULL +
           (uint64_t)time.tv_nsec / 1000ULL;
#else
    return (uint64_t)esp_timer_get_time();
#endif
}

static esp_err_t operation_status(
    radio_browser_t *browser,
    uint64_t cancel_generation,
    uint64_t deadline_us)
{
    if (browser_lock(browser) != ESP_OK) {
        return ESP_FAIL;
    }
    const bool cancelled =
        browser->destroying ||
        browser->cancel_generation != cancel_generation;
    browser_unlock(browser);
    if (cancelled) {
        return RADIO_BROWSER_ERR_CANCELLED;
    }
    return monotonic_time_us() >= deadline_us
               ? RADIO_BROWSER_ERR_DEADLINE
               : ESP_OK;
}

#ifndef RADIO_BROWSER_HOST_TEST
static esp_err_t remaining_timeout_ms(
    uint64_t deadline_us,
    uint32_t *timeout_ms)
{
    const uint64_t now_us = monotonic_time_us();
    if (now_us >= deadline_us) {
        return RADIO_BROWSER_ERR_DEADLINE;
    }
    const uint64_t remaining_us = deadline_us - now_us;
    uint64_t remaining_ms = (remaining_us + 999U) / 1000U;
    if (remaining_ms == 0U) {
        return RADIO_BROWSER_ERR_DEADLINE;
    }
    if (remaining_ms > UINT32_MAX) {
        remaining_ms = UINT32_MAX;
    }
    *timeout_ms = (uint32_t)remaining_ms;
    return ESP_OK;
}
#endif

static void operation_leave(
    radio_browser_t *browser,
    uint64_t request_id)
{
    if (browser_lock(browser) != ESP_OK) {
        return;
    }
    if (browser->active_operations > 0U) {
        --browser->active_operations;
    }
    if (request_id != 0U &&
        browser->active_request_id == request_id) {
        browser->active_request_id = 0U;
    }
    if (browser->active_operations == 0U) {
#ifdef RADIO_BROWSER_HOST_TEST
        (void)pthread_cond_broadcast(&browser->idle_signal);
#else
        (void)xSemaphoreGive(browser->idle_signal);
#endif
    }
    browser_unlock(browser);
}

#ifndef RADIO_BROWSER_HOST_TEST
static void *browser_malloc(size_t size)
{
    return heap_caps_malloc_prefer(
        size,
        2U,
        MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT,
        MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
}

static void *browser_realloc(void *memory, size_t size)
{
    return heap_caps_realloc_prefer(
        memory,
        size,
        2U,
        MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT,
        MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
}

static void browser_free(void *memory)
{
    heap_caps_free(memory);
}
#else
static __attribute__((unused)) void *browser_malloc(size_t size)
{
    return malloc(size);
}

static __attribute__((unused)) void *browser_realloc(void *memory, size_t size)
{
    return realloc(memory, size);
}

static void browser_free(void *memory)
{
    free(memory);
}
#endif

static esp_err_t http_get(
    radio_browser_t *browser,
    const char *url,
    char **body,
    size_t *length,
    int *status_code,
    uint64_t cancel_generation,
    uint64_t deadline_us)
{
#ifdef RADIO_BROWSER_HOST_TEST
    (void)browser;
    (void)url;
    (void)body;
    (void)length;
    (void)status_code;
    (void)cancel_generation;
    (void)deadline_us;
    (void)pthread_mutex_lock(&s_host_http_mutex);
    s_host_http_entered = true;
    (void)pthread_cond_broadcast(&s_host_http_condition);
    while (s_host_http_blocked) {
        (void)pthread_cond_wait(
            &s_host_http_condition,
            &s_host_http_mutex);
    }
    (void)pthread_mutex_unlock(&s_host_http_mutex);
    return ESP_ERR_NOT_SUPPORTED;
#else
    *body = NULL;
    *length = 0U;
    *status_code = 0;
    char *response = NULL;
    uint32_t request_timeout_ms = 0U;
    esp_err_t err = operation_status(
        browser,
        cancel_generation,
        deadline_us);
    if (err != ESP_OK) {
        return err;
    }
    err = remaining_timeout_ms(deadline_us, &request_timeout_ms);
    if (err != ESP_OK) {
        return err;
    }
    if (request_timeout_ms > browser->config.connection_timeout_ms) {
        request_timeout_ms = browser->config.connection_timeout_ms;
    }
    const esp_http_client_config_t config = {
        .url = url,
        .method = HTTP_METHOD_GET,
        .timeout_ms = request_timeout_ms > (uint32_t)INT_MAX
                          ? INT_MAX
                          : (int)request_timeout_ms,
        .buffer_size = 4096,
        .buffer_size_tx = 1024,
        .max_redirection_count = 2,
        .disable_auto_redirect = false,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .keep_alive_enable = false,
    };
    esp_http_client_handle_t client = esp_http_client_init(&config);
    if (client == NULL) {
        return ESP_ERR_NO_MEM;
    }
    err = esp_http_client_set_header(
        client,
        "User-Agent",
        browser->config.user_agent);
    if (err != ESP_OK) {
        (void)esp_http_client_cleanup(client);
        return err;
    }
    err = operation_status(browser, cancel_generation, deadline_us);
    if (err != ESP_OK) {
        goto cleanup;
    }
    err = esp_http_client_set_header(
        client,
        "Accept",
        "application/json");
    if (err != ESP_OK) {
        (void)esp_http_client_cleanup(client);
        return err;
    }
    err = operation_status(browser, cancel_generation, deadline_us);
    if (err != ESP_OK) {
        goto cleanup;
    }
    err = esp_http_client_set_header(
        client,
        "Content-Type",
        "application/json");
    if (err != ESP_OK) {
        (void)esp_http_client_cleanup(client);
        return err;
    }

    err = operation_status(browser, cancel_generation, deadline_us);
    if (err != ESP_OK) {
        goto cleanup;
    }
    err = esp_http_client_open(client, 0);
    if (err != ESP_OK) {
        esp_err_t status_err = operation_status(
            browser,
            cancel_generation,
            deadline_us);
        if (status_err != ESP_OK) {
            err = status_err;
        }
        (void)esp_http_client_cleanup(client);
        return err;
    }
    err = operation_status(browser, cancel_generation, deadline_us);
    if (err != ESP_OK) {
        goto cleanup;
    }
    const int64_t content_length = esp_http_client_fetch_headers(client);
    if (content_length < 0) {
        esp_err_t status_err = operation_status(
            browser,
            cancel_generation,
            deadline_us);
        err = status_err == ESP_OK ? ESP_FAIL : status_err;
        goto cleanup;
    }
    err = operation_status(browser, cancel_generation, deadline_us);
    if (err != ESP_OK) {
        goto cleanup;
    }
    if (content_length > (int64_t)browser->config.max_response_bytes) {
        err = ESP_ERR_INVALID_SIZE;
        goto cleanup;
    }
    *status_code = esp_http_client_get_status_code(client);

    const size_t max_capacity =
        (size_t)browser->config.max_response_bytes + 1U;
    size_t capacity = content_length > 0
                          ? (size_t)content_length + 1U
                          : max_capacity < 4096U ? max_capacity : 4096U;
    if (capacity > browser->config.max_response_bytes + 1U) {
        err = ESP_ERR_INVALID_SIZE;
        goto cleanup;
    }
    response = browser_malloc(capacity);
    if (response == NULL) {
        err = ESP_ERR_NO_MEM;
        goto cleanup;
    }
    size_t received = 0U;
    for (;;) {
        err = operation_status(browser, cancel_generation, deadline_us);
        if (err != ESP_OK) {
            goto cleanup;
        }
        if (content_length > 0 && received >= (size_t)content_length) {
            break;
        }
        if (received >= browser->config.max_response_bytes) {
            /*
             * Read one byte beyond the configured limit so a chunked
             * response exactly at the limit is accepted while an oversized
             * response is rejected.
             */
            char extra = '\0';
            const int extra_read = esp_http_client_read(client, &extra, 1);
            err = operation_status(browser, cancel_generation, deadline_us);
            if (err != ESP_OK) {
                goto cleanup;
            }
            if (extra_read < 0 || extra_read > 0) {
                err = ESP_ERR_INVALID_SIZE;
                goto cleanup;
            }
            break;
        }
        if (received + 1U >= capacity) {
            size_t next_capacity = capacity * 2U;
            if (next_capacity < capacity ||
                next_capacity > browser->config.max_response_bytes + 1U) {
                next_capacity = browser->config.max_response_bytes + 1U;
            }
            char *grown = browser_realloc(response, next_capacity);
            if (grown == NULL) {
                err = ESP_ERR_NO_MEM;
                goto cleanup;
            }
            response = grown;
            capacity = next_capacity;
        }
        const int read = esp_http_client_read(
            client,
            &response[received],
            (int)(capacity - received - 1U));
        if (read < 0) {
            esp_err_t status_err = operation_status(
                browser,
                cancel_generation,
                deadline_us);
            err = status_err == ESP_OK ? ESP_FAIL : status_err;
            goto cleanup;
        }
        if (read == 0) {
            break;
        }
        received += (size_t)read;
    }
    err = operation_status(browser, cancel_generation, deadline_us);
    if (err != ESP_OK) {
        goto cleanup;
    }
    response[received] = '\0';
    *body = response;
    response = NULL;
    *length = received;
    err = *status_code >= 200 && *status_code < 300
              ? ESP_OK
              : ESP_ERR_INVALID_RESPONSE;

cleanup:
    if (response != NULL) {
        browser_free(response);
    }
    (void)esp_http_client_close(client);
    (void)esp_http_client_cleanup(client);
    return err;
#endif
}

void radio_browser_config_default(radio_browser_config_t *config)
{
    if (config == NULL) {
        return;
    }
    *config = (radio_browser_config_t) {
        .connection_timeout_ms =
            RADIO_BROWSER_DEFAULT_CONNECTION_TIMEOUT_MS,
        .operation_timeout_ms =
            RADIO_BROWSER_DEFAULT_OPERATION_TIMEOUT_MS,
        .max_response_bytes = RADIO_BROWSER_MAX_RESPONSE_BYTES,
    };
    (void)snprintf(
        config->user_agent,
        sizeof(config->user_agent),
        "YZ-Internet-Radio/0.1");
}

esp_err_t radio_browser_create(
    radio_browser_t **browser,
    const radio_browser_config_t *config)
{
    if (browser == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    *browser = NULL;
    radio_browser_config_t effective;
    radio_browser_config_default(&effective);
    if (config != NULL) {
        if (config->connection_timeout_ms > 0U) {
            if (config->connection_timeout_ms >
                RADIO_BROWSER_MAX_CONNECTION_TIMEOUT_MS) {
                return ESP_ERR_INVALID_ARG;
            }
            effective.connection_timeout_ms = config->connection_timeout_ms;
        }
        if (config->operation_timeout_ms > 0U) {
            if (config->operation_timeout_ms >
                RADIO_BROWSER_MAX_OPERATION_TIMEOUT_MS) {
                return ESP_ERR_INVALID_ARG;
            }
            effective.operation_timeout_ms = config->operation_timeout_ms;
        }
        if (config->max_response_bytes > 0U &&
            config->max_response_bytes <= RADIO_BROWSER_MAX_RESPONSE_BYTES) {
            effective.max_response_bytes = config->max_response_bytes;
        }
        if (config->user_agent[0] != '\0') {
            (void)snprintf(
                effective.user_agent,
                sizeof(effective.user_agent),
                "%s",
                config->user_agent);
        }
    }
    radio_browser_t *created = calloc(1U, sizeof(*created));
    if (created == NULL) {
        return ESP_ERR_NO_MEM;
    }
#ifdef RADIO_BROWSER_HOST_TEST
    if (pthread_mutex_init(&created->mutex, NULL) != 0) {
#else
    created->mutex = xSemaphoreCreateMutex();
    if (created->mutex == NULL) {
#endif
        free(created);
        return ESP_ERR_NO_MEM;
    }
#ifdef RADIO_BROWSER_HOST_TEST
    if (pthread_cond_init(&created->idle_signal, NULL) != 0) {
        (void)pthread_mutex_destroy(&created->mutex);
        free(created);
        return ESP_ERR_NO_MEM;
    }
#else
    created->idle_signal = xSemaphoreCreateBinary();
    if (created->idle_signal == NULL) {
        vSemaphoreDelete(created->mutex);
        free(created);
        return ESP_ERR_NO_MEM;
    }
    (void)xSemaphoreGive(created->idle_signal);
#endif
    created->config = effective;
    for (size_t index = 0U;
         index < sizeof(s_default_mirrors) / sizeof(s_default_mirrors[0]);
         ++index) {
        (void)snprintf(
            created->mirrors[created->mirror_count++].url,
            sizeof(created->mirrors[0].url),
            "%s",
            s_default_mirrors[index]);
    }
    *browser = created;
    return ESP_OK;
}

esp_err_t radio_browser_initialize(radio_browser_t *browser)
{
    if (browser == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (browser_lock(browser) != ESP_OK) {
        return ESP_FAIL;
    }
    if (browser->destroying || browser->initialized) {
        browser_unlock(browser);
        return ESP_ERR_INVALID_STATE;
    }
    browser->initialized = true;
    browser_unlock(browser);
    return ESP_OK;
}

esp_err_t radio_browser_deinitialize(radio_browser_t *browser)
{
    if (browser == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (browser_lock(browser) != ESP_OK) {
        return ESP_FAIL;
    }
    if (browser->destroying) {
        browser_unlock(browser);
        return ESP_ERR_INVALID_STATE;
    }
    browser->initialized = false;
    browser_unlock(browser);
    return ESP_OK;
}

esp_err_t radio_browser_cancel(radio_browser_t *browser)
{
    if (browser == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (browser_lock(browser) != ESP_OK) {
        return ESP_FAIL;
    }
    if (browser->destroying) {
        browser_unlock(browser);
        return ESP_ERR_INVALID_STATE;
    }
    if (browser->active_operations == 0U) {
        browser_unlock(browser);
        return ESP_ERR_NOT_FOUND;
    }
    ++browser->cancel_generation;
    browser_unlock(browser);
    return ESP_OK;
}

esp_err_t radio_browser_cancel_request(
    radio_browser_t *browser,
    uint64_t request_id)
{
    if (browser == NULL || request_id == 0U) {
        return ESP_ERR_INVALID_ARG;
    }
    if (browser_lock(browser) != ESP_OK) {
        return ESP_FAIL;
    }
    if (browser->destroying) {
        browser_unlock(browser);
        return ESP_ERR_INVALID_STATE;
    }
    if (browser->active_operations == 0U ||
        browser->active_request_id != request_id) {
        browser->cancelled_request_id = request_id;
        browser_unlock(browser);
        return ESP_ERR_NOT_FOUND;
    }
    ++browser->cancel_generation;
    browser_unlock(browser);
    return ESP_OK;
}

esp_err_t radio_browser_destroy(radio_browser_t *browser)
{
    if (browser == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (browser_lock(browser) != ESP_OK) {
        return ESP_FAIL;
    }
    if (browser->destroying) {
        browser_unlock(browser);
        return ESP_ERR_INVALID_STATE;
    }
    browser->destroying = true;
    ++browser->cancel_generation;
    const bool wait_for_operations = browser->active_operations > 0U;
    browser_unlock(browser);

#ifdef RADIO_BROWSER_HOST_TEST
    if (wait_for_operations) {
        if (browser_lock(browser) != ESP_OK) {
            return ESP_FAIL;
        }
        while (browser->active_operations > 0U) {
            (void)pthread_cond_wait(&browser->idle_signal, &browser->mutex);
        }
        browser_unlock(browser);
    }
    (void)pthread_cond_destroy(&browser->idle_signal);
    (void)pthread_mutex_destroy(&browser->mutex);
#else
    if (wait_for_operations) {
        (void)xSemaphoreTake(browser->idle_signal, portMAX_DELAY);
        /*
         * operation_leave gives the idle signal before releasing the mutex.
         * Reacquire it once to ensure the last operation has fully exited.
         */
        if (browser_lock(browser) != ESP_OK) {
            return ESP_FAIL;
        }
        browser_unlock(browser);
    }
    vSemaphoreDelete(browser->idle_signal);
    vSemaphoreDelete(browser->mutex);
#endif
    free(browser);
    return ESP_OK;
}

esp_err_t radio_browser_discover(radio_browser_t *browser)
{
    if (browser == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    uint64_t cancel_generation = 0U;
    esp_err_t operation_err = operation_enter(
        browser,
        true,
        &cancel_generation,
        0U);
    if (operation_err != ESP_OK) {
        return operation_err;
    }
    const uint64_t deadline_us =
        monotonic_time_us() +
        (uint64_t)browser->config.operation_timeout_ms * 1000ULL;
    radio_browser_mirror_t current[RADIO_BROWSER_MAX_MIRRORS];
    size_t current_count = 0U;
    if (browser_lock(browser) == ESP_OK) {
        current_count = browser->mirror_count;
        memcpy(current, browser->mirrors, sizeof(current));
        browser_unlock(browser);
    } else {
        operation_leave(browser, 0U);
        return ESP_FAIL;
    }

    radio_browser_mirror_t discovered[RADIO_BROWSER_MAX_MIRRORS] = {0};
    size_t discovered_count = 0U;
    esp_err_t last_error = ESP_ERR_NOT_FOUND;
    for (size_t index = 0U; index < current_count; ++index) {
        esp_err_t err = operation_status(
            browser,
            cancel_generation,
            deadline_us);
        if (err != ESP_OK) {
            last_error = err;
            break;
        }
        char url[RADIO_BROWSER_MIRROR_URL_MAX_LEN + 32U];
        (void)snprintf(
            url,
            sizeof(url),
            "%s/json/servers",
            current[index].url);
        char *body = NULL;
        size_t length = 0U;
        int status = 0;
        err = http_get(
            browser,
            url,
            &body,
            &length,
            &status,
            cancel_generation,
            deadline_us);
        esp_err_t status_err = operation_status(
            browser,
            cancel_generation,
            deadline_us);
        if (status_err != ESP_OK) {
            err = status_err;
        }
        if (err == ESP_OK) {
            size_t parsed_count = 0U;
            err = radio_browser_codec_parse_servers(
                body,
                length,
                discovered,
                RADIO_BROWSER_MAX_MIRRORS,
                &parsed_count);
            status_err = operation_status(
                browser,
                cancel_generation,
                deadline_us);
            if (status_err != ESP_OK) {
                err = status_err;
            }
            if (err == ESP_OK && parsed_count > 0U) {
                discovered_count = parsed_count;
                for (size_t fallback = 0U;
                     fallback < current_count &&
                     discovered_count < RADIO_BROWSER_MAX_MIRRORS;
                     ++fallback) {
                    bool already_present = false;
                    for (size_t discovered_index = 0U;
                         discovered_index < discovered_count;
                         ++discovered_index) {
                        if (strcmp(
                                discovered[discovered_index].url,
                                current[fallback].url) == 0) {
                            already_present = true;
                            break;
                        }
                    }
                    if (!already_present) {
                        discovered[discovered_count++] = current[fallback];
                    }
                }
                browser_free(body);
                break;
            }
        }
        browser_free(body);
        last_error = err;
        if (err == RADIO_BROWSER_ERR_CANCELLED ||
            err == RADIO_BROWSER_ERR_DEADLINE) {
            break;
        }
        ESP_LOGW(
            TAG,
            "mirror discovery failed for %s: status=%d error=%s",
            current[index].url,
            status,
            esp_err_to_name(err));
    }
    if (discovered_count == 0U) {
        operation_leave(browser, 0U);
        return last_error;
    }
    esp_err_t status_err = operation_status(
        browser,
        cancel_generation,
        deadline_us);
    if (status_err != ESP_OK) {
        operation_leave(browser, 0U);
        return status_err;
    }
    if (browser_lock(browser) != ESP_OK) {
        operation_leave(browser, 0U);
        return ESP_FAIL;
    }
    if (browser->initialized && !browser->destroying) {
        memcpy(
            browser->mirrors,
            discovered,
            discovered_count * sizeof(discovered[0]));
        browser->mirror_count = discovered_count;
    } else {
        browser_unlock(browser);
        operation_leave(browser, 0U);
        return ESP_ERR_INVALID_STATE;
    }
    browser_unlock(browser);
    operation_leave(browser, 0U);
    return ESP_OK;
}

static esp_err_t radio_browser_search_with_deadline(
    radio_browser_t *browser,
    uint64_t request_id,
    const radio_browser_search_request_t *request,
    radio_browser_search_response_t *response,
    uint64_t deadline_us)
{
    if (browser == NULL || request == NULL || response == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    memset(response, 0, sizeof(*response));
    response->offset = request->offset;
    response->limit =
        request->limit == 0U
            ? RADIO_BROWSER_DEFAULT_LIMIT
            : request->limit > RADIO_BROWSER_MAX_RESULTS
                  ? RADIO_BROWSER_MAX_RESULTS
                  : request->limit;
    uint64_t cancel_generation = 0U;
    esp_err_t operation_err = operation_enter(
        browser,
        true,
        &cancel_generation,
        request_id);
    if (operation_err != ESP_OK) {
        response->last_error = operation_err;
        return operation_err;
    }
    radio_browser_mirror_t mirrors[RADIO_BROWSER_MAX_MIRRORS];
    size_t mirror_count = 0U;
    if (browser_lock(browser) != ESP_OK) {
        operation_leave(browser, request_id);
        response->last_error = ESP_FAIL;
        return ESP_FAIL;
    }
    mirror_count = browser->mirror_count;
    memcpy(mirrors, browser->mirrors, sizeof(mirrors));
    browser_unlock(browser);

    esp_err_t last_error = ESP_ERR_NOT_FOUND;
    for (size_t index = 0U; index < mirror_count; ++index) {
        esp_err_t status_err = operation_status(
            browser,
            cancel_generation,
            deadline_us);
        if (status_err != ESP_OK) {
            last_error = status_err;
            break;
        }
        char url[1024];
        esp_err_t err = radio_browser_codec_build_search_url(
            mirrors[index].url,
            request,
            url,
            sizeof(url));
        if (err != ESP_OK) {
            esp_err_t status_err = operation_status(
                browser,
                cancel_generation,
                deadline_us);
            if (status_err == RADIO_BROWSER_ERR_CANCELLED ||
                status_err == RADIO_BROWSER_ERR_DEADLINE) {
                last_error = status_err;
                break;
            }
            last_error = err;
            continue;
        }
        char *body = NULL;
        size_t length = 0U;
        int status = 0;
        err = http_get(
            browser,
            url,
            &body,
            &length,
            &status,
            cancel_generation,
            deadline_us);
        status_err = operation_status(
            browser,
            cancel_generation,
            deadline_us);
        if (status_err != ESP_OK) {
            err = status_err;
        }
        if (err == ESP_OK) {
            err = radio_browser_codec_parse_stations(
                body,
                length,
                response);
            status_err = operation_status(
                browser,
                cancel_generation,
                deadline_us);
            if (status_err != ESP_OK) {
                err = status_err;
            }
        }
        browser_free(body);
        if (err == ESP_OK) {
            response->last_error = ESP_OK;
            operation_leave(browser, request_id);
            return ESP_OK;
        }
        last_error = err;
        if (err == RADIO_BROWSER_ERR_CANCELLED ||
            err == RADIO_BROWSER_ERR_DEADLINE) {
            break;
        }
        ESP_LOGW(
            TAG,
            "station search failed for %s: status=%d error=%s",
            mirrors[index].url,
            status,
            esp_err_to_name(err));
    }
    response->last_error = last_error;
    operation_leave(browser, request_id);
    return last_error;
}

esp_err_t radio_browser_search(
    radio_browser_t *browser,
    const radio_browser_search_request_t *request,
    radio_browser_search_response_t *response)
{
    if (browser == NULL || request == NULL || response == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    return radio_browser_search_with_deadline(
        browser,
        0U,
        request,
        response,
        monotonic_time_us() +
            (uint64_t)browser->config.operation_timeout_ms * 1000ULL);
}

esp_err_t radio_browser_search_until(
    radio_browser_t *browser,
    const radio_browser_search_request_t *request,
    radio_browser_search_response_t *response,
    uint64_t deadline_us)
{
    if (browser == NULL || request == NULL || response == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    return radio_browser_search_with_deadline(
        browser,
        0U,
        request,
        response,
        deadline_us);
}

esp_err_t radio_browser_search_until_request(
    radio_browser_t *browser,
    uint64_t request_id,
    const radio_browser_search_request_t *request,
    radio_browser_search_response_t *response,
    uint64_t deadline_us)
{
    if (browser == NULL || request_id == 0U ||
        request == NULL || response == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    return radio_browser_search_with_deadline(
        browser,
        request_id,
        request,
        response,
        deadline_us);
}

esp_err_t radio_browser_get_mirrors(
    radio_browser_t *browser,
    radio_browser_mirror_t *mirrors,
    size_t capacity,
    size_t *count)
{
    if (browser == NULL || count == NULL ||
        (mirrors == NULL && capacity > 0U)) {
        return ESP_ERR_INVALID_ARG;
    }
    uint64_t cancel_generation = 0U;
    esp_err_t operation_err = operation_enter(
        browser,
        false,
        &cancel_generation,
        0U);
    if (operation_err != ESP_OK) {
        return operation_err;
    }
    if (browser_lock(browser) != ESP_OK) {
        operation_leave(browser, 0U);
        return ESP_FAIL;
    }
    *count = browser->mirror_count;
    if (capacity < browser->mirror_count) {
        browser_unlock(browser);
        operation_leave(browser, 0U);
        return ESP_ERR_INVALID_SIZE;
    }
    if (browser->mirror_count > 0U) {
        memcpy(
            mirrors,
            browser->mirrors,
            browser->mirror_count * sizeof(browser->mirrors[0]));
    }
    browser_unlock(browser);
    operation_leave(browser, 0U);
    return ESP_OK;
}

esp_err_t radio_browser_select_temporary(
    station_manager_t *manager,
    const radio_browser_result_t *result)
{
    if (manager == NULL || result == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    return station_manager_select_temporary(manager, &result->station);
}

esp_err_t radio_browser_promote_selected(
    station_manager_t *manager,
    station_id_t *promoted_id)
{
    if (manager == NULL || promoted_id == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    station_t selected;
    esp_err_t err = station_manager_get_selected(manager, &selected);
    if (err != ESP_OK) {
        return err;
    }
    *promoted_id = selected.id;
    return station_manager_set_favorite(manager, selected.id, true);
}
