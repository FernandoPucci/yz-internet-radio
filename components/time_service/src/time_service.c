#include "time_service/time_service.h"

#include "esp_check.h"
#include "esp_log.h"
#include "esp_netif_sntp.h"
#include "esp_sntp.h"
#include "esp_timer.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *TAG = "time_service";

#define TIME_SERVICE_VALID_YEAR 2016
#define TIME_SERVICE_INVALID_RETRY_US (500 * 1000)

typedef enum {
    TIME_SERVICE_COMMAND_NETWORK = 0,
    TIME_SERVICE_COMMAND_SYNC,
} time_service_command_type_t;

typedef struct {
    time_service_command_type_t type;
    time_service_network_event_t network_event;
    struct timeval sync_time;
} time_service_command_t;

typedef struct {
    const char *id;
    const char *posix_rule;
} time_service_timezone_entry_t;

static const time_service_timezone_entry_t s_timezone_entries[] = {
    {
        .id = "America/Sao_Paulo",
        .posix_rule = "BRT3",
    },
    {
        .id = "UTC",
        .posix_rule = "UTC0",
    },
};

struct time_service {
    time_service_config_t config;
    char timezone_id[TIME_SERVICE_TIMEZONE_ID_MAX_LEN + 1U];
    char timezone_rule[TIME_SERVICE_TIMEZONE_RULE_MAX_LEN + 1U];
    char ntp_servers[TIME_SERVICE_MAX_NTP_SERVERS][64];

    SemaphoreHandle_t mutex;
    SemaphoreHandle_t stopped;
    QueueHandle_t command_queue;
    TaskHandle_t task;

    time_service_status_t status;
    volatile bool running;
    bool initialized;
    bool task_started;
};

static time_service_t *volatile s_active_service;

static void time_service_sync_callback(struct timeval *tv)
{
    time_service_t *active = s_active_service;
    if (active == NULL || tv == NULL) {
        return;
    }
    const time_service_command_t command = {
        .type = TIME_SERVICE_COMMAND_SYNC,
        .sync_time = *tv,
    };
    (void)xQueueSend(active->command_queue, &command, 0);
}

static const time_service_timezone_entry_t *find_timezone(
    const char *timezone_id)
{
    if (timezone_id == NULL) {
        return NULL;
    }

    for (size_t index = 0;
         index < sizeof(s_timezone_entries) / sizeof(s_timezone_entries[0]);
         ++index) {
        if (strcmp(timezone_id, s_timezone_entries[index].id) == 0) {
            return &s_timezone_entries[index];
        }
    }
    return NULL;
}

static bool time_is_valid(time_t epoch_seconds)
{
    struct tm local_time;
    if (localtime_r(&epoch_seconds, &local_time) == NULL) {
        return false;
    }
    return local_time.tm_year >= (TIME_SERVICE_VALID_YEAR - 1900);
}

static esp_err_t apply_timezone_locked(
    time_service_t *service,
    const char *timezone_id)
{
    const time_service_timezone_entry_t *entry = find_timezone(timezone_id);
    if (entry == NULL) {
        return ESP_ERR_NOT_SUPPORTED;
    }

    if (setenv("TZ", entry->posix_rule, 1) != 0) {
        return ESP_FAIL;
    }
    tzset();

    snprintf(
        service->timezone_id,
        sizeof(service->timezone_id),
        "%s",
        entry->id);
    snprintf(
        service->timezone_rule,
        sizeof(service->timezone_rule),
        "%s",
        entry->posix_rule);
    ++service->status.generation;
    return ESP_OK;
}

static int64_t next_minute_monotonic_us(
    const struct timeval *now,
    const struct tm *local_time)
{
    int64_t remaining_seconds = 60 - local_time->tm_sec;
    if (remaining_seconds <= 0) {
        remaining_seconds = 60;
    }

    int64_t delay_us =
        remaining_seconds * 1000000LL - (int64_t)now->tv_usec;
    if (delay_us < 1) {
        delay_us = 1;
    }
    return esp_timer_get_time() + delay_us;
}

static void update_sync_state(
    time_service_t *service,
    const struct timeval *sync_time)
{
    if (service == NULL || sync_time == NULL) {
        return;
    }

    if (xSemaphoreTake(service->mutex, portMAX_DELAY) != pdTRUE) {
        return;
    }

    if (sync_time->tv_sec > 0 && time_is_valid(sync_time->tv_sec)) {
        service->status.has_valid_time = true;
        service->status.state = TIME_SERVICE_STATE_SYNCED;
        service->status.last_sync_timestamp_us = esp_timer_get_time();
        service->status.last_error = ESP_OK;
        ++service->status.generation;
        ESP_LOGI(TAG, "system time synchronized");
    } else if (!service->status.has_valid_time) {
        service->status.state = TIME_SERVICE_STATE_SYNC_ERROR;
        service->status.last_error = ESP_ERR_INVALID_RESPONSE;
    }

    xSemaphoreGive(service->mutex);
}

static esp_err_t start_sntp_if_needed(time_service_t *service)
{
    if (service == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    if (xSemaphoreTake(service->mutex, portMAX_DELAY) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }
    if (!service->status.network_ready) {
        xSemaphoreGive(service->mutex);
        return ESP_OK;
    }
    const bool sntp_initialized = service->status.sntp_initialized;
    const size_t server_count = service->config.ntp_server_count;
    xSemaphoreGive(service->mutex);

    if (!sntp_initialized) {
        esp_sntp_config_t config = {
            .smooth_sync = false,
            .server_from_dhcp = false,
            .wait_for_sync = false,
            .start = false,
            .sync_cb = NULL,
            .renew_servers_after_new_IP = false,
            .ip_event_to_renew = IP_EVENT_STA_GOT_IP,
            .index_of_first_server = 0,
            .num_of_servers = server_count,
        };

        for (size_t index = 0; index < server_count; ++index) {
            config.servers[index] = service->ntp_servers[index];
        }

        /*
         * The callback pointer is installed before init. esp_netif_sntp
         * invokes it only after the system clock has been updated.
         */
        s_active_service = service;
        config.sync_cb = time_service_sync_callback;

        esp_err_t err = esp_netif_sntp_init(&config);
        if (err != ESP_OK) {
            s_active_service = NULL;
            return err;
        }

        if (xSemaphoreTake(service->mutex, portMAX_DELAY) != pdTRUE) {
            esp_netif_sntp_deinit();
            s_active_service = NULL;
            return ESP_ERR_TIMEOUT;
        }
        service->status.sntp_initialized = true;
        service->status.last_error = ESP_OK;
        xSemaphoreGive(service->mutex);

        esp_sntp_set_sync_interval(service->config.sync_interval_ms);
    }

    const esp_err_t start_err = esp_netif_sntp_start();
    if (xSemaphoreTake(service->mutex, portMAX_DELAY) == pdTRUE) {
        if (start_err == ESP_OK) {
            service->status.sntp_started = true;
            if (!service->status.has_valid_time) {
                service->status.state = TIME_SERVICE_STATE_WAITING_SYNC;
            }
            service->status.last_error = ESP_OK;
        } else {
            service->status.last_error = start_err;
            if (!service->status.has_valid_time) {
                service->status.state = TIME_SERVICE_STATE_SYNC_ERROR;
            }
        }
        xSemaphoreGive(service->mutex);
    }
    return start_err;
}

static void time_service_task(void *context)
{
    time_service_t *service = (time_service_t *)context;
    time_service_command_t command;

    while (service->running) {
        if (xQueueReceive(
                service->command_queue,
                &command,
                pdMS_TO_TICKS(1000U)) != pdPASS) {
            continue;
        }

        switch (command.type) {
        case TIME_SERVICE_COMMAND_NETWORK:
            if (xSemaphoreTake(service->mutex, portMAX_DELAY) == pdTRUE) {
                service->status.network_ready =
                    command.network_event ==
                    TIME_SERVICE_NETWORK_EVENT_IPV4_ACQUIRED;
                if (service->status.network_ready &&
                    !service->status.has_valid_time) {
                    service->status.state =
                        TIME_SERVICE_STATE_WAITING_SYNC;
                }
                xSemaphoreGive(service->mutex);
            }
            if (command.network_event ==
                TIME_SERVICE_NETWORK_EVENT_IPV4_ACQUIRED) {
                (void)start_sntp_if_needed(service);
            }
            break;
        case TIME_SERVICE_COMMAND_SYNC:
            update_sync_state(service, &command.sync_time);
            break;
        default:
            break;
        }
    }

    service->task = NULL;
    xSemaphoreGive(service->stopped);
    vTaskDelete(NULL);
}

void time_service_config_default(time_service_config_t *config)
{
    if (config == NULL) {
        return;
    }

    memset(config, 0, sizeof(*config));
    config->task_stack_size = TIME_SERVICE_DEFAULT_TASK_STACK_SIZE;
    config->task_priority = TIME_SERVICE_DEFAULT_TASK_PRIORITY;
    config->command_queue_length =
        TIME_SERVICE_DEFAULT_COMMAND_QUEUE_LENGTH;
    config->sync_interval_ms = TIME_SERVICE_DEFAULT_SYNC_INTERVAL_MS;
    config->timezone_id = "America/Sao_Paulo";
    config->ntp_server_count = TIME_SERVICE_MAX_NTP_SERVERS;
    config->ntp_servers[0] = "a.ntp.br";
    config->ntp_servers[1] = "b.ntp.br";
    config->ntp_servers[2] = "c.ntp.br";
    config->ntp_servers[3] = "pool.ntp.org";
}

static esp_err_t validate_config(const time_service_config_t *config)
{
    if (config == NULL ||
        config->task_stack_size == 0U ||
        config->command_queue_length == 0U ||
        config->sync_interval_ms < 15000U ||
        config->task_priority >= configMAX_PRIORITIES ||
        config->timezone_id == NULL ||
        find_timezone(config->timezone_id) == NULL ||
        config->ntp_server_count == 0U ||
        config->ntp_server_count > TIME_SERVICE_MAX_NTP_SERVERS ||
        config->ntp_server_count > CONFIG_LWIP_SNTP_MAX_SERVERS) {
        return ESP_ERR_INVALID_ARG;
    }

    for (size_t index = 0; index < config->ntp_server_count; ++index) {
        if (config->ntp_servers[index] == NULL ||
            config->ntp_servers[index][0] == '\0') {
            return ESP_ERR_INVALID_ARG;
        }
    }
    return ESP_OK;
}

esp_err_t time_service_create(
    time_service_t **service,
    const time_service_config_t *config)
{
    ESP_RETURN_ON_FALSE(
        service != NULL && config != NULL && *service == NULL,
        ESP_ERR_INVALID_ARG,
        TAG,
        "invalid create arguments");
    ESP_RETURN_ON_ERROR(
        validate_config(config),
        TAG,
        "invalid configuration");

    time_service_t *created = calloc(1, sizeof(*created));
    ESP_RETURN_ON_FALSE(
        created != NULL,
        ESP_ERR_NO_MEM,
        TAG,
        "allocation failed");

    created->config = *config;
    created->mutex = xSemaphoreCreateMutex();
    created->stopped = xSemaphoreCreateBinary();
    created->command_queue = xQueueCreate(
        (UBaseType_t)config->command_queue_length,
        sizeof(time_service_command_t));
    if (created->mutex == NULL ||
        created->stopped == NULL ||
        created->command_queue == NULL) {
        if (created->command_queue != NULL) {
            vQueueDelete(created->command_queue);
        }
        if (created->stopped != NULL) {
            vSemaphoreDelete(created->stopped);
        }
        if (created->mutex != NULL) {
            vSemaphoreDelete(created->mutex);
        }
        free(created);
        return ESP_ERR_NO_MEM;
    }

    for (size_t index = 0; index < config->ntp_server_count; ++index) {
        snprintf(
            created->ntp_servers[index],
            sizeof(created->ntp_servers[index]),
            "%s",
            config->ntp_servers[index]);
    }

    created->status.state = TIME_SERVICE_STATE_NOT_INITIALIZED;
    created->status.last_error = ESP_OK;
    *service = created;
    return ESP_OK;
}

esp_err_t time_service_initialize(time_service_t *service)
{
    ESP_RETURN_ON_FALSE(
        service != NULL,
        ESP_ERR_INVALID_ARG,
        TAG,
        "service is null");

    if (xSemaphoreTake(service->mutex, portMAX_DELAY) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }
    if (service->initialized) {
        xSemaphoreGive(service->mutex);
        return ESP_ERR_INVALID_STATE;
    }
    esp_err_t err = apply_timezone_locked(
        service,
        service->config.timezone_id);
    if (err == ESP_OK) {
        service->initialized = true;
        service->status.state = TIME_SERVICE_STATE_WAITING_SYNC;
    }
    xSemaphoreGive(service->mutex);
    return err;
}

esp_err_t time_service_start(time_service_t *service)
{
    ESP_RETURN_ON_FALSE(
        service != NULL,
        ESP_ERR_INVALID_ARG,
        TAG,
        "service is null");
    if (xSemaphoreTake(service->mutex, portMAX_DELAY) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }
    if (!service->initialized || service->task_started) {
        xSemaphoreGive(service->mutex);
        return ESP_ERR_INVALID_STATE;
    }
    xSemaphoreTake(service->stopped, 0);
    service->running = true;
    xSemaphoreGive(service->mutex);

    if (xTaskCreate(
            time_service_task,
            "time_service",
            service->config.task_stack_size,
            service,
            service->config.task_priority,
            &service->task) != pdPASS) {
        service->running = false;
        return ESP_ERR_NO_MEM;
    }
    service->task_started = true;
    return ESP_OK;
}

esp_err_t time_service_notify_network_event(
    time_service_t *service,
    time_service_network_event_t event)
{
    ESP_RETURN_ON_FALSE(
        service != NULL,
        ESP_ERR_INVALID_ARG,
        TAG,
        "service is null");
    const time_service_command_t command = {
        .type = TIME_SERVICE_COMMAND_NETWORK,
        .network_event = event,
    };
    return xQueueSend(service->command_queue, &command, 0) == pdPASS
               ? ESP_OK
               : ESP_ERR_TIMEOUT;
}

esp_err_t time_service_set_timezone(
    time_service_t *service,
    const char *timezone_id)
{
    ESP_RETURN_ON_FALSE(
        service != NULL && timezone_id != NULL,
        ESP_ERR_INVALID_ARG,
        TAG,
        "invalid timezone arguments");
    if (xSemaphoreTake(service->mutex, portMAX_DELAY) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }
    const esp_err_t err = apply_timezone_locked(service, timezone_id);
    xSemaphoreGive(service->mutex);
    return err;
}

esp_err_t time_service_get_timezone(
    time_service_t *service,
    char *timezone_id,
    size_t capacity)
{
    ESP_RETURN_ON_FALSE(
        service != NULL && timezone_id != NULL && capacity > 0U,
        ESP_ERR_INVALID_ARG,
        TAG,
        "invalid timezone output");
    if (xSemaphoreTake(service->mutex, portMAX_DELAY) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }
    const int result = snprintf(
        timezone_id,
        capacity,
        "%s",
        service->timezone_id);
    xSemaphoreGive(service->mutex);
    return result >= 0 && (size_t)result < capacity
               ? ESP_OK
               : ESP_ERR_INVALID_SIZE;
}

esp_err_t time_service_get_status(
    time_service_t *service,
    time_service_status_t *status)
{
    ESP_RETURN_ON_FALSE(
        service != NULL && status != NULL,
        ESP_ERR_INVALID_ARG,
        TAG,
        "invalid status arguments");
    if (xSemaphoreTake(service->mutex, portMAX_DELAY) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }
    *status = service->status;
    xSemaphoreGive(service->mutex);
    return ESP_OK;
}

esp_err_t time_service_get_clock_snapshot(
    time_service_t *service,
    time_service_clock_snapshot_t *snapshot)
{
    ESP_RETURN_ON_FALSE(
        service != NULL && snapshot != NULL,
        ESP_ERR_INVALID_ARG,
        TAG,
        "invalid snapshot arguments");
    if (xSemaphoreTake(service->mutex, portMAX_DELAY) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }

    memset(snapshot, 0, sizeof(*snapshot));
    snapshot->generation = service->status.generation;
    struct timeval now;
    gettimeofday(&now, NULL);
    snapshot->epoch_seconds = now.tv_sec;

    if (service->status.has_valid_time &&
        localtime_r(&snapshot->epoch_seconds, &snapshot->local_time) != NULL &&
        strftime(
            snapshot->text,
            sizeof(snapshot->text),
            "%H:%M",
            &snapshot->local_time) == 5U) {
        snapshot->valid = true;
        snapshot->next_minute_monotonic_us =
            next_minute_monotonic_us(&now, &snapshot->local_time);
    } else {
        snprintf(snapshot->text, sizeof(snapshot->text), "--:--");
        snapshot->next_minute_monotonic_us =
            esp_timer_get_time() + TIME_SERVICE_INVALID_RETRY_US;
    }

    xSemaphoreGive(service->mutex);
    return ESP_OK;
}

esp_err_t time_service_stop(time_service_t *service)
{
    ESP_RETURN_ON_FALSE(
        service != NULL,
        ESP_ERR_INVALID_ARG,
        TAG,
        "service is null");
    if (!service->task_started) {
        return ESP_OK;
    }

    service->running = false;
    if (service->task != NULL) {
        xTaskAbortDelay(service->task);
    }
    if (xSemaphoreTake(service->stopped, pdMS_TO_TICKS(1000U)) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }
    service->task_started = false;
    return ESP_OK;
}

esp_err_t time_service_deinitialize(time_service_t *service)
{
    ESP_RETURN_ON_FALSE(
        service != NULL,
        ESP_ERR_INVALID_ARG,
        TAG,
        "service is null");
    if (service->task_started) {
        return ESP_ERR_INVALID_STATE;
    }
    if (!service->initialized) {
        return ESP_OK;
    }

    if (service->status.sntp_initialized) {
        /*
         * Prevent a late SNTP callback from dereferencing the service while
         * esp_netif tears down its worker.
         */
        s_active_service = NULL;
        esp_netif_sntp_deinit();
    }
    if (xSemaphoreTake(service->mutex, portMAX_DELAY) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }
    service->status.sntp_initialized = false;
    service->status.sntp_started = false;
    service->initialized = false;
    service->status.state = TIME_SERVICE_STATE_NOT_INITIALIZED;
    xSemaphoreGive(service->mutex);
    return ESP_OK;
}

esp_err_t time_service_destroy(time_service_t *service)
{
    ESP_RETURN_ON_FALSE(
        service != NULL,
        ESP_ERR_INVALID_ARG,
        TAG,
        "service is null");
    esp_err_t err = time_service_stop(service);
    if (err != ESP_OK) {
        return err;
    }
    err = time_service_deinitialize(service);
    if (err != ESP_OK) {
        return err;
    }
    vQueueDelete(service->command_queue);
    vSemaphoreDelete(service->stopped);
    vSemaphoreDelete(service->mutex);
    free(service);
    return ESP_OK;
}
