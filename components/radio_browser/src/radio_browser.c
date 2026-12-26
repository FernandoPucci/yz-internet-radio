#include "radio_browser/radio_browser.h"

#ifndef RADIO_BROWSER_HOST_TEST
#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "esp_log.h"
#else
#define ESP_LOGW(tag, format, ...) ((void)(tag), (void)(format))
#endif
#include "radio_browser_codec.h"
#include "radio_browser_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *TAG = "radio_browser";

static const char *const s_default_mirrors[] = {
    "https://de1.api.radio-browser.info",
    "https://at1.api.radio-browser.info",
    "https://nl1.api.radio-browser.info",
};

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

static esp_err_t http_get(
    radio_browser_t *browser,
    const char *url,
    char **body,
    size_t *length,
    int *status_code)
{
#ifdef RADIO_BROWSER_HOST_TEST
    (void)browser;
    (void)url;
    (void)body;
    (void)length;
    (void)status_code;
    return ESP_ERR_NOT_SUPPORTED;
#else
    *body = NULL;
    *length = 0U;
    *status_code = 0;
    const esp_http_client_config_t config = {
        .url = url,
        .method = HTTP_METHOD_GET,
        .timeout_ms = (int)browser->config.connection_timeout_ms,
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
    esp_err_t err = esp_http_client_set_header(
        client,
        "User-Agent",
        browser->config.user_agent);
    if (err != ESP_OK) {
        (void)esp_http_client_cleanup(client);
        return err;
    }
    err = esp_http_client_set_header(
        client,
        "Accept",
        "application/json");
    if (err != ESP_OK) {
        (void)esp_http_client_cleanup(client);
        return err;
    }

    err = esp_http_client_open(client, 0);
    if (err != ESP_OK) {
        (void)esp_http_client_cleanup(client);
        return err;
    }
    const int64_t content_length = esp_http_client_fetch_headers(client);
    if (content_length > (int64_t)browser->config.max_response_bytes) {
        err = ESP_ERR_INVALID_SIZE;
        goto cleanup;
    }
    *status_code = esp_http_client_get_status_code(client);

    size_t capacity = content_length > 0
                          ? (size_t)content_length + 1U
                          : 4096U;
    if (capacity > browser->config.max_response_bytes + 1U) {
        err = ESP_ERR_INVALID_SIZE;
        goto cleanup;
    }
    char *response = malloc(capacity);
    if (response == NULL) {
        err = ESP_ERR_NO_MEM;
        goto cleanup;
    }
    size_t received = 0U;
    for (;;) {
        if (received + 1U >= capacity) {
            if (capacity >= browser->config.max_response_bytes + 1U) {
                free(response);
                err = ESP_ERR_INVALID_SIZE;
                goto cleanup;
            }
            size_t next_capacity = capacity * 2U;
            if (next_capacity < capacity ||
                next_capacity > browser->config.max_response_bytes + 1U) {
                next_capacity = browser->config.max_response_bytes + 1U;
            }
            char *grown = realloc(response, next_capacity);
            if (grown == NULL) {
                free(response);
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
            free(response);
            err = ESP_FAIL;
            goto cleanup;
        }
        if (read == 0) {
            break;
        }
        received += (size_t)read;
    }
    response[received] = '\0';
    *body = response;
    *length = received;
    err = *status_code >= 200 && *status_code < 300
              ? ESP_OK
              : ESP_ERR_INVALID_RESPONSE;

cleanup:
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
        .connection_timeout_ms = 10000U,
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
            effective.connection_timeout_ms =
                config->connection_timeout_ms;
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
    if (browser->initialized) {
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
    browser->initialized = false;
    browser_unlock(browser);
    return ESP_OK;
}

esp_err_t radio_browser_destroy(radio_browser_t *browser)
{
    if (browser == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
#ifdef RADIO_BROWSER_HOST_TEST
    (void)pthread_mutex_destroy(&browser->mutex);
#else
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
    if (browser_lock(browser) != ESP_OK) {
        return ESP_FAIL;
    }
    const bool initialized = browser->initialized;
    radio_browser_mirror_t current[RADIO_BROWSER_MAX_MIRRORS];
    const size_t current_count = browser->mirror_count;
    memcpy(current, browser->mirrors, sizeof(current));
    browser_unlock(browser);
    if (!initialized) {
        return ESP_ERR_INVALID_STATE;
    }

    radio_browser_mirror_t discovered[RADIO_BROWSER_MAX_MIRRORS] = {0};
    size_t discovered_count = 0U;
    esp_err_t last_error = ESP_ERR_NOT_FOUND;
    for (size_t index = 0U; index < current_count; ++index) {
        char url[RADIO_BROWSER_MIRROR_URL_MAX_LEN + 32U];
        (void)snprintf(
            url,
            sizeof(url),
            "%s/json/servers",
            current[index].url);
        char *body = NULL;
        size_t length = 0U;
        int status = 0;
        esp_err_t err = http_get(
            browser,
            url,
            &body,
            &length,
            &status);
        if (err == ESP_OK) {
            size_t parsed_count = 0U;
            err = radio_browser_codec_parse_servers(
                body,
                length,
                discovered,
                RADIO_BROWSER_MAX_MIRRORS,
                &parsed_count);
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
                free(body);
                break;
            }
        }
        free(body);
        last_error = err;
        ESP_LOGW(
            TAG,
            "mirror discovery failed for %s: status=%d error=%s",
            current[index].url,
            status,
            esp_err_to_name(err));
    }
    if (discovered_count == 0U) {
        return last_error;
    }
    if (browser_lock(browser) != ESP_OK) {
        return ESP_FAIL;
    }
    memcpy(
        browser->mirrors,
        discovered,
        discovered_count * sizeof(discovered[0]));
    browser->mirror_count = discovered_count;
    browser_unlock(browser);
    return ESP_OK;
}

esp_err_t radio_browser_search(
    radio_browser_t *browser,
    const radio_browser_search_request_t *request,
    radio_browser_search_response_t *response)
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
    if (browser_lock(browser) != ESP_OK) {
        return ESP_FAIL;
    }
    const bool initialized = browser->initialized;
    radio_browser_mirror_t mirrors[RADIO_BROWSER_MAX_MIRRORS];
    const size_t mirror_count = browser->mirror_count;
    memcpy(mirrors, browser->mirrors, sizeof(mirrors));
    browser_unlock(browser);
    if (!initialized) {
        response->last_error = ESP_ERR_INVALID_STATE;
        return response->last_error;
    }

    esp_err_t last_error = ESP_ERR_NOT_FOUND;
    for (size_t index = 0U; index < mirror_count; ++index) {
        char url[1024];
        esp_err_t err = radio_browser_codec_build_search_url(
            mirrors[index].url,
            request,
            url,
            sizeof(url));
        if (err != ESP_OK) {
            last_error = err;
            continue;
        }
        char *body = NULL;
        size_t length = 0U;
        int status = 0;
        err = http_get(browser, url, &body, &length, &status);
        if (err == ESP_OK) {
            err = radio_browser_codec_parse_stations(
                body,
                length,
                response);
        }
        free(body);
        if (err == ESP_OK) {
            response->last_error = ESP_OK;
            return ESP_OK;
        }
        last_error = err;
        ESP_LOGW(
            TAG,
            "station search failed for %s: status=%d error=%s",
            mirrors[index].url,
            status,
            esp_err_to_name(err));
    }
    response->last_error = last_error;
    return last_error;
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
    if (browser_lock(browser) != ESP_OK) {
        return ESP_FAIL;
    }
    *count = browser->mirror_count;
    if (capacity < browser->mirror_count) {
        browser_unlock(browser);
        return ESP_ERR_INVALID_SIZE;
    }
    if (browser->mirror_count > 0U) {
        memcpy(
            mirrors,
            browser->mirrors,
            browser->mirror_count * sizeof(browser->mirrors[0]));
    }
    browser_unlock(browser);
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
