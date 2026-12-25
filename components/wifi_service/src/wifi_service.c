#include "wifi_service/wifi_service.h"

#include "config_manager/config_manager.h"
#include "config_manager/config_manager_credentials.h"
#include "esp_event.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_netif_defaults.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "esp_wifi_default.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include <limits.h>
#include <stdlib.h>
#include <string.h>

static const char *TAG = "wifi_service";

#define WIFI_SERVICE_CRITICAL_FALLBACK_CAPACITY 8U
#define WIFI_SERVICE_MAX_COALESCED_EVENT_SIZE 1U
#define WIFI_SERVICE_RSSI_REFRESH_INTERVAL_MS 1000U

typedef enum {
    WIFI_SERVICE_LIFECYCLE_CREATED = 0,
    WIFI_SERVICE_LIFECYCLE_INITIALIZING,
    WIFI_SERVICE_LIFECYCLE_INITIALIZED,
    WIFI_SERVICE_LIFECYCLE_STARTING,
    WIFI_SERVICE_LIFECYCLE_STARTED,
    WIFI_SERVICE_LIFECYCLE_STOPPING,
    WIFI_SERVICE_LIFECYCLE_STOPPED,
    WIFI_SERVICE_LIFECYCLE_ROLLBACK_PENDING,
    WIFI_SERVICE_LIFECYCLE_DEINITIALIZING,
    WIFI_SERVICE_LIFECYCLE_DEINITIALIZED,
} wifi_service_lifecycle_t;

typedef enum {
    WIFI_SERVICE_DRIVER_NOT_INITIALIZED = 0,
    WIFI_SERVICE_DRIVER_INITIALIZED,
    WIFI_SERVICE_DRIVER_STARTING,
    WIFI_SERVICE_DRIVER_STARTED,
    WIFI_SERVICE_DRIVER_STOPPING,
    WIFI_SERVICE_DRIVER_STOPPED_INITIALIZED,
    WIFI_SERVICE_DRIVER_DEINITIALIZING,
    WIFI_SERVICE_DRIVER_UNKNOWN,
} wifi_service_driver_state_t;

typedef enum {
    WIFI_SERVICE_COMMAND_CONNECT = 0,
    WIFI_SERVICE_COMMAND_DISCONNECT,
    WIFI_SERVICE_COMMAND_PROFILE_CHANGE,
    WIFI_SERVICE_COMMAND_START_SOFTAP,
    WIFI_SERVICE_COMMAND_STOP_SOFTAP,
} wifi_service_command_type_t;

typedef struct {
    wifi_service_command_type_t type;
    uint32_t profile_id;
    size_t softap_slot;
} wifi_service_command_t;

typedef enum {
    WIFI_SERVICE_INTERNAL_WIFI_EVENT = 0,
    WIFI_SERVICE_INTERNAL_IP_EVENT,
} wifi_service_internal_event_kind_t;

typedef struct {
    wifi_service_internal_event_kind_t kind;
    int32_t event_id;
    uint16_t driver_reason;
    bool has_ipv4;
    uint8_t ipv4[4];
    bool has_station_info;
    uint8_t ssid[WIFI_SERVICE_SSID_MAX_LEN];
    uint8_t ssid_len;
    bool rssi_valid;
    int8_t rssi;
    bool ip_changed;
    uint32_t generation;
    uint64_t sequence;
} wifi_service_internal_event_t;

typedef struct {
    bool in_use;
    wifi_service_softap_config_t config;
} wifi_service_softap_request_t;

typedef struct {
    uint32_t command_queue_overflow_count;
    uint32_t internal_event_overflow_count;
    uint32_t coalesced_event_count;
    bool critical_event_fallback_overflow;
    uint32_t critical_event_fallback_overflow_count;
    wifi_service_event_type_t critical_event_last_type;
    uint64_t critical_event_last_sequence;
    uint16_t critical_event_last_driver_reason;
} wifi_service_diagnostics_t;

struct wifi_service {
    wifi_service_config_t config;
    wifi_service_lifecycle_t lifecycle;

    SemaphoreHandle_t state_mutex;
    SemaphoreHandle_t callback_mutex;
    SemaphoreHandle_t driver_mutex;
    SemaphoreHandle_t stop_done;
    SemaphoreHandle_t deinitialize_done;
    SemaphoreHandle_t rollback_done;
    SemaphoreHandle_t worker_done;
    QueueHandle_t command_queue;
    QueueHandle_t internal_event_queue;
    TaskHandle_t task;

    wifi_service_status_t status;
    bool callback_enabled;
    volatile bool stop_requested;
    volatile bool accept_driver_events;
    volatile uint32_t event_generation;

    esp_netif_t *station_netif;
    esp_netif_t *softap_netif;
    bool netif_global_available;
    bool event_loop_owned;
    bool station_handlers_owned;
    bool softap_handlers_owned;
    bool wifi_handler_registered;
    bool ip_handler_registered;
    bool service_handlers_registered;
    bool initialization_cleanup_pending;
    bool deinitialization_cleanup_pending;
    esp_event_handler_instance_t wifi_handler_instance;
    esp_event_handler_instance_t ip_handler_instance;
    bool driver_initialized;
    bool driver_started;
    wifi_service_driver_state_t driver_state;
    bool start_transaction_pending;
    bool start_attempted;
    bool rollback_requested;
    bool rollback_deinit_required;
    bool deinitialize_requested;
    bool deinitialize_operation_complete;
    bool worker_exit_requested;
    esp_err_t stop_result;
    esp_err_t rollback_result;
    esp_err_t deinitialize_result;
    volatile uint32_t handlers_in_flight;
    bool connection_requested;
    bool retry_pending;
    bool reconnecting_attempt;
    size_t retry_profile_index;
    size_t retry_profile_count;
    uint8_t retry_attempts_for_profile;
    uint32_t retry_backoff_ms;
    TickType_t retry_deadline;
    TickType_t profile_attempt_deadline;
    bool station_disconnect_pending;
    bool connect_deferred_after_disconnect;
    bool ignore_next_station_disconnect_event;
    TickType_t station_disconnect_deadline;

    wifi_service_softap_request_t *softap_requests;
    size_t softap_request_count;

    portMUX_TYPE event_mux;
    wifi_service_internal_event_t critical_fallback[
        WIFI_SERVICE_CRITICAL_FALLBACK_CAPACITY];
    size_t critical_fallback_head;
    size_t critical_fallback_tail;
    size_t critical_fallback_count;
    wifi_service_internal_event_t coalesced_event;
    bool coalesced_event_valid;
    uint64_t next_event_sequence;

    wifi_service_diagnostics_t diagnostics;
    bool critical_overflow_reported;
};

esp_err_t wifi_service_stop(wifi_service_t *service);
static TickType_t remaining_ticks(TickType_t deadline);
static TickType_t stop_deadline(wifi_service_t *service);
static void drain_binary_semaphore(SemaphoreHandle_t semaphore);
static esp_err_t wait_for_deinitialize_completion(
    wifi_service_t *service,
    TickType_t deadline);
static esp_err_t wait_for_worker_done(
    wifi_service_t *service,
    TickType_t deadline);
static esp_err_t perform_driver_stop(
    wifi_service_t *service,
    TickType_t deadline);
static esp_err_t perform_driver_deinitialize(
    wifi_service_t *service,
    TickType_t deadline);
static void notify_service_task(wifi_service_t *service);
static void lock_driver(wifi_service_t *service);
static void unlock_driver(wifi_service_t *service);
static void schedule_connection_retry(wifi_service_t *service);
static esp_err_t connect_selected_profile(
    wifi_service_t *service,
    size_t profile_index,
    bool reconnecting);
static void handle_connection_attempt_failure(
    wifi_service_t *service,
    esp_err_t error);
static void process_connection_retry(wifi_service_t *service);
static bool connection_attempt_timed_out(wifi_service_t *service);
static void begin_connection_request(wifi_service_t *service);
static void complete_requested_disconnect(
    wifi_service_t *service,
    esp_err_t error);

static TickType_t milliseconds_to_ticks(uint32_t milliseconds)
{
    TickType_t ticks = pdMS_TO_TICKS(milliseconds);
    return ticks == 0 ? 1 : ticks;
}

static int64_t now_us(void)
{
    return esp_timer_get_time();
}

static bool lifecycle_is_initialized(
    wifi_service_lifecycle_t lifecycle)
{
    return lifecycle == WIFI_SERVICE_LIFECYCLE_INITIALIZED ||
           lifecycle == WIFI_SERVICE_LIFECYCLE_STARTED ||
           lifecycle == WIFI_SERVICE_LIFECYCLE_STARTING ||
           lifecycle == WIFI_SERVICE_LIFECYCLE_STOPPING ||
           lifecycle == WIFI_SERVICE_LIFECYCLE_STOPPED;
}

static bool lifecycle_is_started(
    wifi_service_lifecycle_t lifecycle)
{
    return lifecycle == WIFI_SERVICE_LIFECYCLE_STARTED;
}

static bool critical_overflow_is_set(wifi_service_t *service)
{
    bool overflow;
    portENTER_CRITICAL(&service->event_mux);
    overflow = service->diagnostics.critical_event_fallback_overflow;
    portEXIT_CRITICAL(&service->event_mux);
    return overflow;
}

static uint32_t current_event_generation(wifi_service_t *service)
{
    uint32_t generation;
    portENTER_CRITICAL(&service->event_mux);
    generation = service->event_generation;
    portEXIT_CRITICAL(&service->event_mux);
    return generation;
}

static uint64_t next_event_sequence(wifi_service_t *service)
{
    uint64_t sequence;
    portENTER_CRITICAL(&service->event_mux);
    sequence = ++service->next_event_sequence;
    portEXIT_CRITICAL(&service->event_mux);
    return sequence;
}

static void secure_clear(void *buffer, size_t size)
{
    volatile uint8_t *bytes = (volatile uint8_t *)buffer;
    while (size-- > 0U) {
        *bytes++ = 0U;
    }
}

static esp_err_t validate_config(const wifi_service_config_t *config)
{
    const uint32_t max_queue_length =
        (uint32_t)(UBaseType_t)(-1);

    if (config == NULL ||
        config->task_stack_size == 0U ||
        config->command_queue_length == 0U ||
        config->internal_event_queue_length == 0U ||
        config->cooperative_stop_timeout_ms == 0U ||
        config->initial_backoff_ms == 0U ||
        config->maximum_backoff_ms == 0U ||
        config->scan_timeout_ms == 0U ||
        config->profile_attempt_timeout_ms == 0U ||
        config->maximum_attempts_per_profile == 0U ||
        strnlen(
            config->station_hostname,
            sizeof(config->station_hostname)) >
            WIFI_SERVICE_HOSTNAME_MAX_LEN ||
        config->maximum_backoff_ms < config->initial_backoff_ms ||
        config->task_priority >= configMAX_PRIORITIES ||
        config->command_queue_length > max_queue_length ||
        config->internal_event_queue_length > max_queue_length) {
        return ESP_ERR_INVALID_ARG;
    }
    return ESP_OK;
}

static void reset_status(wifi_service_t *service)
{
    memset(&service->status, 0, sizeof(service->status));
    service->status.state = WIFI_SERVICE_STATE_UNINITIALIZED;
    service->status.interface_state =
        WIFI_SERVICE_INTERFACE_UNINITIALIZED;
    service->status.mode = WIFI_SERVICE_MODE_OFF;
    service->status.station_link = WIFI_SERVICE_LINK_DOWN;
    service->status.station_ipv4 = WIFI_SERVICE_IPV4_NONE;
    service->status.softap_state = WIFI_SERVICE_SOFTAP_INACTIVE;
    service->status.last_disconnect_reason =
        WIFI_SERVICE_DISCONNECT_REASON_NONE;
    service->status.critical_event_last_type =
        WIFI_SERVICE_EVENT_ERROR;
}

static void log_memory(const char *operation)
{
    ESP_LOGI(
        TAG,
        "%s: free_heap=%u largest_block=%u",
        operation,
        (unsigned)esp_get_free_heap_size(),
        (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_8BIT));
}

void wifi_service_config_default(wifi_service_config_t *config)
{
    if (config == NULL) {
        return;
    }

    memset(config, 0, sizeof(*config));
    config->task_stack_size = WIFI_SERVICE_DEFAULT_TASK_STACK_SIZE;
    config->task_priority = WIFI_SERVICE_DEFAULT_TASK_PRIORITY;
    config->command_queue_length = WIFI_SERVICE_DEFAULT_COMMAND_QUEUE_LENGTH;
    config->internal_event_queue_length =
        WIFI_SERVICE_DEFAULT_INTERNAL_EVENT_QUEUE_LENGTH;
    config->cooperative_stop_timeout_ms =
        WIFI_SERVICE_DEFAULT_STOP_TIMEOUT_MS;
    config->initial_backoff_ms = WIFI_SERVICE_DEFAULT_INITIAL_BACKOFF_MS;
    config->maximum_backoff_ms = WIFI_SERVICE_DEFAULT_MAXIMUM_BACKOFF_MS;
    config->scan_timeout_ms = WIFI_SERVICE_DEFAULT_SCAN_TIMEOUT_MS;
    config->profile_attempt_timeout_ms =
        WIFI_SERVICE_DEFAULT_PROFILE_ATTEMPT_TIMEOUT_MS;
    config->maximum_attempts_per_profile =
        WIFI_SERVICE_DEFAULT_MAXIMUM_ATTEMPTS_PER_PROFILE;
}

esp_err_t wifi_service_create(
    wifi_service_t **service,
    const wifi_service_config_t *config)
{
    if (service == NULL || config == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (*service != NULL) {
        return ESP_ERR_INVALID_STATE;
    }

    esp_err_t err = validate_config(config);
    if (err != ESP_OK) {
        return err;
    }

    wifi_service_t *created = calloc(1, sizeof(*created));
    if (created == NULL) {
        return ESP_ERR_NO_MEM;
    }

    created->config = *config;
    created->lifecycle = WIFI_SERVICE_LIFECYCLE_CREATED;
    created->event_mux = (portMUX_TYPE)portMUX_INITIALIZER_UNLOCKED;
    created->softap_request_count = config->command_queue_length;
    reset_status(created);

    created->state_mutex = xSemaphoreCreateMutex();
    created->callback_mutex = xSemaphoreCreateMutex();
    created->driver_mutex = xSemaphoreCreateMutex();
    created->stop_done = xSemaphoreCreateBinary();
    created->deinitialize_done = xSemaphoreCreateBinary();
    created->rollback_done = xSemaphoreCreateBinary();
    created->worker_done = xSemaphoreCreateBinary();
    created->command_queue = xQueueCreate(
        (UBaseType_t)config->command_queue_length,
        sizeof(wifi_service_command_t));
    created->internal_event_queue = xQueueCreate(
        (UBaseType_t)config->internal_event_queue_length,
        sizeof(wifi_service_internal_event_t));
    created->softap_requests = calloc(
        created->softap_request_count,
        sizeof(*created->softap_requests));

    if (created->state_mutex == NULL ||
        created->callback_mutex == NULL ||
        created->driver_mutex == NULL ||
        created->stop_done == NULL ||
        created->deinitialize_done == NULL ||
        created->rollback_done == NULL ||
        created->worker_done == NULL ||
        created->command_queue == NULL ||
        created->internal_event_queue == NULL ||
        created->softap_requests == NULL) {
        if (created->softap_requests != NULL) {
            free(created->softap_requests);
        }
        if (created->internal_event_queue != NULL) {
            vQueueDelete(created->internal_event_queue);
        }
        if (created->command_queue != NULL) {
            vQueueDelete(created->command_queue);
        }
        if (created->stop_done != NULL) {
            vSemaphoreDelete(created->stop_done);
        }
        if (created->deinitialize_done != NULL) {
            vSemaphoreDelete(created->deinitialize_done);
        }
        if (created->rollback_done != NULL) {
            vSemaphoreDelete(created->rollback_done);
        }
        if (created->worker_done != NULL) {
            vSemaphoreDelete(created->worker_done);
        }
        if (created->callback_mutex != NULL) {
            vSemaphoreDelete(created->callback_mutex);
        }
        if (created->driver_mutex != NULL) {
            vSemaphoreDelete(created->driver_mutex);
        }
        if (created->state_mutex != NULL) {
            vSemaphoreDelete(created->state_mutex);
        }
        free(created);
        return ESP_ERR_NO_MEM;
    }

    created->status.last_error = ESP_OK;
    created->driver_state = WIFI_SERVICE_DRIVER_NOT_INITIALIZED;
    created->stop_result = ESP_OK;
    created->rollback_result = ESP_OK;
    created->deinitialize_result = ESP_OK;
    *service = created;
    ESP_LOGI(TAG, "service created");
    log_memory("create");
    return ESP_OK;
}

static esp_err_t destroy_interfaces(wifi_service_t *service)
{
    esp_err_t first_error = ESP_OK;

    if (service->station_netif != NULL) {
        if (service->station_handlers_owned) {
            esp_err_t err = esp_wifi_clear_default_wifi_driver_and_handlers(
                service->station_netif);
            if (err != ESP_OK) {
                first_error = err;
            } else {
                service->station_handlers_owned = false;
            }
        }
        if (!service->station_handlers_owned) {
            esp_netif_destroy(service->station_netif);
            service->station_netif = NULL;
        }
    }
    if (service->softap_netif != NULL) {
        if (service->softap_handlers_owned) {
            esp_err_t err = esp_wifi_clear_default_wifi_driver_and_handlers(
                service->softap_netif);
            if (err != ESP_OK) {
                if (first_error == ESP_OK) {
                    first_error = err;
                }
            } else {
                service->softap_handlers_owned = false;
            }
        }
        if (!service->softap_handlers_owned) {
            esp_netif_destroy(service->softap_netif);
            service->softap_netif = NULL;
        }
    }
    return first_error;
}

static esp_err_t create_interfaces(wifi_service_t *service)
{
    esp_netif_inherent_config_t station_config =
        ESP_NETIF_INHERENT_DEFAULT_WIFI_STA();
    service->station_netif = esp_netif_create_wifi(
        WIFI_IF_STA,
        &station_config);
    if (service->station_netif == NULL) {
        return ESP_ERR_NO_MEM;
    }

    esp_err_t err = ESP_OK;
    if (service->config.station_hostname[0] != '\0') {
        err = esp_netif_set_hostname(
            service->station_netif,
            service->config.station_hostname);
        if (err != ESP_OK) {
            return err;
        }
    }

    err = esp_netif_attach_wifi_station(service->station_netif);
    if (err != ESP_OK) {
        return err;
    }
    err = esp_wifi_set_default_wifi_sta_handlers();
    if (err != ESP_OK) {
        return err;
    }
    service->station_handlers_owned = true;

#ifdef CONFIG_ESP_WIFI_SOFTAP_SUPPORT
    esp_netif_inherent_config_t softap_config =
        ESP_NETIF_INHERENT_DEFAULT_WIFI_AP();
    service->softap_netif = esp_netif_create_wifi(
        WIFI_IF_AP,
        &softap_config);
    if (service->softap_netif == NULL) {
        return ESP_ERR_NO_MEM;
    }

    err = esp_netif_attach_wifi_ap(service->softap_netif);
    if (err != ESP_OK) {
        return err;
    }
    err = esp_wifi_set_default_wifi_ap_handlers();
    if (err != ESP_OK) {
        return err;
    }
    service->softap_handlers_owned = true;
#else
    return ESP_ERR_NOT_SUPPORTED;
#endif

    err = esp_netif_set_default_netif(service->station_netif);
    if (err != ESP_OK) {
        return err;
    }
    return ESP_OK;
}

static void wifi_service_event_handler(
    void *argument,
    esp_event_base_t event_base,
    int32_t event_id,
    void *event_data);

static int compare_profiles(
    const void *left_argument,
    const void *right_argument);

static void publish_event(
    wifi_service_t *service,
    wifi_service_event_type_t type,
    wifi_service_state_t previous_state,
    wifi_service_state_t current_state,
    uint32_t profile_id,
    wifi_service_disconnect_reason_t disconnect_reason,
    uint16_t driver_reason,
    esp_err_t error,
    bool force);

static void set_last_error(
    wifi_service_t *service,
    esp_err_t error);

static esp_err_t register_service_handlers(wifi_service_t *service)
{
    esp_err_t err = esp_event_handler_instance_register(
        WIFI_EVENT,
        ESP_EVENT_ANY_ID,
        wifi_service_event_handler,
        service,
        &service->wifi_handler_instance);
    if (err != ESP_OK) {
        return err;
    }
    service->wifi_handler_registered = true;
    err = esp_event_handler_instance_register(
        IP_EVENT,
        ESP_EVENT_ANY_ID,
        wifi_service_event_handler,
        service,
        &service->ip_handler_instance);
    if (err != ESP_OK) {
        return err;
    }
    service->ip_handler_registered = true;
    service->service_handlers_registered = true;
    return ESP_OK;
}

static esp_err_t unregister_service_handlers(wifi_service_t *service)
{
    esp_err_t first_error = ESP_OK;

    if (service->wifi_handler_registered) {
        esp_err_t err = esp_event_handler_instance_unregister(
            WIFI_EVENT,
            ESP_EVENT_ANY_ID,
            service->wifi_handler_instance);
        if (err == ESP_OK) {
            service->wifi_handler_registered = false;
            service->wifi_handler_instance = NULL;
        } else {
            first_error = err;
        }
    }

    if (service->ip_handler_registered) {
        esp_err_t err = esp_event_handler_instance_unregister(
            IP_EVENT,
            ESP_EVENT_ANY_ID,
            service->ip_handler_instance);
        if (err == ESP_OK) {
            service->ip_handler_registered = false;
            service->ip_handler_instance = NULL;
        } else if (first_error == ESP_OK) {
            first_error = err;
        }
    }

    service->service_handlers_registered =
        service->wifi_handler_registered || service->ip_handler_registered;
    return first_error;
}

static esp_err_t cleanup_initialization_resources(wifi_service_t *service)
{
    esp_err_t err = unregister_service_handlers(service);
    if (err != ESP_OK) {
        return err;
    }

    err = destroy_interfaces(service);
    if (err != ESP_OK) {
        return err;
    }

    if (service->event_loop_owned) {
        err = esp_event_loop_delete_default();
        if (err != ESP_OK) {
            return err;
        }
        service->event_loop_owned = false;
    }
    return ESP_OK;
}

esp_err_t wifi_service_initialize(wifi_service_t *service)
{
    if (service == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    if (xSemaphoreTake(service->state_mutex, portMAX_DELAY) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }
    if (service->lifecycle != WIFI_SERVICE_LIFECYCLE_CREATED) {
        xSemaphoreGive(service->state_mutex);
        return ESP_ERR_INVALID_STATE;
    }
    const bool retry_initialization_cleanup =
        service->initialization_cleanup_pending;
    if (retry_initialization_cleanup) {
        service->lifecycle = WIFI_SERVICE_LIFECYCLE_INITIALIZING;
        service->status.state = WIFI_SERVICE_STATE_INITIALIZING;
        service->status.interface_state =
            WIFI_SERVICE_INTERFACE_INITIALIZING;
        xSemaphoreGive(service->state_mutex);

        esp_err_t cleanup_err = cleanup_initialization_resources(service);
        if (xSemaphoreTake(service->state_mutex, portMAX_DELAY) != pdTRUE) {
            return ESP_ERR_TIMEOUT;
        }
        if (cleanup_err != ESP_OK) {
            service->lifecycle = WIFI_SERVICE_LIFECYCLE_CREATED;
            service->status.last_error = cleanup_err;
            service->initialization_cleanup_pending = true;
            xSemaphoreGive(service->state_mutex);
            ESP_LOGE(
                TAG,
                "initialization cleanup retry failed: %s",
                esp_err_to_name(cleanup_err));
            return cleanup_err;
        }
        service->initialization_cleanup_pending = false;
    }
    service->lifecycle = WIFI_SERVICE_LIFECYCLE_INITIALIZING;
    service->status.state = WIFI_SERVICE_STATE_INITIALIZING;
    service->status.interface_state =
        WIFI_SERVICE_INTERFACE_INITIALIZING;
    xSemaphoreGive(service->state_mutex);

    esp_err_t err = esp_netif_init();
    if (err == ESP_OK) {
        service->netif_global_available = true;
    } else if (err == ESP_ERR_INVALID_STATE) {
        service->netif_global_available = true;
        ESP_LOGI(TAG, "esp-netif already initialized; using existing global");
    } else {
        goto rollback;
    }

    err = esp_event_loop_create_default();
    if (err == ESP_OK) {
        service->event_loop_owned = true;
    } else if (err == ESP_ERR_INVALID_STATE) {
        ESP_LOGI(TAG, "default event loop already exists; not owned");
    } else {
        goto rollback;
    }

    err = create_interfaces(service);
    if (err != ESP_OK) {
        goto rollback;
    }
    err = register_service_handlers(service);
    if (err != ESP_OK) {
        goto rollback;
    }

    if (xSemaphoreTake(service->state_mutex, portMAX_DELAY) != pdTRUE) {
        err = ESP_ERR_TIMEOUT;
        goto rollback;
    }
    service->lifecycle = WIFI_SERVICE_LIFECYCLE_INITIALIZED;
    service->callback_enabled = true;
    service->status.state = WIFI_SERVICE_STATE_NO_CONFIGURATION;
    service->status.interface_state = WIFI_SERVICE_INTERFACE_READY;
    service->status.interface_operational = false;
    service->status.mode = WIFI_SERVICE_MODE_OFF;
    service->status.state_changed_timestamp_us = now_us();
    xSemaphoreGive(service->state_mutex);

    publish_event(
        service,
        WIFI_SERVICE_EVENT_INITIALIZED,
        WIFI_SERVICE_STATE_UNINITIALIZED,
        WIFI_SERVICE_STATE_NO_CONFIGURATION,
        0U,
        WIFI_SERVICE_DISCONNECT_REASON_NONE,
        0U,
        ESP_OK,
        false);
    ESP_LOGI(TAG, "infrastructure initialized");
    log_memory("initialize");
    return ESP_OK;

rollback:
    const esp_err_t initialization_error = err;
    const esp_err_t cleanup_error =
        cleanup_initialization_resources(service);
    const esp_err_t rollback_error =
        cleanup_error != ESP_OK ? cleanup_error : initialization_error;
    if (xSemaphoreTake(service->state_mutex, portMAX_DELAY) == pdTRUE) {
        service->lifecycle = WIFI_SERVICE_LIFECYCLE_CREATED;
        service->status.state = WIFI_SERVICE_STATE_UNINITIALIZED;
        service->status.interface_state =
            WIFI_SERVICE_INTERFACE_UNINITIALIZED;
        service->initialization_cleanup_pending = cleanup_error != ESP_OK;
        service->status.last_error = rollback_error;
        xSemaphoreGive(service->state_mutex);
    }
    ESP_LOGE(
        TAG,
        "infrastructure initialization failed: %s",
        esp_err_to_name(rollback_error));
    return rollback_error;
}

static void clear_softap_requests(wifi_service_t *service)
{
    for (size_t i = 0; i < service->softap_request_count; ++i) {
        if (service->softap_requests[i].in_use) {
            secure_clear(
                &service->softap_requests[i].config,
                sizeof(service->softap_requests[i].config));
            service->softap_requests[i].in_use = false;
        }
    }
}

static void delete_internal_resources(wifi_service_t *service)
{
    clear_softap_requests(service);
    free(service->softap_requests);
    service->softap_requests = NULL;
    vQueueDelete(service->internal_event_queue);
    vQueueDelete(service->command_queue);
    vSemaphoreDelete(service->stop_done);
    vSemaphoreDelete(service->deinitialize_done);
    vSemaphoreDelete(service->rollback_done);
    vSemaphoreDelete(service->worker_done);
    vSemaphoreDelete(service->driver_mutex);
    vSemaphoreDelete(service->callback_mutex);
    vSemaphoreDelete(service->state_mutex);
}

esp_err_t wifi_service_deinitialize(wifi_service_t *service)
{
    if (service == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (xSemaphoreTake(service->state_mutex, portMAX_DELAY) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }
    if (service->lifecycle != WIFI_SERVICE_LIFECYCLE_INITIALIZED &&
        service->lifecycle != WIFI_SERVICE_LIFECYCLE_STOPPED &&
        service->lifecycle != WIFI_SERVICE_LIFECYCLE_ROLLBACK_PENDING &&
        service->lifecycle != WIFI_SERVICE_LIFECYCLE_DEINITIALIZING) {
        xSemaphoreGive(service->state_mutex);
        return ESP_ERR_INVALID_STATE;
    }
    service->lifecycle = WIFI_SERVICE_LIFECYCLE_DEINITIALIZING;
    service->deinitialization_cleanup_pending = true;
    service->callback_enabled = false;
    const bool worker_present = service->task != NULL;
    const bool deinitialize_complete =
        service->deinitialize_operation_complete;
    const bool deinitialize_in_progress =
        service->deinitialize_requested;
    bool issue_deinitialize_request = false;
    if (worker_present && !deinitialize_complete) {
        if (!deinitialize_in_progress) {
            service->deinitialize_requested = true;
            issue_deinitialize_request = true;
        }
    }
    xSemaphoreGive(service->state_mutex);

    const TickType_t deadline = stop_deadline(service);
    if (worker_present) {
        if (!deinitialize_complete) {
            if (issue_deinitialize_request) {
                drain_binary_semaphore(service->deinitialize_done);
                notify_service_task(service);
            }
            esp_err_t err = wait_for_deinitialize_completion(
                service,
                deadline);
            if (err != ESP_OK) {
                if (xSemaphoreTake(
                        service->state_mutex,
                        portMAX_DELAY) == pdTRUE) {
                    service->status.last_error = err;
                    xSemaphoreGive(service->state_mutex);
                }
                return err;
            }
        } else {
            esp_err_t err = wait_for_worker_done(service, deadline);
            if (err != ESP_OK) {
                return err;
            }
        }
    }

    esp_err_t err = unregister_service_handlers(service);
    if (err != ESP_OK) {
        goto cleanup_failed;
    }
    err = destroy_interfaces(service);
    if (err != ESP_OK) {
        goto cleanup_failed;
    }
    if (service->event_loop_owned) {
        err = esp_event_loop_delete_default();
        if (err == ESP_OK) {
            service->event_loop_owned = false;
        }
    }
    if (err != ESP_OK) {
        goto cleanup_failed;
    }

    if (xSemaphoreTake(service->state_mutex, portMAX_DELAY) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }
    service->lifecycle = WIFI_SERVICE_LIFECYCLE_DEINITIALIZED;
    service->deinitialization_cleanup_pending = false;
    reset_status(service);
    service->status.last_error = ESP_OK;
    xSemaphoreGive(service->state_mutex);
    ESP_LOGI(TAG, "infrastructure deinitialized");
    log_memory("deinitialize");
    return ESP_OK;

cleanup_failed:
    if (xSemaphoreTake(service->state_mutex, portMAX_DELAY) == pdTRUE) {
        service->lifecycle = WIFI_SERVICE_LIFECYCLE_STOPPED;
        service->status.last_error = err;
        xSemaphoreGive(service->state_mutex);
    }
    ESP_LOGE(TAG, "deinitialize failed: %s", esp_err_to_name(err));
    return err;
}

esp_err_t wifi_service_destroy(wifi_service_t *service)
{
    if (service == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    wifi_service_lifecycle_t lifecycle;
    if (xSemaphoreTake(service->state_mutex, portMAX_DELAY) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }
    lifecycle = service->lifecycle;
    xSemaphoreGive(service->state_mutex);

    if (lifecycle == WIFI_SERVICE_LIFECYCLE_STARTED ||
        lifecycle == WIFI_SERVICE_LIFECYCLE_STOPPING) {
        esp_err_t stop_err = wifi_service_stop(service);
        if (stop_err != ESP_OK) {
            return stop_err;
        }
        return ESP_ERR_INVALID_STATE;
    }
    if (lifecycle == WIFI_SERVICE_LIFECYCLE_ROLLBACK_PENDING ||
        lifecycle == WIFI_SERVICE_LIFECYCLE_DEINITIALIZING ||
        lifecycle == WIFI_SERVICE_LIFECYCLE_STOPPED) {
        esp_err_t deinitialize_err = wifi_service_deinitialize(service);
        if (deinitialize_err != ESP_OK) {
            return deinitialize_err;
        }
        lifecycle = WIFI_SERVICE_LIFECYCLE_DEINITIALIZED;
    }
    if (lifecycle == WIFI_SERVICE_LIFECYCLE_CREATED) {
        if (service->initialization_cleanup_pending ||
            service->wifi_handler_registered ||
            service->ip_handler_registered ||
            service->service_handlers_registered ||
            service->station_netif != NULL ||
            service->softap_netif != NULL ||
            service->event_loop_owned) {
            esp_err_t cleanup_err =
                cleanup_initialization_resources(service);
            if (cleanup_err != ESP_OK) {
                return cleanup_err;
            }
            service->initialization_cleanup_pending = false;
        }
        ESP_LOGI(TAG, "destroy");
        delete_internal_resources(service);
        free(service);
        return ESP_OK;
    }
    if (lifecycle != WIFI_SERVICE_LIFECYCLE_DEINITIALIZED) {
        return ESP_ERR_INVALID_STATE;
    }

    ESP_LOGI(TAG, "destroy");
    delete_internal_resources(service);
    free(service);
    return ESP_OK;
}

static bool internal_event_is_critical(
    const wifi_service_internal_event_t *event)
{
    if (event->kind == WIFI_SERVICE_INTERNAL_IP_EVENT) {
        return event->event_id == IP_EVENT_STA_GOT_IP ||
               event->event_id == IP_EVENT_STA_LOST_IP;
    }

    return event->event_id == WIFI_EVENT_STA_CONNECTED ||
           event->event_id == WIFI_EVENT_STA_DISCONNECTED ||
           event->event_id == WIFI_EVENT_AP_START ||
           event->event_id == WIFI_EVENT_AP_STOP;
}

static wifi_service_event_type_t event_type_for_internal(
    const wifi_service_internal_event_t *event)
{
    if (event->kind == WIFI_SERVICE_INTERNAL_IP_EVENT) {
        if (event->event_id == IP_EVENT_STA_GOT_IP) {
            return WIFI_SERVICE_EVENT_IP_ACQUIRED;
        }
        if (event->event_id == IP_EVENT_STA_LOST_IP) {
            return WIFI_SERVICE_EVENT_IP_LOST;
        }
        return WIFI_SERVICE_EVENT_ERROR;
    }

    switch (event->event_id) {
    case WIFI_EVENT_STA_CONNECTED:
        return WIFI_SERVICE_EVENT_CONNECTED;
    case WIFI_EVENT_STA_DISCONNECTED:
        return WIFI_SERVICE_EVENT_DISCONNECTED;
    case WIFI_EVENT_AP_START:
        return WIFI_SERVICE_EVENT_SOFTAP_STARTED;
    case WIFI_EVENT_AP_STOP:
        return WIFI_SERVICE_EVENT_SOFTAP_STOPPED;
    default:
        return WIFI_SERVICE_EVENT_STATE_CHANGED;
    }
}

static void schedule_connection_retry(wifi_service_t *service)
{
    if (!service->connection_requested) {
        return;
    }

    uint32_t delay_ms = service->retry_backoff_ms;
    if (delay_ms == 0U) {
        delay_ms = service->config.initial_backoff_ms;
        service->retry_backoff_ms = delay_ms;
    }
    service->retry_pending = true;
    service->retry_deadline =
        xTaskGetTickCount() + milliseconds_to_ticks(delay_ms);
}

static void handle_connection_attempt_failure(
    wifi_service_t *service,
    esp_err_t error)
{
    service->profile_attempt_deadline = 0;
    if (!service->connection_requested) {
        return;
    }

    if (error != ESP_OK) {
        set_last_error(service, error);
    }
    const bool profile_exhausted =
        service->retry_profile_count == 0U ||
        service->retry_attempts_for_profile >=
            service->config.maximum_attempts_per_profile;
    if (profile_exhausted) {
        if (service->retry_profile_count > 0U &&
            service->retry_profile_index + 1U <
                service->retry_profile_count) {
            ++service->retry_profile_index;
            service->retry_attempts_for_profile = 0U;
            service->retry_backoff_ms = service->config.initial_backoff_ms;
            schedule_connection_retry(service);
            return;
        }

        service->retry_profile_index = 0U;
        service->retry_attempts_for_profile = 0U;
        schedule_connection_retry(service);
        uint32_t next_backoff = service->retry_backoff_ms;
        if (next_backoff < service->config.maximum_backoff_ms) {
            if (next_backoff >
                service->config.maximum_backoff_ms / 2U) {
                next_backoff = service->config.maximum_backoff_ms;
            } else {
                next_backoff *= 2U;
            }
        }
        service->retry_backoff_ms = next_backoff;
        return;
    }

    service->retry_backoff_ms = service->config.initial_backoff_ms;
    schedule_connection_retry(service);
}

static esp_err_t connect_selected_profile(
    wifi_service_t *service,
    size_t profile_index,
    bool reconnecting)
{
    config_manager_wifi_profile_view_t profiles[
        WIFI_SERVICE_MAX_PROFILES];
    size_t profile_count = 0U;
    esp_err_t err = config_manager_get_wifi_profiles(
        profiles,
        WIFI_SERVICE_MAX_PROFILES,
        &profile_count);
    if (err != ESP_OK) {
        service->retry_profile_count = 0U;
        set_last_error(service, err);
        return err;
    }
    if (profile_count == 0U) {
        service->retry_profile_count = 0U;
        set_last_error(service, ESP_ERR_NOT_FOUND);
        ESP_LOGW(
            TAG,
            "no Wi-Fi profiles configured; connection cannot start");
        return ESP_ERR_NOT_FOUND;
    }

    qsort(
        profiles,
        profile_count,
        sizeof(profiles[0]),
        compare_profiles);

    service->retry_profile_count = profile_count;
    if (profile_index >= profile_count) {
        return ESP_ERR_NOT_FOUND;
    }
    const config_manager_wifi_profile_view_t *profile =
        &profiles[profile_index];
    ++service->retry_attempts_for_profile;
    if (profile->ssid_len == 0U ||
        profile->ssid_len > WIFI_SERVICE_SSID_MAX_LEN ||
        (profile->security_type != CONFIG_MANAGER_WIFI_SECURITY_OPEN &&
         profile->security_type != CONFIG_MANAGER_WIFI_SECURITY_WPA2_PSK)) {
        set_last_error(service, ESP_ERR_INVALID_ARG);
        return ESP_ERR_INVALID_ARG;
    }

    wifi_config_t wifi_config;
    memset(&wifi_config, 0, sizeof(wifi_config));
    memcpy(
        wifi_config.sta.ssid,
        profile->ssid,
        profile->ssid_len);
    wifi_config.sta.scan_method = WIFI_ALL_CHANNEL_SCAN;
    wifi_config.sta.threshold.authmode =
        profile->security_type == CONFIG_MANAGER_WIFI_SECURITY_OPEN
            ? WIFI_AUTH_OPEN
            : WIFI_AUTH_WPA2_PSK;

    uint8_t password[WIFI_SERVICE_PASSWORD_MAX_LEN + 1U];
    memset(password, 0, sizeof(password));
    if (profile->security_type == CONFIG_MANAGER_WIFI_SECURITY_WPA2_PSK) {
        size_t password_length = 0U;
        err = config_manager_get_wifi_credential(
            profile->profile_id,
            password,
            WIFI_SERVICE_PASSWORD_MAX_LEN,
            &password_length);
        if (err != ESP_OK) {
            secure_clear(password, sizeof(password));
            set_last_error(service, err);
            return err;
        }
        if (password_length < 8U ||
            password_length > WIFI_SERVICE_PASSWORD_MAX_LEN) {
            secure_clear(password, sizeof(password));
            set_last_error(service, ESP_ERR_INVALID_SIZE);
            return ESP_ERR_INVALID_SIZE;
        }
        memcpy(
            wifi_config.sta.password,
            password,
            password_length);
    }

    lock_driver(service);
    err = esp_wifi_set_config(WIFI_IF_STA, &wifi_config);
    unlock_driver(service);
    secure_clear(password, sizeof(password));
    secure_clear(&wifi_config, sizeof(wifi_config));
    if (err != ESP_OK) {
        set_last_error(service, err);
        return err;
    }

    lock_driver(service);
    err = esp_wifi_connect();
    unlock_driver(service);
    if (err != ESP_OK) {
        set_last_error(service, err);
        return err;
    }

    service->reconnecting_attempt = reconnecting;
    service->profile_attempt_deadline =
        xTaskGetTickCount() +
        milliseconds_to_ticks(service->config.profile_attempt_timeout_ms);
    wifi_service_state_t previous_state;
    if (xSemaphoreTake(service->state_mutex, portMAX_DELAY) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }
    previous_state = service->status.state;
    service->status.active_profile_id = profile->profile_id;
    service->status.active_profile_valid = true;
    service->status.state = reconnecting
        ? WIFI_SERVICE_STATE_RECONNECTING
        : WIFI_SERVICE_STATE_CONNECTING;
    service->status.station_link = WIFI_SERVICE_LINK_ASSOCIATING;
    service->status.station_ipv4 = WIFI_SERVICE_IPV4_NONE;
    service->status.ipv4_ready = false;
    service->status.network.ipv4.valid = false;
    service->status.last_disconnect_reason =
        WIFI_SERVICE_DISCONNECT_REASON_NONE;
    service->status.last_driver_disconnect_reason = 0U;
    service->status.last_error = ESP_OK;
    ++service->status.connection_attempt_count;
    if (reconnecting) {
        ++service->status.reconnection_count;
    }
    service->status.state_changed_timestamp_us = now_us();
    xSemaphoreGive(service->state_mutex);

    publish_event(
        service,
        reconnecting
            ? WIFI_SERVICE_EVENT_RECONNECTION_STARTED
            : WIFI_SERVICE_EVENT_CONNECTION_STARTED,
        previous_state,
        reconnecting
            ? WIFI_SERVICE_STATE_RECONNECTING
            : WIFI_SERVICE_STATE_CONNECTING,
        profile->profile_id,
        WIFI_SERVICE_DISCONNECT_REASON_NONE,
        0U,
        ESP_OK,
        false);
    const wifi_service_state_t connecting_state = reconnecting
        ? WIFI_SERVICE_STATE_RECONNECTING
        : WIFI_SERVICE_STATE_CONNECTING;
    if (previous_state != connecting_state) {
        publish_event(
            service,
            WIFI_SERVICE_EVENT_STATE_CHANGED,
            previous_state,
            connecting_state,
            profile->profile_id,
            WIFI_SERVICE_DISCONNECT_REASON_NONE,
            0U,
            ESP_OK,
            false);
    }
    return ESP_OK;
}

static wifi_service_disconnect_reason_t normalize_disconnect_reason(
    uint16_t reason)
{
    switch (reason) {
    case WIFI_REASON_AUTH_FAIL:
    case WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT:
    case WIFI_REASON_HANDSHAKE_TIMEOUT:
        return WIFI_SERVICE_DISCONNECT_REASON_AUTHENTICATION;
    case WIFI_REASON_ASSOC_FAIL:
        return WIFI_SERVICE_DISCONNECT_REASON_ASSOCIATION_FAILED;
    case WIFI_REASON_NO_AP_FOUND:
    case WIFI_REASON_NO_AP_FOUND_W_COMPATIBLE_SECURITY:
    case WIFI_REASON_NO_AP_FOUND_IN_AUTHMODE_THRESHOLD:
    case WIFI_REASON_NO_AP_FOUND_IN_RSSI_THRESHOLD:
        return WIFI_SERVICE_DISCONNECT_REASON_AP_UNAVAILABLE;
    default:
        return WIFI_SERVICE_DISCONNECT_REASON_ASSOCIATION_LOST;
    }
}

static void notify_service_task(wifi_service_t *service)
{
    TaskHandle_t task = service->task;
    if (task != NULL) {
        xTaskNotifyGive(task);
    }
}

static bool begin_driver_event(
    wifi_service_t *service,
    uint32_t *generation)
{
    bool accepted;
    portENTER_CRITICAL(&service->event_mux);
    ++service->handlers_in_flight;
    accepted = service->accept_driver_events;
    *generation = service->event_generation;
    portEXIT_CRITICAL(&service->event_mux);
    return accepted;
}

static void end_driver_event(wifi_service_t *service)
{
    portENTER_CRITICAL(&service->event_mux);
    if (service->handlers_in_flight > 0U) {
        --service->handlers_in_flight;
    }
    portEXIT_CRITICAL(&service->event_mux);
    notify_service_task(service);
}

static esp_err_t wait_for_driver_handlers(
    wifi_service_t *service,
    TickType_t deadline)
{
    for (;;) {
        uint32_t in_flight;
        portENTER_CRITICAL(&service->event_mux);
        in_flight = service->handlers_in_flight;
        portEXIT_CRITICAL(&service->event_mux);
        if (in_flight == 0U) {
            return ESP_OK;
        }
        const TickType_t remaining = remaining_ticks(deadline);
        if (remaining == 0U) {
            return ESP_ERR_TIMEOUT;
        }
        ulTaskNotifyTake(pdTRUE, remaining > 1U ? 1U : remaining);
    }
}

static void record_internal_event(
    wifi_service_t *service,
    const wifi_service_internal_event_t *event)
{
    wifi_service_internal_event_t queued = *event;
    queued.sequence = next_event_sequence(service);

    if (xQueueSend(service->internal_event_queue, &queued, 0) == pdPASS) {
        notify_service_task(service);
        return;
    }

    const bool critical = internal_event_is_critical(&queued);
    portENTER_CRITICAL(&service->event_mux);
    ++service->diagnostics.internal_event_overflow_count;
    if (critical) {
        if (service->critical_fallback_count <
            WIFI_SERVICE_CRITICAL_FALLBACK_CAPACITY) {
            service->critical_fallback[
                service->critical_fallback_tail] = queued;
            service->critical_fallback_tail =
                (service->critical_fallback_tail + 1U) %
                WIFI_SERVICE_CRITICAL_FALLBACK_CAPACITY;
            ++service->critical_fallback_count;
        } else {
            service->diagnostics.critical_event_fallback_overflow = true;
            ++service->diagnostics.critical_event_fallback_overflow_count;
            service->diagnostics.critical_event_last_type =
                event_type_for_internal(&queued);
            service->diagnostics.critical_event_last_sequence = queued.sequence;
            service->diagnostics.critical_event_last_driver_reason =
                queued.driver_reason;
        }
    } else {
        service->coalesced_event = queued;
        if (service->coalesced_event_valid) {
            ++service->diagnostics.coalesced_event_count;
        } else {
            service->coalesced_event_valid = true;
            ++service->diagnostics.coalesced_event_count;
        }
    }
    portEXIT_CRITICAL(&service->event_mux);
    notify_service_task(service);
}

static bool pop_critical_event(
    wifi_service_t *service,
    wifi_service_internal_event_t *event)
{
    bool available = false;
    portENTER_CRITICAL(&service->event_mux);
    if (service->critical_fallback_count > 0U) {
        *event = service->critical_fallback[
            service->critical_fallback_head];
        service->critical_fallback_head =
            (service->critical_fallback_head + 1U) %
            WIFI_SERVICE_CRITICAL_FALLBACK_CAPACITY;
        --service->critical_fallback_count;
        available = true;
    }
    portEXIT_CRITICAL(&service->event_mux);
    return available;
}

static bool pop_coalesced_event(
    wifi_service_t *service,
    wifi_service_internal_event_t *event)
{
    bool available = false;
    portENTER_CRITICAL(&service->event_mux);
    if (service->coalesced_event_valid) {
        *event = service->coalesced_event;
        service->coalesced_event_valid = false;
        available = true;
    }
    portEXIT_CRITICAL(&service->event_mux);
    return available;
}

static void copy_status_diagnostics(
    wifi_service_t *service,
    wifi_service_status_t *status);

static void publish_event(
    wifi_service_t *service,
    wifi_service_event_type_t type,
    wifi_service_state_t previous_state,
    wifi_service_state_t current_state,
    uint32_t profile_id,
    wifi_service_disconnect_reason_t disconnect_reason,
    uint16_t driver_reason,
    esp_err_t error,
    bool force)
{
    wifi_service_event_sink_t sink = service->config.event_sink;
    if (sink == NULL) {
        return;
    }

    wifi_service_event_t event;
    memset(&event, 0, sizeof(event));
    event.type = type;
    event.timestamp_us = now_us();
    event.previous_state = previous_state;
    event.current_state = current_state;
    event.profile_id = profile_id;
    event.disconnect_reason = disconnect_reason;
    event.driver_reason = driver_reason;
    event.error = error;

    if (xSemaphoreTake(service->state_mutex, portMAX_DELAY) != pdTRUE) {
        return;
    }
    const bool enabled = service->callback_enabled;
    event.status = service->status;
    copy_status_diagnostics(service, &event.status);
    xSemaphoreGive(service->state_mutex);

    if (!enabled && !force) {
        return;
    }
    if (xSemaphoreTake(service->callback_mutex, portMAX_DELAY) != pdTRUE) {
        return;
    }

    if (xSemaphoreTake(service->state_mutex, portMAX_DELAY) == pdTRUE) {
        const bool callback_allowed =
            service->callback_enabled || force;
        event.status = service->status;
        copy_status_diagnostics(service, &event.status);
        xSemaphoreGive(service->state_mutex);
        if (callback_allowed) {
            sink(&event, service->config.event_sink_context);
        }
    }
    xSemaphoreGive(service->callback_mutex);
}

static void set_last_error(
    wifi_service_t *service,
    esp_err_t error)
{
    if (xSemaphoreTake(service->state_mutex, portMAX_DELAY) == pdTRUE) {
        service->status.last_error = error;
        xSemaphoreGive(service->state_mutex);
    }
}

static void lock_driver(wifi_service_t *service)
{
    (void)xSemaphoreTake(service->driver_mutex, portMAX_DELAY);
}

static void unlock_driver(wifi_service_t *service)
{
    xSemaphoreGive(service->driver_mutex);
}

static void process_critical_overflow(wifi_service_t *service)
{
    bool should_report = false;
    wifi_service_event_type_t type;
    uint64_t sequence;
    uint16_t reason;

    portENTER_CRITICAL(&service->event_mux);
    if (service->diagnostics.critical_event_fallback_overflow &&
        !service->critical_overflow_reported) {
        service->critical_overflow_reported = true;
        type = service->diagnostics.critical_event_last_type;
        sequence = service->diagnostics.critical_event_last_sequence;
        reason = service->diagnostics.critical_event_last_driver_reason;
        should_report = true;
    }
    portEXIT_CRITICAL(&service->event_mux);

    if (!should_report) {
        return;
    }

    wifi_service_state_t previous_state;
    if (xSemaphoreTake(service->state_mutex, portMAX_DELAY) != pdTRUE) {
        return;
    }
    previous_state = service->status.state;
    service->status.state = WIFI_SERVICE_STATE_ERROR;
    service->status.interface_operational = false;
    service->status.ipv4_ready = false;
    service->status.last_error = ESP_ERR_NO_MEM;
    service->status.state_changed_timestamp_us = now_us();
    xSemaphoreGive(service->state_mutex);

    ESP_LOGE(
        TAG,
        "critical event fallback overflow: type=%d sequence=%llu reason=%u",
        (int)type,
        (unsigned long long)sequence,
        (unsigned)reason);
    publish_event(
        service,
        WIFI_SERVICE_EVENT_ERROR,
        previous_state,
        WIFI_SERVICE_STATE_ERROR,
        0U,
        WIFI_SERVICE_DISCONNECT_REASON_DRIVER_ERROR,
        reason,
        ESP_ERR_NO_MEM,
        false);
}

static void process_internal_event(
    wifi_service_t *service,
    const wifi_service_internal_event_t *event)
{
    process_critical_overflow(service);
    if (critical_overflow_is_set(service)) {
        return;
    }
    if (event->generation != current_event_generation(service)) {
        return;
    }
    if (event->kind == WIFI_SERVICE_INTERNAL_WIFI_EVENT &&
        event->event_id == WIFI_EVENT_STA_DISCONNECTED &&
        !service->station_disconnect_pending &&
        service->ignore_next_station_disconnect_event) {
        service->ignore_next_station_disconnect_event = false;
        return;
    }

    wifi_service_event_type_t event_type =
        event_type_for_internal(event);
    wifi_service_state_t previous_state;
    wifi_service_state_t current_state;
    uint32_t profile_id = 0U;
    wifi_service_disconnect_reason_t disconnect_reason =
        WIFI_SERVICE_DISCONNECT_REASON_NONE;
    bool state_changed = false;
    bool schedule_retry = false;
    bool reconnection_completed = false;
    bool start_deferred_connection = false;

    if (xSemaphoreTake(service->state_mutex, portMAX_DELAY) != pdTRUE) {
        return;
    }
    previous_state = service->status.state;

    if (event->kind == WIFI_SERVICE_INTERNAL_WIFI_EVENT) {
        switch (event->event_id) {
        case WIFI_EVENT_STA_CONNECTED:
            service->status.station_link = WIFI_SERVICE_LINK_ASSOCIATED;
            service->status.station_ipv4 = WIFI_SERVICE_IPV4_ACQUIRING;
            service->status.ipv4_ready = false;
            service->status.state = WIFI_SERVICE_STATE_CONNECTED;
            service->status.last_disconnect_reason =
                WIFI_SERVICE_DISCONNECT_REASON_NONE;
            if (event->has_station_info) {
                memset(
                    service->status.network.ssid,
                    0,
                    sizeof(service->status.network.ssid));
                memcpy(
                    service->status.network.ssid,
                    event->ssid,
                    event->ssid_len);
                service->status.network.ssid_len = event->ssid_len;
                service->status.network.ssid_valid = true;
                service->status.network.rssi_valid = false;
                wifi_ap_record_t access_point;
                lock_driver(service);
                const esp_err_t ap_info_err =
                    esp_wifi_sta_get_ap_info(&access_point);
                unlock_driver(service);
                if (ap_info_err == ESP_OK) {
                    service->status.network.rssi = access_point.rssi;
                    service->status.network.rssi_valid = true;
                }
            }
            break;
        case WIFI_EVENT_STA_DISCONNECTED:
            if (service->station_disconnect_pending) {
                service->station_disconnect_pending = false;
                service->station_disconnect_deadline = 0;
                service->ignore_next_station_disconnect_event = false;
                disconnect_reason = WIFI_SERVICE_DISCONNECT_REASON_REQUESTED;
            } else {
                disconnect_reason =
                    normalize_disconnect_reason(event->driver_reason);
            }
            if (disconnect_reason ==
                WIFI_SERVICE_DISCONNECT_REASON_AUTHENTICATION) {
                event_type = WIFI_SERVICE_EVENT_AUTHENTICATION_FAILED;
            } else if (disconnect_reason ==
                       WIFI_SERVICE_DISCONNECT_REASON_AP_UNAVAILABLE) {
                event_type = WIFI_SERVICE_EVENT_AP_UNAVAILABLE;
            }
            service->status.station_link = WIFI_SERVICE_LINK_DOWN;
            service->status.station_ipv4 = WIFI_SERVICE_IPV4_LOST;
            service->status.ipv4_ready = false;
            service->status.network.ipv4.valid = false;
            service->status.network.ssid_valid = false;
            service->status.network.ssid_len = 0U;
            service->status.network.rssi_valid = false;
            service->status.last_disconnect_reason = disconnect_reason;
            service->status.last_driver_disconnect_reason =
                event->driver_reason;
            if (disconnect_reason ==
                WIFI_SERVICE_DISCONNECT_REASON_REQUESTED) {
                service->status.last_error = ESP_OK;
            }
            service->status.state =
                disconnect_reason ==
                        WIFI_SERVICE_DISCONNECT_REASON_AUTHENTICATION
                    ? WIFI_SERVICE_STATE_AUTHENTICATION_FAILED
                    : disconnect_reason ==
                              WIFI_SERVICE_DISCONNECT_REASON_AP_UNAVAILABLE
                        ? WIFI_SERVICE_STATE_AP_UNAVAILABLE
                        : WIFI_SERVICE_STATE_DISCONNECTED;
            break;
        case WIFI_EVENT_AP_START:
            service->status.mode = WIFI_SERVICE_MODE_SOFTAP;
            service->status.softap_state = WIFI_SERVICE_SOFTAP_ACTIVE;
            service->status.state = WIFI_SERVICE_STATE_SOFTAP_ACTIVE;
            break;
        case WIFI_EVENT_AP_STOP:
            service->status.softap_state =
                WIFI_SERVICE_SOFTAP_INACTIVE;
            service->status.mode = WIFI_SERVICE_MODE_OFF;
            if (service->status.state == WIFI_SERVICE_STATE_SOFTAP_ACTIVE) {
                service->status.state = WIFI_SERVICE_STATE_STOPPED;
            }
            break;
        default:
            break;
        }
    } else {
        const bool had_ipv4 = service->status.network.ipv4.valid;
        if (event->event_id == IP_EVENT_STA_GOT_IP &&
            event->has_ipv4) {
            memcpy(
                service->status.network.ipv4.address,
                event->ipv4,
                sizeof(event->ipv4));
            service->status.network.ipv4.valid = true;
            service->status.station_ipv4 =
                WIFI_SERVICE_IPV4_ASSIGNED;
            service->status.ipv4_ready = true;
            reconnection_completed = service->reconnecting_attempt;
            service->reconnecting_attempt = false;
            service->retry_pending = false;
            service->retry_backoff_ms =
                service->config.initial_backoff_ms;
            service->retry_profile_index = 0U;
            service->retry_attempts_for_profile = 0U;
            service->profile_attempt_deadline = 0;
            if (had_ipv4 && event->ip_changed) {
                event_type = WIFI_SERVICE_EVENT_IP_CHANGED;
            }
        } else if (event->event_id == IP_EVENT_STA_LOST_IP) {
            service->status.network.ipv4.valid = false;
            service->status.station_ipv4 = WIFI_SERVICE_IPV4_LOST;
            service->status.ipv4_ready = false;
        }
    }

    if (service->status.active_profile_valid) {
        profile_id = service->status.active_profile_id;
    }
    current_state = service->status.state;
    state_changed = previous_state != current_state;
    if (state_changed) {
        service->status.state_changed_timestamp_us = now_us();
    }
    xSemaphoreGive(service->state_mutex);

    if (event->kind == WIFI_SERVICE_INTERNAL_WIFI_EVENT &&
        event->event_id == WIFI_EVENT_STA_DISCONNECTED &&
        disconnect_reason == WIFI_SERVICE_DISCONNECT_REASON_REQUESTED &&
        service->connect_deferred_after_disconnect) {
        service->connect_deferred_after_disconnect = false;
        start_deferred_connection = true;
    }

    publish_event(
        service,
        event_type,
        previous_state,
        current_state,
        profile_id,
        disconnect_reason,
        event->driver_reason,
        ESP_OK,
        false);
    if (state_changed) {
        publish_event(
            service,
            WIFI_SERVICE_EVENT_STATE_CHANGED,
            previous_state,
            current_state,
            profile_id,
            disconnect_reason,
            event->driver_reason,
            ESP_OK,
            false);
    }
    if (event->kind == WIFI_SERVICE_INTERNAL_WIFI_EVENT &&
        event->event_id == WIFI_EVENT_STA_DISCONNECTED &&
        service->connection_requested &&
        !service->stop_requested &&
        !service->retry_pending) {
        schedule_retry = true;
    }
    if (schedule_retry) {
        handle_connection_attempt_failure(service, ESP_OK);
    }
    if (reconnection_completed) {
        publish_event(
            service,
            WIFI_SERVICE_EVENT_RECONNECTION_COMPLETED,
            current_state,
            current_state,
            profile_id,
            WIFI_SERVICE_DISCONNECT_REASON_NONE,
            0U,
            ESP_OK,
            false);
    }
    if (start_deferred_connection) {
        begin_connection_request(service);
    }
}

static void refresh_station_rssi(wifi_service_t *service)
{
    bool station_connected = false;
    if (xSemaphoreTake(service->state_mutex, portMAX_DELAY) != pdTRUE) {
        return;
    }
    station_connected =
        service->status.state == WIFI_SERVICE_STATE_CONNECTED &&
        service->status.station_link == WIFI_SERVICE_LINK_ASSOCIATED;
    xSemaphoreGive(service->state_mutex);

    if (!station_connected) {
        return;
    }

    wifi_ap_record_t access_point;
    lock_driver(service);
    const esp_err_t ap_info_err =
        esp_wifi_sta_get_ap_info(&access_point);
    unlock_driver(service);
    if (ap_info_err != ESP_OK) {
        return;
    }

    if (xSemaphoreTake(service->state_mutex, portMAX_DELAY) != pdTRUE) {
        return;
    }
    if (service->status.state == WIFI_SERVICE_STATE_CONNECTED &&
        service->status.station_link == WIFI_SERVICE_LINK_ASSOCIATED) {
        service->status.network.rssi = access_point.rssi;
        service->status.network.rssi_valid = true;
    }
    xSemaphoreGive(service->state_mutex);
}

static void clear_pending_work(wifi_service_t *service)
{
    xQueueReset(service->command_queue);
    xQueueReset(service->internal_event_queue);
    service->connection_requested = false;
    service->retry_pending = false;
    service->reconnecting_attempt = false;
    service->retry_profile_index = 0U;
    service->retry_profile_count = 0U;
    service->retry_attempts_for_profile = 0U;
    service->retry_backoff_ms = service->config.initial_backoff_ms;
    service->retry_deadline = 0;
    service->profile_attempt_deadline = 0;
    service->station_disconnect_pending = false;
    service->connect_deferred_after_disconnect = false;
    service->ignore_next_station_disconnect_event = false;
    service->station_disconnect_deadline = 0;
    portENTER_CRITICAL(&service->event_mux);
    service->critical_fallback_head = 0U;
    service->critical_fallback_tail = 0U;
    service->critical_fallback_count = 0U;
    service->coalesced_event_valid = false;
    portEXIT_CRITICAL(&service->event_mux);
    if (xSemaphoreTake(service->state_mutex, portMAX_DELAY) == pdTRUE) {
        clear_softap_requests(service);
        xSemaphoreGive(service->state_mutex);
    }
}

static void begin_connection_request(wifi_service_t *service)
{
    if (service->connection_requested) {
        return;
    }

    service->connection_requested = true;
    service->retry_pending = false;
    service->retry_profile_index = 0U;
    service->retry_profile_count = 0U;
    service->retry_attempts_for_profile = 0U;
    service->retry_backoff_ms = service->config.initial_backoff_ms;
    const esp_err_t err = connect_selected_profile(
        service,
        service->retry_profile_index,
        false);
    if (err == ESP_OK) {
        return;
    }

    wifi_service_state_t state;
    if (xSemaphoreTake(service->state_mutex, portMAX_DELAY) != pdTRUE) {
        return;
    }
    state = service->status.state;
    xSemaphoreGive(service->state_mutex);
    handle_connection_attempt_failure(service, err);
    publish_event(
        service,
        WIFI_SERVICE_EVENT_ERROR,
        state,
        state,
        0U,
        WIFI_SERVICE_DISCONNECT_REASON_NONE,
        0U,
        err,
        false);
}

static void complete_requested_disconnect(
    wifi_service_t *service,
    esp_err_t error)
{
    wifi_service_state_t previous_state;
    wifi_service_state_t current_state;
    uint32_t profile_id = 0U;
    bool state_changed;

    if (xSemaphoreTake(service->state_mutex, portMAX_DELAY) != pdTRUE) {
        return;
    }
    previous_state = service->status.state;
    service->status.station_link = WIFI_SERVICE_LINK_DOWN;
    service->status.station_ipv4 = WIFI_SERVICE_IPV4_LOST;
    service->status.ipv4_ready = false;
    service->status.network.ipv4.valid = false;
    service->status.network.ssid_valid = false;
    service->status.network.ssid_len = 0U;
    service->status.network.rssi_valid = false;
    service->status.last_disconnect_reason =
        WIFI_SERVICE_DISCONNECT_REASON_REQUESTED;
    service->status.last_driver_disconnect_reason = 0U;
    service->status.last_error = error;
    service->status.state = WIFI_SERVICE_STATE_DISCONNECTED;
    if (service->status.active_profile_valid) {
        profile_id = service->status.active_profile_id;
    }
    current_state = service->status.state;
    state_changed = previous_state != current_state;
    if (state_changed) {
        service->status.state_changed_timestamp_us = now_us();
    }
    xSemaphoreGive(service->state_mutex);

    publish_event(
        service,
        WIFI_SERVICE_EVENT_DISCONNECTED,
        previous_state,
        current_state,
        profile_id,
        WIFI_SERVICE_DISCONNECT_REASON_REQUESTED,
        0U,
        error,
        false);
    if (state_changed) {
        publish_event(
            service,
            WIFI_SERVICE_EVENT_STATE_CHANGED,
            previous_state,
            current_state,
            profile_id,
            WIFI_SERVICE_DISCONNECT_REASON_REQUESTED,
            0U,
            error,
            false);
    }
}

static void process_command(
    wifi_service_t *service,
    const wifi_service_command_t *command)
{
    if (command->type == WIFI_SERVICE_COMMAND_START_SOFTAP) {
        if (command->softap_slot < service->softap_request_count) {
            if (xSemaphoreTake(service->state_mutex, portMAX_DELAY) == pdTRUE) {
                secure_clear(
                    &service->softap_requests[command->softap_slot].config,
                    sizeof(service->softap_requests[command->softap_slot].config));
                service->softap_requests[command->softap_slot].in_use = false;
                xSemaphoreGive(service->state_mutex);
            }
        }
    }

    switch (command->type) {
    case WIFI_SERVICE_COMMAND_CONNECT:
        if (service->station_disconnect_pending) {
            service->connect_deferred_after_disconnect = true;
            break;
        }
        begin_connection_request(service);
        break;
    case WIFI_SERVICE_COMMAND_DISCONNECT:
        {
            wifi_service_state_t state;
            wifi_service_link_state_t link;
            wifi_service_mode_t mode;
            bool connection_work_pending;
            bool driver_disconnect_needed;

            if (service->station_disconnect_pending) {
                break;
            }

            if (xSemaphoreTake(
                    service->state_mutex,
                    portMAX_DELAY) != pdTRUE) {
                break;
            }
            state = service->status.state;
            link = service->status.station_link;
            mode = service->status.mode;
            connection_work_pending =
                service->connection_requested ||
                service->retry_pending ||
                service->profile_attempt_deadline != 0U;
            driver_disconnect_needed =
                service->driver_started &&
                mode == WIFI_SERVICE_MODE_STATION &&
                (link != WIFI_SERVICE_LINK_DOWN ||
                 state == WIFI_SERVICE_STATE_CONNECTING ||
                 state == WIFI_SERVICE_STATE_CONNECTED ||
                 state == WIFI_SERVICE_STATE_RECONNECTING);
            xSemaphoreGive(service->state_mutex);

            service->connection_requested = false;
            service->retry_pending = false;
            service->reconnecting_attempt = false;
            service->retry_profile_index = 0U;
            service->retry_profile_count = 0U;
            service->retry_attempts_for_profile = 0U;
            service->retry_backoff_ms = service->config.initial_backoff_ms;
            service->retry_deadline = 0;
            service->profile_attempt_deadline = 0;

            if (!driver_disconnect_needed) {
                if (connection_work_pending ||
                    state == WIFI_SERVICE_STATE_CONNECTING ||
                    state == WIFI_SERVICE_STATE_CONNECTED ||
                    state == WIFI_SERVICE_STATE_RECONNECTING) {
                    complete_requested_disconnect(service, ESP_OK);
                }
                break;
            }

            service->station_disconnect_pending = true;
            service->station_disconnect_deadline =
                xTaskGetTickCount() +
                milliseconds_to_ticks(
                    service->config.profile_attempt_timeout_ms);
            lock_driver(service);
            const esp_err_t err = esp_wifi_disconnect();
            unlock_driver(service);
            if (err == ESP_OK) {
                service->ignore_next_station_disconnect_event = false;
                break;
            }

            service->station_disconnect_pending = false;
            service->station_disconnect_deadline = 0;
            service->ignore_next_station_disconnect_event = false;
            complete_requested_disconnect(service, err);
        }
        break;
    case WIFI_SERVICE_COMMAND_PROFILE_CHANGE:
    case WIFI_SERVICE_COMMAND_START_SOFTAP:
    case WIFI_SERVICE_COMMAND_STOP_SOFTAP:
        {
            wifi_service_state_t state;
            if (xSemaphoreTake(
                    service->state_mutex,
                    portMAX_DELAY) != pdTRUE) {
                break;
            }
            state = service->status.state;
            service->status.last_error = ESP_ERR_NOT_SUPPORTED;
            xSemaphoreGive(service->state_mutex);
            publish_event(
                service,
                WIFI_SERVICE_EVENT_ERROR,
                state,
                state,
                command->profile_id,
                WIFI_SERVICE_DISCONNECT_REASON_NONE,
                0U,
                ESP_ERR_NOT_SUPPORTED,
                false);
        }
        break;
    default:
        break;
    }
}

static bool connection_attempt_timed_out(wifi_service_t *service)
{
    if (!service->connection_requested ||
        service->retry_pending ||
        service->profile_attempt_deadline == 0) {
        return false;
    }
    return (int32_t)(
               xTaskGetTickCount() - service->profile_attempt_deadline) >= 0;
}

static void process_connection_retry(wifi_service_t *service)
{
    if (!service->retry_pending ||
        (int32_t)(
            xTaskGetTickCount() - service->retry_deadline) < 0) {
        return;
    }

    service->retry_pending = false;
    const esp_err_t err = connect_selected_profile(
        service,
        service->retry_profile_index,
        true);
    if (err == ESP_OK) {
        return;
    }

    handle_connection_attempt_failure(service, err);
    wifi_service_state_t state;
    if (xSemaphoreTake(service->state_mutex, portMAX_DELAY) != pdTRUE) {
        return;
    }
    state = service->status.state;
    xSemaphoreGive(service->state_mutex);
    publish_event(
        service,
        WIFI_SERVICE_EVENT_ERROR,
        state,
        state,
        0U,
        WIFI_SERVICE_DISCONNECT_REASON_NONE,
        0U,
        err,
        false);
}

static void copy_status_diagnostics(
    wifi_service_t *service,
    wifi_service_status_t *status)
{
    /*
     * Operational fields are copied by the caller under state_mutex. The
     * diagnostic domain is independent and is copied under event_mux only.
     * The event-loop handler therefore never waits for state_mutex.
     */
    portENTER_CRITICAL(&service->event_mux);
    status->command_queue_overflow_count =
        service->diagnostics.command_queue_overflow_count;
    status->internal_event_overflow_count =
        service->diagnostics.internal_event_overflow_count;
    status->coalesced_event_count =
        service->diagnostics.coalesced_event_count;
    status->critical_event_fallback_overflow =
        service->diagnostics.critical_event_fallback_overflow;
    status->critical_event_fallback_overflow_count =
        service->diagnostics.critical_event_fallback_overflow_count;
    status->critical_event_last_type =
        service->diagnostics.critical_event_last_type;
    status->critical_event_last_sequence =
        service->diagnostics.critical_event_last_sequence;
    status->critical_event_last_driver_reason =
        service->diagnostics.critical_event_last_driver_reason;
    if (status->critical_event_fallback_overflow) {
        status->state = WIFI_SERVICE_STATE_ERROR;
        status->interface_operational = false;
        status->ipv4_ready = false;
        status->last_error = ESP_ERR_NO_MEM;
    }
    portEXIT_CRITICAL(&service->event_mux);
}

static void complete_stop_on_worker(
    wifi_service_t *service,
    esp_err_t error)
{
    if (xSemaphoreTake(service->state_mutex, portMAX_DELAY) != pdTRUE) {
        service->stop_result = ESP_ERR_TIMEOUT;
        xSemaphoreGive(service->stop_done);
        return;
    }

    service->stop_result = error;
    if (error == ESP_OK) {
        const bool overflow = critical_overflow_is_set(service);
        const wifi_service_state_t previous_state = service->status.state;
        service->lifecycle = WIFI_SERVICE_LIFECYCLE_STOPPED;
        service->status.interface_state = WIFI_SERVICE_INTERFACE_STOPPED;
        service->status.interface_operational = false;
        service->status.mode = WIFI_SERVICE_MODE_OFF;
        service->status.station_link = WIFI_SERVICE_LINK_DOWN;
        service->status.station_ipv4 = WIFI_SERVICE_IPV4_NONE;
        service->status.softap_state = WIFI_SERVICE_SOFTAP_INACTIVE;
        service->status.ipv4_ready = false;
        service->status.network.ipv4.valid = false;
        service->status.state = overflow
            ? WIFI_SERVICE_STATE_ERROR
            : WIFI_SERVICE_STATE_STOPPED;
        const wifi_service_state_t final_state = service->status.state;
        service->status.state_changed_timestamp_us = now_us();
        xSemaphoreGive(service->state_mutex);

        publish_event(
            service,
            WIFI_SERVICE_EVENT_STOPPED,
            previous_state,
            final_state,
            0U,
            WIFI_SERVICE_DISCONNECT_REASON_REQUESTED,
            0U,
            ESP_OK,
            true);
    } else {
        service->status.last_error = error;
        xSemaphoreGive(service->state_mutex);
    }
    xSemaphoreGive(service->stop_done);
}

static void complete_rollback_on_worker(wifi_service_t *service)
{
    const TickType_t deadline = stop_deadline(service);
    esp_err_t err = ESP_OK;

    if (service->driver_initialized &&
        (service->start_attempted ||
         service->driver_started ||
         service->driver_state == WIFI_SERVICE_DRIVER_STARTED ||
         service->driver_state == WIFI_SERVICE_DRIVER_STARTING ||
         service->driver_state == WIFI_SERVICE_DRIVER_UNKNOWN)) {
        err = perform_driver_stop(service, deadline);
    }
    if (err == ESP_OK &&
        service->rollback_deinit_required &&
        service->driver_initialized) {
        err = perform_driver_deinitialize(service, deadline);
    }

    service->rollback_result = err;
    service->rollback_requested = false;
    if (xSemaphoreTake(service->state_mutex, portMAX_DELAY) == pdTRUE) {
        if (err != ESP_OK) {
            service->lifecycle =
                WIFI_SERVICE_LIFECYCLE_ROLLBACK_PENDING;
            service->status.last_error = err;
        } else if (!service->driver_initialized) {
            service->driver_state = WIFI_SERVICE_DRIVER_NOT_INITIALIZED;
        }
        xSemaphoreGive(service->state_mutex);
    }
    xSemaphoreGive(service->rollback_done);
}

static void complete_deinitialize_on_worker(wifi_service_t *service)
{
    const TickType_t deadline = stop_deadline(service);
    const esp_err_t err = perform_driver_deinitialize(service, deadline);
    service->deinitialize_result = err;
    service->deinitialize_requested = false;

    if (xSemaphoreTake(service->state_mutex, portMAX_DELAY) == pdTRUE) {
        if (err == ESP_OK) {
            service->deinitialize_operation_complete = true;
            service->worker_exit_requested = true;
        } else {
            service->deinitialization_cleanup_pending = true;
            service->lifecycle = WIFI_SERVICE_LIFECYCLE_STOPPED;
            service->status.last_error = err;
        }
        xSemaphoreGive(service->state_mutex);
    }
    xSemaphoreGive(service->deinitialize_done);
}

static void wifi_service_task(void *argument)
{
    wifi_service_t *service = argument;
    wifi_service_internal_event_t internal_event;
    wifi_service_command_t command;
    TickType_t next_rssi_refresh = xTaskGetTickCount();

    for (;;) {
        bool start_transaction_pending;
        bool stop_requested;
        bool rollback_requested;
        bool deinitialize_requested;
        bool worker_exit_requested;
        if (xSemaphoreTake(service->state_mutex, portMAX_DELAY) != pdTRUE) {
            break;
        }
        start_transaction_pending = service->start_transaction_pending;
        stop_requested = service->stop_requested;
        rollback_requested = service->rollback_requested;
        deinitialize_requested = service->deinitialize_requested;
        worker_exit_requested = service->worker_exit_requested;
        xSemaphoreGive(service->state_mutex);

        if (start_transaction_pending) {
            ulTaskNotifyTake(pdTRUE, milliseconds_to_ticks(50U));
            continue;
        }
        if (deinitialize_requested) {
            complete_deinitialize_on_worker(service);
            continue;
        }
        if (rollback_requested) {
            complete_rollback_on_worker(service);
            continue;
        }
        if (worker_exit_requested) {
            break;
        }
        if (stop_requested &&
            service->driver_state != WIFI_SERVICE_DRIVER_STOPPED_INITIALIZED &&
            service->driver_state != WIFI_SERVICE_DRIVER_NOT_INITIALIZED) {
            const TickType_t deadline = stop_deadline(service);
            const esp_err_t err = perform_driver_stop(service, deadline);
            complete_stop_on_worker(service, err);
            service->stop_requested = false;
            continue;
        }
        if (service->stop_requested) {
            complete_stop_on_worker(service, ESP_OK);
            service->stop_requested = false;
            continue;
        }

        bool processed = false;
        if (service->station_disconnect_pending &&
            service->station_disconnect_deadline != 0U &&
            (int32_t)(
                xTaskGetTickCount() -
                service->station_disconnect_deadline) >= 0) {
            service->station_disconnect_pending = false;
            service->station_disconnect_deadline = 0;
            service->ignore_next_station_disconnect_event = true;
            const bool start_deferred_connection =
                service->connect_deferred_after_disconnect;
            service->connect_deferred_after_disconnect = false;
            complete_requested_disconnect(service, ESP_ERR_TIMEOUT);
            if (start_deferred_connection) {
                begin_connection_request(service);
            }
            processed = true;
        }
        if (connection_attempt_timed_out(service)) {
            lock_driver(service);
            (void)esp_wifi_disconnect();
            unlock_driver(service);
            handle_connection_attempt_failure(service, ESP_ERR_TIMEOUT);
            wifi_service_state_t state;
            if (xSemaphoreTake(
                    service->state_mutex,
                    portMAX_DELAY) == pdTRUE) {
                state = service->status.state;
                xSemaphoreGive(service->state_mutex);
                publish_event(
                    service,
                    WIFI_SERVICE_EVENT_ERROR,
                    state,
                    state,
                    0U,
                    WIFI_SERVICE_DISCONNECT_REASON_NONE,
                    0U,
                    ESP_ERR_TIMEOUT,
                    false);
            }
            processed = true;
        }
        if (service->retry_pending &&
            (int32_t)(
                xTaskGetTickCount() - service->retry_deadline) >= 0) {
            process_connection_retry(service);
            processed = true;
        }

        const TickType_t now = xTaskGetTickCount();
        if ((int32_t)(now - next_rssi_refresh) >= 0) {
            refresh_station_rssi(service);
            next_rssi_refresh =
                now + milliseconds_to_ticks(
                          WIFI_SERVICE_RSSI_REFRESH_INTERVAL_MS);
        }

        while (pop_critical_event(service, &internal_event)) {
            process_internal_event(service, &internal_event);
            processed = true;
        }
        if (xQueueReceive(
                service->internal_event_queue,
                &internal_event,
                0) == pdPASS) {
            process_internal_event(service, &internal_event);
            processed = true;
        } else if (pop_coalesced_event(service, &internal_event)) {
            process_internal_event(service, &internal_event);
            processed = true;
        } else if (xQueueReceive(
                       service->command_queue,
                       &command,
                       0) == pdPASS) {
            process_command(service, &command);
            processed = true;
        }

        if (!processed) {
            TickType_t wait_ticks = milliseconds_to_ticks(50U);
            if (service->retry_pending) {
                const TickType_t remaining =
                    remaining_ticks(service->retry_deadline);
                if (remaining < wait_ticks) {
                    wait_ticks = remaining;
                }
            }
            if (service->profile_attempt_deadline != 0) {
                const TickType_t remaining =
                    remaining_ticks(service->profile_attempt_deadline);
                if (remaining < wait_ticks) {
                    wait_ticks = remaining;
                }
            }
            if (service->station_disconnect_deadline != 0) {
                const TickType_t remaining =
                    remaining_ticks(service->station_disconnect_deadline);
                if (remaining < wait_ticks) {
                    wait_ticks = remaining;
                }
            }
            if (wait_ticks > 0U) {
                ulTaskNotifyTake(pdTRUE, wait_ticks);
            }
        }
    }

    clear_pending_work(service);
    xSemaphoreGive(service->worker_done);
    vTaskDelete(NULL);
}

static void wifi_service_event_handler(
    void *argument,
    esp_event_base_t event_base,
    int32_t event_id,
    void *event_data)
{
    wifi_service_t *service = argument;
    if (service == NULL) {
        return;
    }

    uint32_t generation = 0U;
    if (!begin_driver_event(service, &generation)) {
        end_driver_event(service);
        return;
    }

    wifi_service_internal_event_t event;
    memset(&event, 0, sizeof(event));
    event.generation = generation;
    if (event_base == WIFI_EVENT) {
        event.kind = WIFI_SERVICE_INTERNAL_WIFI_EVENT;
        event.event_id = event_id;
        if (event_id == WIFI_EVENT_STA_CONNECTED &&
            event_data != NULL) {
            const wifi_event_sta_connected_t *connected = event_data;
            event.has_station_info = true;
            event.ssid_len = connected->ssid_len;
            if (event.ssid_len > WIFI_SERVICE_SSID_MAX_LEN) {
                event.ssid_len = WIFI_SERVICE_SSID_MAX_LEN;
            }
            memcpy(event.ssid, connected->ssid, event.ssid_len);
        }
        if (event_id == WIFI_EVENT_STA_DISCONNECTED &&
            event_data != NULL) {
            const wifi_event_sta_disconnected_t *disconnected =
                event_data;
            event.driver_reason = disconnected->reason;
            event.has_station_info = true;
            event.ssid_len = disconnected->ssid_len;
            if (event.ssid_len > WIFI_SERVICE_SSID_MAX_LEN) {
                event.ssid_len = WIFI_SERVICE_SSID_MAX_LEN;
            }
            memcpy(event.ssid, disconnected->ssid, event.ssid_len);
            event.rssi_valid = true;
            event.rssi = disconnected->rssi;
        }
    } else if (event_base == IP_EVENT) {
        event.kind = WIFI_SERVICE_INTERNAL_IP_EVENT;
        event.event_id = event_id;
        if (event_id == IP_EVENT_STA_GOT_IP && event_data != NULL) {
            const ip_event_got_ip_t *got_ip = event_data;
            event.has_ipv4 = true;
            event.ip_changed = got_ip->ip_changed;
            event.ipv4[0] = esp_ip4_addr1(&got_ip->ip_info.ip);
            event.ipv4[1] = esp_ip4_addr2(&got_ip->ip_info.ip);
            event.ipv4[2] = esp_ip4_addr3(&got_ip->ip_info.ip);
            event.ipv4[3] = esp_ip4_addr4(&got_ip->ip_info.ip);
        }
    } else {
        end_driver_event(service);
        return;
    }

    record_internal_event(service, &event);
    end_driver_event(service);
}

static esp_err_t start_driver(
    wifi_service_t *service,
    bool *initialized_this_attempt)
{
    esp_err_t result = ESP_OK;
    *initialized_this_attempt = false;
    lock_driver(service);
    if (!service->driver_initialized) {
        service->driver_state = WIFI_SERVICE_DRIVER_STARTING;
        wifi_init_config_t driver_config = WIFI_INIT_CONFIG_DEFAULT();
        esp_err_t err = esp_wifi_init(&driver_config);
        if (err != ESP_OK) {
            service->driver_state = WIFI_SERVICE_DRIVER_UNKNOWN;
            result = err == ESP_ERR_INVALID_STATE
                ? ESP_ERR_INVALID_STATE
                : err;
            goto done;
        }
        service->driver_initialized = true;
        service->driver_state = WIFI_SERVICE_DRIVER_INITIALIZED;
        *initialized_this_attempt = true;
        err = esp_wifi_set_storage(WIFI_STORAGE_RAM);
        if (err != ESP_OK) {
            result = err;
            goto done;
        }
        err = esp_wifi_set_mode(WIFI_MODE_STA);
        if (err != ESP_OK) {
            result = err;
            goto done;
        }
    }
    service->driver_state = WIFI_SERVICE_DRIVER_INITIALIZED;
done:
    unlock_driver(service);
    return result;
}

static void block_driver_events(wifi_service_t *service)
{
    portENTER_CRITICAL(&service->event_mux);
    service->accept_driver_events = false;
    ++service->event_generation;
    portEXIT_CRITICAL(&service->event_mux);
}

static void allow_driver_events(wifi_service_t *service)
{
    portENTER_CRITICAL(&service->event_mux);
    ++service->event_generation;
    service->accept_driver_events = true;
    portEXIT_CRITICAL(&service->event_mux);
}

static esp_err_t perform_driver_stop(
    wifi_service_t *service,
    TickType_t deadline)
{
    block_driver_events(service);
    esp_err_t err = wait_for_driver_handlers(service, deadline);
    if (err != ESP_OK) {
        return err;
    }

    if (service->driver_state == WIFI_SERVICE_DRIVER_NOT_INITIALIZED ||
        service->driver_state == WIFI_SERVICE_DRIVER_STOPPED_INITIALIZED) {
        clear_pending_work(service);
        service->driver_started = false;
        return ESP_OK;
    }

    service->driver_state = WIFI_SERVICE_DRIVER_STOPPING;
    lock_driver(service);
    err = esp_wifi_stop();
    unlock_driver(service);
    if (err == ESP_OK || err == ESP_ERR_WIFI_NOT_STARTED) {
        service->driver_started = false;
        service->driver_state = service->driver_initialized
            ? WIFI_SERVICE_DRIVER_STOPPED_INITIALIZED
            : WIFI_SERVICE_DRIVER_NOT_INITIALIZED;
        clear_pending_work(service);
        return ESP_OK;
    }

    service->driver_state = WIFI_SERVICE_DRIVER_UNKNOWN;
    clear_pending_work(service);
    return err;
}

static esp_err_t perform_driver_deinitialize(
    wifi_service_t *service,
    TickType_t deadline)
{
    esp_err_t err = perform_driver_stop(service, deadline);
    if (err != ESP_OK) {
        return err;
    }
    if (!service->driver_initialized ||
        service->driver_state == WIFI_SERVICE_DRIVER_NOT_INITIALIZED) {
        return ESP_OK;
    }

    service->driver_state = WIFI_SERVICE_DRIVER_DEINITIALIZING;
    lock_driver(service);
    err = esp_wifi_deinit();
    unlock_driver(service);
    if (err == ESP_OK || err == ESP_ERR_WIFI_NOT_INIT) {
        service->driver_initialized = false;
        service->driver_started = false;
        service->driver_state = WIFI_SERVICE_DRIVER_NOT_INITIALIZED;
        clear_pending_work(service);
        return ESP_OK;
    }

    service->driver_state = WIFI_SERVICE_DRIVER_UNKNOWN;
    clear_pending_work(service);
    return err;
}

static TickType_t stop_deadline(wifi_service_t *service)
{
    return xTaskGetTickCount() +
           milliseconds_to_ticks(service->config.cooperative_stop_timeout_ms);
}

static TickType_t remaining_ticks(TickType_t deadline)
{
    TickType_t now = xTaskGetTickCount();
    if ((TickType_t)(deadline - now) > 0U) {
        return deadline - now;
    }
    return 0;
}

static void drain_binary_semaphore(SemaphoreHandle_t semaphore)
{
    while (xSemaphoreTake(semaphore, 0) == pdTRUE) {
    }
}

static esp_err_t wait_for_stop_completion(
    wifi_service_t *service,
    TickType_t deadline)
{
    if (xSemaphoreTake(
            service->stop_done,
            remaining_ticks(deadline)) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }
    if (xSemaphoreTake(
            service->callback_mutex,
            remaining_ticks(deadline)) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }
    xSemaphoreGive(service->callback_mutex);
    return service->stop_result;
}

static esp_err_t wait_for_rollback_completion(
    wifi_service_t *service,
    TickType_t deadline)
{
    if (xSemaphoreTake(
            service->rollback_done,
            remaining_ticks(deadline)) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }
    return service->rollback_result;
}

static esp_err_t wait_for_worker_done(
    wifi_service_t *service,
    TickType_t deadline)
{
    if (service->task == NULL) {
        return ESP_OK;
    }
    if (xSemaphoreTake(
            service->worker_done,
            remaining_ticks(deadline)) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }
    service->task = NULL;
    return ESP_OK;
}

static esp_err_t wait_for_deinitialize_completion(
    wifi_service_t *service,
    TickType_t deadline)
{
    if (xSemaphoreTake(
            service->deinitialize_done,
            remaining_ticks(deadline)) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }
    const esp_err_t err = service->deinitialize_result;
    if (err != ESP_OK) {
        return err;
    }
    return wait_for_worker_done(service, deadline);
}

esp_err_t wifi_service_start(wifi_service_t *service)
{
    if (service == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (xSemaphoreTake(service->state_mutex, portMAX_DELAY) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }
    const wifi_service_lifecycle_t previous_lifecycle =
        service->lifecycle;
    if (previous_lifecycle != WIFI_SERVICE_LIFECYCLE_INITIALIZED &&
        previous_lifecycle != WIFI_SERVICE_LIFECYCLE_STOPPED) {
        xSemaphoreGive(service->state_mutex);
        return ESP_ERR_INVALID_STATE;
    }
    if (service->deinitialization_cleanup_pending ||
        critical_overflow_is_set(service)) {
        xSemaphoreGive(service->state_mutex);
        return ESP_ERR_INVALID_STATE;
    }
    service->lifecycle = WIFI_SERVICE_LIFECYCLE_STARTING;
    service->stop_requested = false;
    service->start_transaction_pending = true;
    service->start_attempted = false;
    service->rollback_requested = false;
    service->rollback_deinit_required = false;
    service->deinitialize_operation_complete = false;
    service->callback_enabled = true;
    service->status.interface_state = WIFI_SERVICE_INTERFACE_READY;
    xSemaphoreGive(service->state_mutex);

    if (service->task == NULL &&
        xTaskCreate(
            wifi_service_task,
            "wifi_service",
            service->config.task_stack_size,
            service,
            service->config.task_priority,
            &service->task) != pdPASS) {
        if (xSemaphoreTake(service->state_mutex, portMAX_DELAY) ==
            pdTRUE) {
            service->start_transaction_pending = false;
            service->lifecycle = previous_lifecycle;
            service->status.last_error = ESP_ERR_NO_MEM;
            xSemaphoreGive(service->state_mutex);
        }
        return ESP_ERR_NO_MEM;
    }

    bool initialized_this_attempt = false;
    esp_err_t err = start_driver(service, &initialized_this_attempt);
    if (err != ESP_OK) {
        goto rollback;
    }

    service->driver_state = WIFI_SERVICE_DRIVER_STARTING;
    service->start_attempted = true;
    lock_driver(service);
    err = esp_wifi_start();
    unlock_driver(service);
    if (err != ESP_OK) {
        service->driver_state = WIFI_SERVICE_DRIVER_UNKNOWN;
        goto rollback;
    }
    service->driver_started = true;
    service->driver_state = WIFI_SERVICE_DRIVER_STARTED;

    if (xSemaphoreTake(service->state_mutex, portMAX_DELAY) != pdTRUE) {
        err = ESP_ERR_TIMEOUT;
        goto rollback;
    }
    service->lifecycle = WIFI_SERVICE_LIFECYCLE_STARTED;
    service->status.state = WIFI_SERVICE_STATE_NO_CONFIGURATION;
    service->status.interface_operational = true;
    service->status.mode = WIFI_SERVICE_MODE_STATION;
    service->status.interface_state = WIFI_SERVICE_INTERFACE_READY;
    service->status.station_link = WIFI_SERVICE_LINK_DOWN;
    service->status.station_ipv4 = WIFI_SERVICE_IPV4_NONE;
    service->status.last_error = ESP_OK;
    service->status.state_changed_timestamp_us = now_us();
    service->start_transaction_pending = false;
    xSemaphoreGive(service->state_mutex);
    allow_driver_events(service);
    notify_service_task(service);

    publish_event(
        service,
        WIFI_SERVICE_EVENT_STARTED,
        previous_lifecycle == WIFI_SERVICE_LIFECYCLE_STOPPED
            ? WIFI_SERVICE_STATE_STOPPED
            : WIFI_SERVICE_STATE_NO_CONFIGURATION,
        WIFI_SERVICE_STATE_NO_CONFIGURATION,
        0U,
        WIFI_SERVICE_DISCONNECT_REASON_NONE,
        0U,
        ESP_OK,
        false);
    ESP_LOGI(TAG, "service started");
    log_memory("start");
    return ESP_OK;

rollback:
    if (xSemaphoreTake(service->state_mutex, portMAX_DELAY) == pdTRUE) {
        service->start_transaction_pending = false;
        service->rollback_requested = true;
        service->rollback_deinit_required = initialized_this_attempt;
        service->lifecycle = WIFI_SERVICE_LIFECYCLE_ROLLBACK_PENDING;
        service->callback_enabled = false;
        xSemaphoreGive(service->state_mutex);
    }

    drain_binary_semaphore(service->rollback_done);
    notify_service_task(service);
    esp_err_t rollback_err = wait_for_rollback_completion(
        service,
        stop_deadline(service));
    if (rollback_err != ESP_OK) {
        if (xSemaphoreTake(service->state_mutex, portMAX_DELAY) ==
            pdTRUE) {
            service->lifecycle = WIFI_SERVICE_LIFECYCLE_ROLLBACK_PENDING;
            service->callback_enabled = false;
            service->status.last_error = rollback_err;
            xSemaphoreGive(service->state_mutex);
        }
        ESP_LOGE(
            TAG,
            "start rollback incomplete: %s",
            esp_err_to_name(rollback_err));
        return rollback_err;
    }

    if (xSemaphoreTake(service->state_mutex, portMAX_DELAY) == pdTRUE) {
        service->lifecycle = previous_lifecycle;
        service->callback_enabled = true;
        service->status.last_error = err;
        service->start_attempted = false;
        service->rollback_deinit_required = false;
        xSemaphoreGive(service->state_mutex);
    }
    ESP_LOGE(TAG, "start failed: %s", esp_err_to_name(err));
    return err;
}

esp_err_t wifi_service_stop(wifi_service_t *service)
{
    if (service == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    if (xSemaphoreTake(service->state_mutex, portMAX_DELAY) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }
    if (service->lifecycle == WIFI_SERVICE_LIFECYCLE_STOPPED) {
        xSemaphoreGive(service->state_mutex);
        return ESP_OK;
    }
    if (service->lifecycle == WIFI_SERVICE_LIFECYCLE_STARTED) {
        service->lifecycle = WIFI_SERVICE_LIFECYCLE_STOPPING;
        service->status.interface_state =
            WIFI_SERVICE_INTERFACE_STOPPING;
        service->callback_enabled = false;
        service->stop_requested = true;
    } else if (service->lifecycle == WIFI_SERVICE_LIFECYCLE_STOPPING) {
        service->callback_enabled = false;
        service->stop_requested = true;
    } else {
        xSemaphoreGive(service->state_mutex);
        return ESP_ERR_INVALID_STATE;
    }
    xSemaphoreGive(service->state_mutex);

    drain_binary_semaphore(service->stop_done);
    notify_service_task(service);
    esp_err_t err = wait_for_stop_completion(
        service,
        stop_deadline(service));
    if (err == ESP_ERR_TIMEOUT) {
        ESP_LOGW(TAG, "cooperative stop timed out");
    }
    return err;
}

static esp_err_t enqueue_command(
    wifi_service_t *service,
    const wifi_service_command_t *command)
{
    if (service == NULL || command == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (xSemaphoreTake(service->state_mutex, portMAX_DELAY) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }
    if (!lifecycle_is_started(service->lifecycle) ||
        critical_overflow_is_set(service)) {
        xSemaphoreGive(service->state_mutex);
        return ESP_ERR_INVALID_STATE;
    }

    if (xQueueSend(service->command_queue, command, 0) != pdPASS) {
        portENTER_CRITICAL(&service->event_mux);
        ++service->diagnostics.command_queue_overflow_count;
        portEXIT_CRITICAL(&service->event_mux);
        xSemaphoreGive(service->state_mutex);
        ESP_LOGW(TAG, "command queue overflow");
        return ESP_ERR_TIMEOUT;
    }
    xSemaphoreGive(service->state_mutex);
    notify_service_task(service);
    return ESP_OK;
}

esp_err_t wifi_service_connect(wifi_service_t *service)
{
    wifi_service_command_t command = {
        .type = WIFI_SERVICE_COMMAND_CONNECT,
        .profile_id = 0U,
        .softap_slot = SIZE_MAX,
    };
    return enqueue_command(service, &command);
}

esp_err_t wifi_service_disconnect(wifi_service_t *service)
{
    wifi_service_command_t command = {
        .type = WIFI_SERVICE_COMMAND_DISCONNECT,
        .profile_id = 0U,
        .softap_slot = SIZE_MAX,
    };
    return enqueue_command(service, &command);
}

esp_err_t wifi_service_request_profile_change(
    wifi_service_t *service,
    uint32_t profile_id)
{
    if (profile_id == 0U) {
        return ESP_ERR_INVALID_ARG;
    }
    wifi_service_command_t command = {
        .type = WIFI_SERVICE_COMMAND_PROFILE_CHANGE,
        .profile_id = profile_id,
        .softap_slot = SIZE_MAX,
    };
    return enqueue_command(service, &command);
}

static esp_err_t validate_softap_config(
    wifi_service_t *service,
    const wifi_service_softap_config_t *config)
{
    if (config->ssid_len == 0U ||
        config->ssid_len > WIFI_SERVICE_SSID_MAX_LEN ||
        config->password_len > WIFI_SERVICE_PASSWORD_MAX_LEN) {
        return ESP_ERR_INVALID_SIZE;
    }
    if (config->security_type != WIFI_SERVICE_SECURITY_OPEN &&
        config->security_type != WIFI_SERVICE_SECURITY_WPA2_PSK) {
        return ESP_ERR_NOT_SUPPORTED;
    }
    if (config->security_type == WIFI_SERVICE_SECURITY_OPEN) {
        if (config->password_len != 0U) {
            return ESP_ERR_INVALID_ARG;
        }
    } else if (config->password_len < 8U) {
        return ESP_ERR_INVALID_SIZE;
    }
    if (config->channel == 0U ||
        config->max_connections < WIFI_SERVICE_SOFTAP_MAX_CONNECTIONS_MIN ||
        config->max_connections > WIFI_SERVICE_SOFTAP_MAX_CONNECTIONS_MAX) {
        return ESP_ERR_INVALID_ARG;
    }

    wifi_country_t country;
    lock_driver(service);
    esp_err_t err = esp_wifi_get_country(&country);
    unlock_driver(service);
    if (err != ESP_OK) {
        return err;
    }
    const uint16_t last_channel =
        (uint16_t)country.schan + (uint16_t)country.nchan;
    if (config->channel < country.schan ||
        (uint16_t)config->channel >= last_channel) {
        return ESP_ERR_INVALID_ARG;
    }
    return ESP_OK;
}

esp_err_t wifi_service_start_softap(
    wifi_service_t *service,
    const wifi_service_softap_config_t *config)
{
    if (service == NULL || config == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (xSemaphoreTake(service->state_mutex, portMAX_DELAY) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }
    const bool started = lifecycle_is_started(service->lifecycle);
    xSemaphoreGive(service->state_mutex);
    if (!started) {
        return ESP_ERR_INVALID_STATE;
    }
    esp_err_t err = validate_softap_config(service, config);
    if (err != ESP_OK) {
        return err;
    }

    wifi_service_command_t command = {
        .type = WIFI_SERVICE_COMMAND_START_SOFTAP,
        .profile_id = 0U,
        .softap_slot = SIZE_MAX,
    };

    if (xSemaphoreTake(service->state_mutex, portMAX_DELAY) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }
    if (!lifecycle_is_started(service->lifecycle) ||
        critical_overflow_is_set(service)) {
        xSemaphoreGive(service->state_mutex);
        return ESP_ERR_INVALID_STATE;
    }
    for (size_t i = 0; i < service->softap_request_count; ++i) {
        if (!service->softap_requests[i].in_use) {
            command.softap_slot = i;
            service->softap_requests[i].config = *config;
            service->softap_requests[i].in_use = true;
            break;
        }
    }
    if (command.softap_slot == SIZE_MAX) {
        xSemaphoreGive(service->state_mutex);
        return ESP_ERR_TIMEOUT;
    }
    if (xQueueSend(service->command_queue, &command, 0) != pdPASS) {
        secure_clear(
            &service->softap_requests[command.softap_slot].config,
            sizeof(service->softap_requests[command.softap_slot].config));
        service->softap_requests[command.softap_slot].in_use = false;
        portENTER_CRITICAL(&service->event_mux);
        ++service->diagnostics.command_queue_overflow_count;
        portEXIT_CRITICAL(&service->event_mux);
        xSemaphoreGive(service->state_mutex);
        return ESP_ERR_TIMEOUT;
    }
    xSemaphoreGive(service->state_mutex);
    notify_service_task(service);
    return ESP_OK;
}

esp_err_t wifi_service_stop_softap(wifi_service_t *service)
{
    if (service == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (xSemaphoreTake(service->state_mutex, portMAX_DELAY) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }
    if (!lifecycle_is_started(service->lifecycle)) {
        xSemaphoreGive(service->state_mutex);
        return ESP_ERR_INVALID_STATE;
    }
    if (service->status.softap_state == WIFI_SERVICE_SOFTAP_INACTIVE) {
        xSemaphoreGive(service->state_mutex);
        return ESP_OK;
    }
    xSemaphoreGive(service->state_mutex);

    wifi_service_command_t command = {
        .type = WIFI_SERVICE_COMMAND_STOP_SOFTAP,
        .profile_id = 0U,
        .softap_slot = SIZE_MAX,
    };
    return enqueue_command(service, &command);
}

esp_err_t wifi_service_get_status(
    wifi_service_t *service,
    wifi_service_status_t *status)
{
    if (service == NULL || status == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (xSemaphoreTake(service->state_mutex, portMAX_DELAY) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }
    if (!lifecycle_is_initialized(service->lifecycle) ||
        service->lifecycle == WIFI_SERVICE_LIFECYCLE_DEINITIALIZED) {
        xSemaphoreGive(service->state_mutex);
        return ESP_ERR_INVALID_STATE;
    }
    *status = service->status;
    copy_status_diagnostics(service, status);
    xSemaphoreGive(service->state_mutex);
    return ESP_OK;
}

esp_err_t wifi_service_get_network_info(
    wifi_service_t *service,
    wifi_service_network_info_t *info)
{
    if (service == NULL || info == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (xSemaphoreTake(service->state_mutex, portMAX_DELAY) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }
    if (!lifecycle_is_initialized(service->lifecycle) ||
        service->lifecycle == WIFI_SERVICE_LIFECYCLE_DEINITIALIZED) {
        xSemaphoreGive(service->state_mutex);
        return ESP_ERR_INVALID_STATE;
    }
    *info = service->status.network;
    xSemaphoreGive(service->state_mutex);
    return ESP_OK;
}

static int compare_profiles(
    const void *left_argument,
    const void *right_argument)
{
    const config_manager_wifi_profile_view_t *left = left_argument;
    const config_manager_wifi_profile_view_t *right = right_argument;
    if (left->priority != right->priority) {
        return left->priority > right->priority ? -1 : 1;
    }
    if (left->profile_id < right->profile_id) {
        return -1;
    }
    if (left->profile_id > right->profile_id) {
        return 1;
    }
    return 0;
}

esp_err_t wifi_service_get_profiles(
    wifi_service_t *service,
    wifi_service_profile_info_t *profiles,
    size_t capacity,
    size_t *count)
{
    if (service == NULL || count == NULL ||
        (capacity > 0U && profiles == NULL)) {
        return ESP_ERR_INVALID_ARG;
    }
    if (xSemaphoreTake(service->state_mutex, portMAX_DELAY) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }
    if (!lifecycle_is_initialized(service->lifecycle) ||
        service->lifecycle == WIFI_SERVICE_LIFECYCLE_DEINITIALIZED) {
        xSemaphoreGive(service->state_mutex);
        return ESP_ERR_INVALID_STATE;
    }
    xSemaphoreGive(service->state_mutex);

    config_manager_wifi_profile_view_t views[WIFI_SERVICE_MAX_PROFILES];
    size_t view_count = 0U;
    esp_err_t err = config_manager_get_wifi_profiles(
        views,
        WIFI_SERVICE_MAX_PROFILES,
        &view_count);
    if (err != ESP_OK) {
        return err;
    }
    qsort(
        views,
        view_count,
        sizeof(views[0]),
        compare_profiles);
    *count = view_count;
    if (capacity < view_count) {
        return ESP_ERR_INVALID_SIZE;
    }
    for (size_t i = 0; i < view_count; ++i) {
        if (views[i].ssid_len > WIFI_SERVICE_SSID_MAX_LEN ||
            (views[i].security_type !=
                 CONFIG_MANAGER_WIFI_SECURITY_OPEN &&
             views[i].security_type !=
                 CONFIG_MANAGER_WIFI_SECURITY_WPA2_PSK)) {
            return ESP_ERR_INVALID_ARG;
        }
        profiles[i].profile_id = views[i].profile_id;
        memcpy(
            profiles[i].ssid,
            views[i].ssid,
            sizeof(profiles[i].ssid));
        profiles[i].ssid_len = views[i].ssid_len;
        profiles[i].priority = views[i].priority;
        profiles[i].security_type =
            (wifi_service_security_type_t)views[i].security_type;
        profiles[i].hidden = views[i].hidden;
    }
    return ESP_OK;
}
