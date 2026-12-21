#pragma once

#include "esp_err.h"
#include "freertos/FreeRTOS.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define WIFI_SERVICE_MAX_PROFILES 8U
#define WIFI_SERVICE_SSID_MAX_LEN 32U
#define WIFI_SERVICE_PASSWORD_MAX_LEN 63U
#define WIFI_SERVICE_SOFTAP_MAX_CONNECTIONS_MIN 1U
#define WIFI_SERVICE_SOFTAP_MAX_CONNECTIONS_MAX 10U

#define WIFI_SERVICE_DEFAULT_TASK_STACK_SIZE 4096U
#define WIFI_SERVICE_DEFAULT_TASK_PRIORITY 5U
#define WIFI_SERVICE_DEFAULT_COMMAND_QUEUE_LENGTH 8U
#define WIFI_SERVICE_DEFAULT_INTERNAL_EVENT_QUEUE_LENGTH 32U
#define WIFI_SERVICE_DEFAULT_STOP_TIMEOUT_MS 1000U
#define WIFI_SERVICE_DEFAULT_INITIAL_BACKOFF_MS 1000U
#define WIFI_SERVICE_DEFAULT_MAXIMUM_BACKOFF_MS 30000U
#define WIFI_SERVICE_DEFAULT_SCAN_TIMEOUT_MS 10000U
#define WIFI_SERVICE_DEFAULT_PROFILE_ATTEMPT_TIMEOUT_MS 15000U
#define WIFI_SERVICE_DEFAULT_MAXIMUM_ATTEMPTS_PER_PROFILE 1U
#define WIFI_SERVICE_HOSTNAME_MAX_LEN 32U

typedef struct wifi_service wifi_service_t;

typedef enum {
    WIFI_SERVICE_SECURITY_OPEN = 0,
    WIFI_SERVICE_SECURITY_WPA2_PSK,
} wifi_service_security_type_t;

typedef enum {
    WIFI_SERVICE_STATE_UNINITIALIZED = 0,
    WIFI_SERVICE_STATE_INITIALIZING,
    WIFI_SERVICE_STATE_NO_CONFIGURATION,
    WIFI_SERVICE_STATE_SCANNING,
    WIFI_SERVICE_STATE_CONNECTING,
    WIFI_SERVICE_STATE_CONNECTED,
    WIFI_SERVICE_STATE_AUTHENTICATION_FAILED,
    WIFI_SERVICE_STATE_AP_UNAVAILABLE,
    WIFI_SERVICE_STATE_DISCONNECTED,
    WIFI_SERVICE_STATE_RECONNECTING,
    WIFI_SERVICE_STATE_SOFTAP_ACTIVE,
    WIFI_SERVICE_STATE_STOPPED,
    WIFI_SERVICE_STATE_ERROR,
} wifi_service_state_t;

typedef enum {
    WIFI_SERVICE_INTERFACE_UNINITIALIZED = 0,
    WIFI_SERVICE_INTERFACE_INITIALIZING,
    WIFI_SERVICE_INTERFACE_READY,
    WIFI_SERVICE_INTERFACE_STOPPING,
    WIFI_SERVICE_INTERFACE_STOPPED,
    WIFI_SERVICE_INTERFACE_ERROR,
} wifi_service_interface_state_t;

typedef enum {
    WIFI_SERVICE_LINK_DOWN = 0,
    WIFI_SERVICE_LINK_ASSOCIATING,
    WIFI_SERVICE_LINK_ASSOCIATED,
} wifi_service_link_state_t;

typedef enum {
    WIFI_SERVICE_IPV4_NONE = 0,
    WIFI_SERVICE_IPV4_ACQUIRING,
    WIFI_SERVICE_IPV4_ASSIGNED,
    WIFI_SERVICE_IPV4_LOST,
} wifi_service_ipv4_state_t;

typedef enum {
    WIFI_SERVICE_MODE_OFF = 0,
    WIFI_SERVICE_MODE_STATION,
    WIFI_SERVICE_MODE_SOFTAP,
} wifi_service_mode_t;

typedef enum {
    WIFI_SERVICE_SOFTAP_INACTIVE = 0,
    WIFI_SERVICE_SOFTAP_STARTING,
    WIFI_SERVICE_SOFTAP_ACTIVE,
    WIFI_SERVICE_SOFTAP_STOPPING,
    WIFI_SERVICE_SOFTAP_ERROR,
} wifi_service_softap_state_t;

typedef enum {
    WIFI_SERVICE_DISCONNECT_REASON_NONE = 0,
    WIFI_SERVICE_DISCONNECT_REASON_REQUESTED,
    WIFI_SERVICE_DISCONNECT_REASON_AUTHENTICATION,
    WIFI_SERVICE_DISCONNECT_REASON_AP_UNAVAILABLE,
    WIFI_SERVICE_DISCONNECT_REASON_ASSOCIATION_LOST,
    WIFI_SERVICE_DISCONNECT_REASON_IP_LOST,
    WIFI_SERVICE_DISCONNECT_REASON_DRIVER_ERROR,
    WIFI_SERVICE_DISCONNECT_REASON_UNKNOWN,
    WIFI_SERVICE_DISCONNECT_REASON_ASSOCIATION_FAILED,
} wifi_service_disconnect_reason_t;

typedef enum {
    WIFI_SERVICE_EVENT_INITIALIZED = 0,
    WIFI_SERVICE_EVENT_STARTED,
    WIFI_SERVICE_EVENT_CONNECTION_STARTED,
    WIFI_SERVICE_EVENT_CONNECTED,
    WIFI_SERVICE_EVENT_AUTHENTICATION_FAILED,
    WIFI_SERVICE_EVENT_AP_UNAVAILABLE,
    WIFI_SERVICE_EVENT_DISCONNECTED,
    WIFI_SERVICE_EVENT_RECONNECTION_STARTED,
    WIFI_SERVICE_EVENT_RECONNECTION_COMPLETED,
    WIFI_SERVICE_EVENT_IP_ACQUIRED,
    WIFI_SERVICE_EVENT_IP_LOST,
    WIFI_SERVICE_EVENT_IP_CHANGED,
    WIFI_SERVICE_EVENT_STATE_CHANGED,
    WIFI_SERVICE_EVENT_SOFTAP_STARTED,
    WIFI_SERVICE_EVENT_SOFTAP_STOPPED,
    WIFI_SERVICE_EVENT_ERROR,
    WIFI_SERVICE_EVENT_STOPPED,
} wifi_service_event_type_t;

/*
 * Station profile limits mirror ConfigManager schema v1: SSIDs contain
 * 1..WIFI_SERVICE_SSID_MAX_LEN raw bytes. OPEN profiles have no password;
 * WPA2_PSK profiles have 8..WIFI_SERVICE_PASSWORD_MAX_LEN raw password
 * bytes. The redacted public view intentionally contains no password.
 */
typedef struct {
    uint32_t profile_id;
    uint8_t ssid[WIFI_SERVICE_SSID_MAX_LEN];
    size_t ssid_len;
    uint8_t priority;
    wifi_service_security_type_t security_type;
    bool hidden;
} wifi_service_profile_info_t;

typedef struct {
    bool valid;
    uint8_t address[4];
} wifi_service_ipv4_info_t;

typedef struct {
    bool ssid_valid;
    uint8_t ssid[WIFI_SERVICE_SSID_MAX_LEN];
    size_t ssid_len;
    wifi_service_ipv4_info_t ipv4;
    bool rssi_valid;
    int8_t rssi;
} wifi_service_network_info_t;

typedef struct {
    wifi_service_state_t state;
    wifi_service_interface_state_t interface_state;
    wifi_service_mode_t mode;
    wifi_service_link_state_t station_link;
    wifi_service_ipv4_state_t station_ipv4;
    wifi_service_softap_state_t softap_state;

    bool interface_operational;
    bool ipv4_ready;

    uint32_t active_profile_id;
    bool active_profile_valid;
    wifi_service_network_info_t network;

    wifi_service_disconnect_reason_t last_disconnect_reason;
    uint16_t last_driver_disconnect_reason;
    esp_err_t last_error;

    uint32_t connection_attempt_count;
    uint32_t reconnection_count;
    uint32_t command_queue_overflow_count;
    uint32_t internal_event_overflow_count;
    uint32_t coalesced_event_count;
    bool critical_event_fallback_overflow;
    uint32_t critical_event_fallback_overflow_count;
    wifi_service_event_type_t critical_event_last_type;
    uint64_t critical_event_last_sequence;
    uint16_t critical_event_last_driver_reason;
    int64_t state_changed_timestamp_us;
} wifi_service_status_t;

/*
 * SoftAP configuration validation:
 * - ssid_len: 1..WIFI_SERVICE_SSID_MAX_LEN;
 * - password_len: 0 for OPEN, 8..WIFI_SERVICE_PASSWORD_MAX_LEN for WPA2_PSK;
 * - channel: nonzero and valid for the regulatory domain currently configured
 *   in ESP-IDF. The service does not select a country, regulatory domain or
 *   universal channel range;
 * - max_connections: WIFI_SERVICE_SOFTAP_MAX_CONNECTIONS_MIN..
 *   WIFI_SERVICE_SOFTAP_MAX_CONNECTIONS_MAX.
 *
 * SSID and password are raw bytes and do not include a trailing NUL.
 */
typedef struct {
    uint8_t ssid[WIFI_SERVICE_SSID_MAX_LEN];
    size_t ssid_len;
    uint8_t password[WIFI_SERVICE_PASSWORD_MAX_LEN];
    size_t password_len;
    uint8_t channel;
    uint8_t max_connections;
    bool hidden;
    wifi_service_security_type_t security_type;
} wifi_service_softap_config_t;

typedef struct {
    wifi_service_event_type_t type;
    int64_t timestamp_us;
    wifi_service_status_t status;
    wifi_service_state_t previous_state;
    wifi_service_state_t current_state;
    uint32_t profile_id;
    wifi_service_disconnect_reason_t disconnect_reason;
    uint16_t driver_reason;
    esp_err_t error;
} wifi_service_event_t;

/*
 * The service does not own context. The context must remain valid until
 * wifi_service_destroy() returns.
 *
 * The event pointer and all data reachable from it are valid only while this
 * callback is executing. The callback must be short, non-blocking and must
 * not call any wifi_service_* API on the same service, including getters,
 * command requests and lifecycle functions. The callback is not reentrant.
 */
typedef void (*wifi_service_event_sink_t)(
    const wifi_service_event_t *event,
    void *context);

typedef struct {
    uint32_t task_stack_size;
    UBaseType_t task_priority;
    uint32_t command_queue_length;
    uint32_t internal_event_queue_length;

    uint32_t cooperative_stop_timeout_ms;
    uint32_t initial_backoff_ms;
    uint32_t maximum_backoff_ms;
    uint32_t scan_timeout_ms;
    uint32_t profile_attempt_timeout_ms;
    uint8_t maximum_attempts_per_profile;
    /*
     * Optional DHCP hostname for the station interface. An empty string keeps
     * the ESP-IDF default hostname.
     */
    char station_hostname[WIFI_SERVICE_HOSTNAME_MAX_LEN + 1U];

    wifi_service_event_sink_t event_sink;
    void *event_sink_context;
} wifi_service_config_t;

/*
 * config_default() is a no-op when config is NULL.
 *
 * create() requires service and config to be non-NULL. *service must be NULL;
 * otherwise it returns ESP_ERR_INVALID_STATE. It returns ESP_ERR_INVALID_ARG
 * for invalid configuration values, including task_priority outside
 * `0 .. (configMAX_PRIORITIES - 1)`, and ESP_ERR_NO_MEM on allocation failure.
 * On success it writes the new handle and does not initialize or start the
 * ESP-IDF Wi-Fi driver.
 */
void wifi_service_config_default(wifi_service_config_t *config);

esp_err_t wifi_service_create(
    wifi_service_t **service,
    const wifi_service_config_t *config);

/*
 * initialize() and start() require a non-NULL service. They return
 * ESP_ERR_INVALID_ARG for NULL and ESP_ERR_INVALID_STATE for an invalid
 * lifecycle transition. They do not wait for a connection.
 */
esp_err_t wifi_service_initialize(wifi_service_t *service);
esp_err_t wifi_service_start(wifi_service_t *service);

/*
 * stop() is cooperative and idempotent after a successful stop. It disables
 * new event-sink calls, asks the worker to stop the driver, cancels pending
 * work and waits up to the configured timeout. The worker remains quiescent
 * while the service is STOPPED so that deinitialize() can ask the same worker
 * to deinitialize the driver. On ESP_ERR_TIMEOUT the object remains valid,
 * start() remains rejected, and a later stop() must complete before
 * deinitialize() or destroy() can release resources. destroy() propagates the
 * timeout and does not free the handle in that case.
 *
 * deinitialize() uses the same cooperative timeout. The driver deinitialize
 * operation is executed by the worker before handlers, interfaces and queues
 * are released. A timeout or driver error preserves the handle and resources;
 * a later deinitialize() may retry or complete an operation already in
 * progress. destroy() cannot release a service until deinitialize() and worker
 * termination are confirmed.
 */
esp_err_t wifi_service_stop(wifi_service_t *service);
esp_err_t wifi_service_deinitialize(wifi_service_t *service);
esp_err_t wifi_service_destroy(wifi_service_t *service);

/*
 * These operations enqueue non-blocking requests. Their return value reports
 * whether the request was accepted, not whether the Wi-Fi operation
 * completed. Completion and failure are reported through the event sink.
 *
 * disconnect() cancels the active Station attempt, retry and backoff. A
 * requested disconnect is reported with
 * WIFI_SERVICE_DISCONNECT_REASON_REQUESTED and does not schedule automatic
 * reconnection. A later connect() starts a new automatic profile selection.
 */
esp_err_t wifi_service_connect(wifi_service_t *service);
esp_err_t wifi_service_disconnect(wifi_service_t *service);
esp_err_t wifi_service_request_profile_change(
    wifi_service_t *service,
    uint32_t profile_id);

/*
 * start_softap() requires a non-NULL service and config. NULL arguments return
 * ESP_ERR_INVALID_ARG. It returns ESP_ERR_INVALID_STATE when the service is
 * not started or cannot enter a SoftAP transition, ESP_ERR_INVALID_SIZE for
 * invalid SSID/password lengths, ESP_ERR_INVALID_ARG for invalid security,
 * channel or client-limit combinations, ESP_ERR_NOT_SUPPORTED for an
 * unsupported security type, and ESP_ERR_TIMEOUT when the command queue is
 * full. The channel is validated against the active ESP-IDF regulatory
 * configuration; this API does not configure a region.
 *
 * The function copies config before returning. The caller retains ownership
 * of its input buffer and may clear it after return.
 */
esp_err_t wifi_service_start_softap(
    wifi_service_t *service,
    const wifi_service_softap_config_t *config);
esp_err_t wifi_service_stop_softap(wifi_service_t *service);

/*
 * Getters require non-NULL service and output pointers. NULL arguments return
 * ESP_ERR_INVALID_ARG; an uninitialized/deinitialized service returns
 * ESP_ERR_INVALID_STATE.
 *
 * Getters are thread-safe. Operational fields are copied while holding the
 * service state lock; diagnostic counters and fallback metadata are copied
 * under the diagnostic lock. Each protected domain is internally consistent.
 * A status snapshot and a network-info snapshot obtained by two separate
 * calls are not an atomic pair; use status.network when both values must
 * describe the same instant.
 */
esp_err_t wifi_service_get_status(
    wifi_service_t *service,
    wifi_service_status_t *status);
esp_err_t wifi_service_get_network_info(
    wifi_service_t *service,
    wifi_service_network_info_t *info);

/*
 * The service obtains redacted profile snapshots from ConfigManager.
 *
 * Valid arguments require service and count to be non-NULL. If capacity is
 * greater than zero, profiles must be non-NULL. If capacity is zero,
 * profiles may be NULL and the call is a size query; a non-NULL profiles
 * pointer is ignored in that case.
 *
 * If capacity is insufficient, *count receives the required capacity and the
 * function returns ESP_ERR_INVALID_SIZE without partially filling profiles.
 * SSIDs are raw byte sequences and are never NUL-terminated by contract.
 * An uninitialized/deinitialized service returns ESP_ERR_INVALID_STATE.
 */
esp_err_t wifi_service_get_profiles(
    wifi_service_t *service,
    wifi_service_profile_info_t *profiles,
    size_t capacity,
    size_t *count);
