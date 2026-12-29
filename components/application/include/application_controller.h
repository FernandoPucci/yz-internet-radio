#pragma once

#include "application_events.h"
#include "application_discovery.h"
#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "station_manager/station_manager.h"

#include <stddef.h>
#include <stdint.h>

typedef struct application_controller application_controller_t;

typedef struct {
    application_event_t event;
    uint64_t request_id;
    bool station_valid;
    station_t station;
} application_command_t;

typedef esp_err_t (*application_command_sink_t)(
    const application_command_t *command,
    void *context);
typedef esp_err_t (*application_system_sink_t)(
    const application_event_t *event,
    void *context);
typedef esp_err_t (*application_station_mutation_t)(
    station_manager_t *manager,
    void *context);
typedef esp_err_t (*application_station_mutation_sink_t)(
    station_manager_t *manager,
    application_station_mutation_t mutation,
    void *mutation_context,
    void *context);

#define APPLICATION_CATALOG_ERR_BASE 0x7300
#define APPLICATION_CATALOG_ERR_BUSY (APPLICATION_CATALOG_ERR_BASE + 1)
#define APPLICATION_CATALOG_ERR_STOP_FAILED (APPLICATION_CATALOG_ERR_BASE + 2)

typedef struct {
    uint32_t event_queue_length;
    uint32_t task_stack_size;
    UBaseType_t task_priority;
    uint32_t discovery_operation_timeout_ms;
    uint32_t discovery_stop_timeout_ms;
    station_manager_t *station_manager;
    application_station_mutation_sink_t station_mutation_sink;
    void *station_mutation_context;
    application_discovery_backend_t discovery_backend;
    application_command_sink_t command_sink;
    void *command_sink_context;
    application_system_sink_t system_sink;
    void *system_sink_context;
} application_controller_config_t;

#define APPLICATION_CONTROLLER_DEFAULT_QUEUE_LENGTH 32U
/*
 * The controller also dispatches audio commands synchronously. The metadata
 * snapshot and the Application -> AudioEngine -> transport call chain require
 * more stack than the original event-only controller. Playback commands carry
 * a complete station_t model, so leave headroom for the discovery-to-audio
 * handoff and its nested manager calls.
 */
#define APPLICATION_CONTROLLER_DEFAULT_TASK_STACK_SIZE 12288U
#define APPLICATION_CONTROLLER_DEFAULT_TASK_PRIORITY 5U
#define APPLICATION_CONTROLLER_DEFAULT_DISCOVERY_OPERATION_TIMEOUT_MS 120000U
#define APPLICATION_CONTROLLER_DEFAULT_DISCOVERY_STOP_TIMEOUT_MS 125000U

void application_controller_config_default(
    application_controller_config_t *config);

esp_err_t application_controller_create(
    application_controller_t **controller,
    const application_controller_config_t *config);

esp_err_t application_controller_start(
    application_controller_t *controller);

esp_err_t application_controller_stop(
    application_controller_t *controller);

esp_err_t application_controller_destroy(
    application_controller_t *controller);

esp_err_t application_controller_publish(
    application_controller_t *controller,
    const application_event_t *event);

esp_err_t application_controller_request_play(
    application_controller_t *controller,
    station_id_t station_id,
    bool temporary,
    application_event_origin_t origin);

esp_err_t application_controller_request_stop(
    application_controller_t *controller,
    application_event_origin_t origin);

esp_err_t application_controller_request_discovery_play(
    application_controller_t *controller,
    application_station_token_t token,
    application_event_origin_t origin);

esp_err_t application_controller_request_discovery_favorite(
    application_controller_t *controller,
    application_station_token_t token,
    application_event_origin_t origin);

esp_err_t application_controller_request_favorite(
    application_controller_t *controller,
    station_id_t station_id,
    application_event_origin_t origin);

esp_err_t application_controller_request_unfavorite(
    application_controller_t *controller,
    station_id_t station_id,
    application_event_origin_t origin);

/*
 * Publishes only the latest metadata value. This operation is non-blocking;
 * a new value replaces one that has not yet been consumed.
 */
esp_err_t application_controller_publish_audio_metadata(
    application_controller_t *controller,
    const char *metadata,
    size_t bytes);

/*
 * Updates only the latest decoded bitrate for the active playback session.
 * The update is synchronized with the application state and does not create
 * a central application event.
 */
esp_err_t application_controller_update_audio_bitrate(
    application_controller_t *controller,
    uint32_t bitrate_bps,
    uint64_t request_id,
    uint32_t session_generation);

/*
 * Publishes only the latest environmental snapshot. This operation is
 * non-blocking; a newer BMP280 value replaces a value that has not yet been
 * consumed by the controller.
 */
esp_err_t application_controller_publish_environmental(
    application_controller_t *controller,
    const application_environmental_state_t *environmental);

esp_err_t application_controller_get_state(
    application_controller_t *controller,
    application_state_t *state);

esp_err_t application_controller_request_search(
    application_controller_t *controller,
    const application_discovery_query_t *query,
    uint64_t *discovery_request_id);

esp_err_t application_controller_cancel_search(
    application_controller_t *controller,
    uint64_t discovery_request_id);

esp_err_t application_controller_get_discovery_state(
    application_controller_t *controller,
    application_discovery_state_t *state);

esp_err_t application_controller_get_discovery_result(
    application_controller_t *controller,
    application_station_token_t token,
    application_station_view_t *view);

esp_err_t application_controller_get_favorite_count(
    application_controller_t *controller,
    size_t *count);

esp_err_t application_controller_get_favorite_view(
    application_controller_t *controller,
    size_t index,
    application_station_view_t *view);

