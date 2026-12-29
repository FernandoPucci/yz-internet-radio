#include "application_controller.h"

#include "esp_check.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#ifdef ESP_PLATFORM
#include "esp_timer.h"
#else
#include <time.h>
#endif

#include <ctype.h>
#include <inttypes.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>

static const char *TAG = "application";
#define APPLICATION_CONTROLLER_DISCOVERY_QUEUE_LENGTH 1U
#define APPLICATION_CONTROLLER_DISCOVERY_HANDOFF_TIMEOUT_MS 10U

typedef struct {
    uint64_t request_id;
    uint32_t lifecycle_generation;
    esp_err_t result;
    application_discovery_page_t *page;
} discovery_completion_t;

typedef enum {
    DISCOVERY_HANDOFF_NONE = 0,
    DISCOVERY_HANDOFF_PENDING,
    DISCOVERY_HANDOFF_PUBLISHED,
    DISCOVERY_HANDOFF_PAGE_RELEASED,
} discovery_handoff_state_t;

typedef struct {
    uint64_t sequence;
    uint64_t request_id;
    uint32_t lifecycle_generation;
    esp_err_t result;
    discovery_handoff_state_t state;
    bool page_released;
} discovery_terminal_record_t;

struct application_controller {
    QueueHandle_t event_queue;
    QueueHandle_t metadata_queue;
    QueueHandle_t environmental_queue;
    SemaphoreHandle_t state_mutex;
    SemaphoreHandle_t stopped;
    TaskHandle_t task;
    application_controller_config_t config;
    application_state_t state;
    volatile bool running;
    bool task_started;
    bool transition_pending;
    uint64_t pending_request_id;
    application_event_type_t pending_command;
    bool pending_station_valid;
    station_t pending_station;
    bool retiring_session_valid;
    uint64_t retiring_request_id;
    uint32_t retiring_session_generation;
    SemaphoreHandle_t lifecycle_mutex;
    SemaphoreHandle_t discovery_mutex;
    SemaphoreHandle_t discovery_wakeup;
    SemaphoreHandle_t discovery_stopped;
    QueueHandle_t discovery_completion_queue;
    TaskHandle_t discovery_task;
    bool discovery_task_started;
    volatile bool discovery_running;
    volatile bool discovery_stop_requested;
    uint32_t lifecycle_generation;
    uint64_t next_discovery_request_id;
    bool discovery_active_valid;
    bool discovery_cancel_requested;
    application_discovery_query_t discovery_active_query;
    uint64_t discovery_active_request_id;
    bool discovery_pending_valid;
    application_discovery_query_t discovery_pending_query;
    uint64_t discovery_pending_request_id;
    application_discovery_page_t *discovery_page;
    uint64_t discovery_page_request_id;
    uint32_t discovery_page_generation;
    application_discovery_state_t discovery_state;
    application_discovery_page_t *discovery_mailbox_page;
    discovery_completion_t discovery_mailbox_completion;
    bool discovery_mailbox_valid;
    discovery_terminal_record_t discovery_terminal;
    uint64_t discovery_terminal_consumed_sequence;
    bool catalog_operation_pending;
    uint64_t next_catalog_operation_id;
    station_id_t catalog_station_id;
    uint8_t catalog_stop_attempts;
    uint64_t catalog_stop_request_id;
    /*
     * Keep the discovery model out of the application task stack. A station_t
     * is large enough to matter during the discovery-to-audio handoff.
     */
    station_t catalog_station_scratch;
};

static bool audio_event_matches_locked(
    const application_controller_t *controller,
    const application_event_t *event)
{
    const uint64_t request_id = event->payload.audio.request_id;
    const uint32_t session_generation =
        event->payload.audio.session_generation;
    const application_playback_state_t state =
        (application_playback_state_t)event->payload.audio.state;

    if (controller->state.playback_session_valid &&
        request_id == controller->state.active_playback_request_id &&
        session_generation == controller->state.active_session_generation) {
        return true;
    }
    if (controller->retiring_session_valid &&
        state == APPLICATION_PLAYBACK_STATE_ERROR &&
        request_id == controller->retiring_request_id &&
        session_generation == controller->retiring_session_generation) {
        return true;
    }

    if (controller->transition_pending &&
        request_id == controller->pending_request_id) {
        return true;
    }

    /*
     * Shutdown initiated outside the application command queue uses request
     * zero. It may complete the currently active session, but it must not
     * make an unrelated stale event current.
     */
    return request_id == 0U &&
           controller->state.playback_session_valid &&
           ((state == APPLICATION_PLAYBACK_STATE_STOPPING &&
             session_generation ==
                 controller->state.active_session_generation) ||
            (state == APPLICATION_PLAYBACK_STATE_STANDBY &&
             session_generation == 0U));
}

static void update_audio_state_locked(
    application_controller_t *controller,
    const application_event_t *event)
{
    if (!audio_event_matches_locked(controller, event)) {
        return;
    }

    const application_playback_state_t state =
        (application_playback_state_t)event->payload.audio.state;
    const uint64_t request_id = event->payload.audio.request_id;
    const uint32_t session_generation =
        event->payload.audio.session_generation;
    const bool active_identity =
        controller->state.playback_session_valid &&
        request_id == controller->state.active_playback_request_id &&
        session_generation == controller->state.active_session_generation;
    const bool retiring_identity =
        controller->retiring_session_valid &&
        request_id == controller->retiring_request_id &&
        session_generation == controller->retiring_session_generation;

    if (controller->transition_pending &&
        request_id == controller->pending_request_id) {
        if (controller->pending_command == APPLICATION_EVENT_AUDIO_PLAY &&
            (state == APPLICATION_PLAYBACK_STATE_CONNECTING ||
             state == APPLICATION_PLAYBACK_STATE_BUFFERING ||
             state == APPLICATION_PLAYBACK_STATE_PLAYING) &&
            session_generation != 0U) {
            controller->state.active_playback_request_id = request_id;
            controller->state.active_session_generation =
                session_generation;
            controller->state.playback_session_valid = true;
            if (controller->pending_station_valid) {
                controller->state.playback_station =
                    controller->pending_station;
                controller->state.playback_station_valid = true;
                controller->pending_station_valid = false;
            }
            controller->transition_pending = false;
        } else if (controller->pending_command == APPLICATION_EVENT_AUDIO_STOP &&
                   state == APPLICATION_PLAYBACK_STATE_STANDBY) {
            controller->state.active_playback_request_id = 0U;
            controller->state.active_session_generation = 0U;
            controller->state.playback_session_valid = false;
            controller->state.playback_station_valid = false;
            controller->pending_station_valid = false;
            controller->transition_pending = false;
        } else if (state == APPLICATION_PLAYBACK_STATE_STOPPING &&
                   (controller->pending_command == APPLICATION_EVENT_AUDIO_PLAY ||
                    controller->pending_command == APPLICATION_EVENT_AUDIO_STOP)) {
            /*
             * This is the commit point of a replacement/stop.  Events from
             * the previous session are no longer authoritative from here.
             * A replacement remains pending until its new generation is
             * published.
             */
            controller->state.active_playback_request_id = 0U;
            controller->state.active_session_generation = 0U;
            controller->state.playback_session_valid = false;
            if (controller->pending_command == APPLICATION_EVENT_AUDIO_PLAY &&
                controller->pending_station_valid) {
                controller->state.playback_station =
                    controller->pending_station;
                controller->state.playback_station_valid = true;
            }
        } else if (state == APPLICATION_PLAYBACK_STATE_ERROR &&
                   session_generation == 0U) {
            controller->state.active_playback_request_id = 0U;
            controller->state.active_session_generation = 0U;
            controller->state.playback_session_valid = false;
            if (controller->pending_command == APPLICATION_EVENT_AUDIO_PLAY &&
                controller->pending_station_valid) {
                controller->state.playback_station =
                    controller->pending_station;
                controller->state.playback_station_valid = true;
                controller->pending_station_valid = false;
            }
            controller->transition_pending = false;
        }
    }

    if (state == APPLICATION_PLAYBACK_STATE_ERROR &&
        active_identity) {
        controller->state.playback_session_valid = false;
        controller->state.active_playback_request_id = 0U;
        controller->state.active_session_generation = 0U;
    }
    if (state == APPLICATION_PLAYBACK_STATE_STOPPING &&
        active_identity) {
        controller->retiring_session_valid = true;
        controller->retiring_request_id = request_id;
        controller->retiring_session_generation = session_generation;
        controller->state.playback_session_valid = false;
        controller->state.active_playback_request_id = 0U;
        controller->state.active_session_generation = 0U;
    }
    if (state == APPLICATION_PLAYBACK_STATE_ERROR &&
        retiring_identity) {
        controller->retiring_session_valid = false;
        controller->retiring_request_id = 0U;
        controller->retiring_session_generation = 0U;
    }

    controller->state.playback_state = state;
    controller->state.playback_error = event->payload.audio.error;
    controller->state.audio_format_valid =
        event->payload.audio.format_valid;
    if (event->payload.audio.format_valid) {
        controller->state.audio_codec =
            (application_audio_codec_t)event->payload.audio.codec;
        controller->state.audio_sample_rate_hz =
            event->payload.audio.sample_rate_hz;
        controller->state.audio_channels =
            event->payload.audio.channels;
        controller->state.audio_bits_per_sample =
            event->payload.audio.bits_per_sample;
        controller->state.audio_bitrate_bps =
            event->payload.audio.bitrate_bps;
    } else {
        controller->state.audio_codec =
            APPLICATION_AUDIO_CODEC_UNKNOWN;
        controller->state.audio_sample_rate_hz = 0U;
        controller->state.audio_channels = 0U;
        controller->state.audio_bits_per_sample = 0U;
        controller->state.audio_bitrate_bps = 0U;
    }
    if (state == APPLICATION_PLAYBACK_STATE_CONNECTING ||
        state == APPLICATION_PLAYBACK_STATE_STANDBY ||
        state == APPLICATION_PLAYBACK_STATE_ERROR) {
        controller->state.audio_metadata_valid = false;
        controller->state.audio_metadata_truncated = false;
        controller->state.audio_metadata_bytes = 0U;
        controller->state.audio_metadata[0] = '\0';
    }
    if (state == APPLICATION_PLAYBACK_STATE_STANDBY &&
        !controller->transition_pending) {
        controller->state.playback_station_valid = false;
    }
}

static void record_command_error(
    application_controller_t *controller,
    uint64_t request_id,
    esp_err_t error)
{
    if (xSemaphoreTake(controller->state_mutex, portMAX_DELAY) != pdTRUE) {
        return;
    }
    controller->state.last_command_error_request_id = request_id;
    controller->state.last_command_error = (int32_t)error;
    xSemaphoreGive(controller->state_mutex);
}

static esp_err_t resolve_playback_station(
    application_controller_t *controller,
    const application_event_t *event,
    station_t *station)
{
    if (controller->config.station_manager == NULL ||
        station == NULL) {
        return ESP_ERR_INVALID_STATE;
    }

    const station_id_t station_id = event->payload.command.station_id;
    if (station_id == 0U) {
        return STATION_MANAGER_ERR_INVALID_ID;
    }

    esp_err_t err;
    if (event->payload.command.temporary) {
        err = station_manager_get_selected(
            controller->config.station_manager,
            station);
        if (err != ESP_OK) {
            return err;
        }
        if (station->id != station_id || station->favorite) {
            return ESP_ERR_NOT_FOUND;
        }
    } else {
        err = station_manager_get(
            controller->config.station_manager,
            station_id,
            station);
        if (err != ESP_OK) {
            return err;
        }
        if (!station->favorite) {
            return STATION_MANAGER_ERR_INVALID_STATION;
        }
    }
    if (station->delivery == STATION_DELIVERY_HLS) {
        return ESP_ERR_NOT_SUPPORTED;
    }
    if (station->codec[0] != '\0') {
        char codec[STATION_CODEC_MAX_LEN + 1U];
        (void)snprintf(codec, sizeof(codec), "%s", station->codec);
        for (size_t index = 0U; codec[index] != '\0'; ++index) {
            if (codec[index] >= 'A' && codec[index] <= 'Z') {
                codec[index] = (char)(codec[index] - 'A' + 'a');
            }
        }
        if (strcmp(codec, "aac") != 0 &&
            strcmp(codec, "he-aac") != 0 &&
            strcmp(codec, "aacp") != 0) {
            return ESP_ERR_NOT_SUPPORTED;
        }
    }
    return ESP_OK;
}

static esp_err_t dispatch_audio_command(
    application_controller_t *controller,
    const application_event_t *event,
    uint64_t *request_id_out)
{
    if (controller == NULL || event == NULL ||
        (event->type != APPLICATION_EVENT_AUDIO_PLAY &&
         event->type != APPLICATION_EVENT_AUDIO_STOP &&
         event->type != APPLICATION_EVENT_AUDIO_TEST_TOGGLE)) {
        return ESP_ERR_INVALID_ARG;
    }

    application_command_t command = {
        .event = *event,
    };
    if (xSemaphoreTake(controller->state_mutex, portMAX_DELAY) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }
    command.request_id =
        event->type == APPLICATION_EVENT_AUDIO_TEST_TOGGLE
            ? 0U
            : ++controller->state.last_command_request_id;
    xSemaphoreGive(controller->state_mutex);

    if (controller->config.command_sink == NULL) {
        if (event->type == APPLICATION_EVENT_AUDIO_PLAY ||
            event->type == APPLICATION_EVENT_AUDIO_STOP) {
            record_command_error(
                controller,
                command.request_id,
                ESP_ERR_INVALID_STATE);
        }
        return ESP_ERR_INVALID_STATE;
    }

    if (event->type == APPLICATION_EVENT_AUDIO_PLAY) {
        const esp_err_t resolve_err = resolve_playback_station(
            controller,
            event,
            &command.station);
        if (resolve_err != ESP_OK) {
            record_command_error(
                controller,
                command.request_id,
                resolve_err);
            ESP_LOGW(
                TAG,
                "playback station resolution failed: %s",
                esp_err_to_name(resolve_err));
            return resolve_err;
        }
        command.station_valid = true;
    }

    const esp_err_t err = controller->config.command_sink(
        &command,
        controller->config.command_sink_context);
    if (err != ESP_OK) {
        if (event->type == APPLICATION_EVENT_AUDIO_PLAY ||
            event->type == APPLICATION_EVENT_AUDIO_STOP) {
            record_command_error(controller, command.request_id, err);
        }
        ESP_LOGW(
            TAG,
            "application command failed: %s",
            esp_err_to_name(err));
        return err;
    }

    if (event->type == APPLICATION_EVENT_AUDIO_PLAY ||
        event->type == APPLICATION_EVENT_AUDIO_STOP) {
        if (xSemaphoreTake(controller->state_mutex, portMAX_DELAY) ==
            pdTRUE) {
            controller->transition_pending = true;
            controller->pending_request_id = command.request_id;
            controller->pending_command = event->type;
            if (event->type == APPLICATION_EVENT_AUDIO_PLAY) {
                controller->pending_station = command.station;
                controller->pending_station_valid = true;
                /*
                 * Keep the selected station visible during the handoff.
                 * Audio metadata may arrive later (and may be empty), so the
                 * UI must not depend on the first decoder event to identify
                 * the station.
                 */
                controller->state.playback_station = command.station;
                controller->state.playback_station_valid = true;
            } else {
                controller->pending_station_valid = false;
            }
            xSemaphoreGive(controller->state_mutex);
        }
    }
    if (request_id_out != NULL) {
        *request_id_out = command.request_id;
    }
    return ESP_OK;
}

static void catalog_process_audio_event(
    application_controller_t *controller,
    const application_event_t *event);
static void catalog_process_command(
    application_controller_t *controller,
    const application_event_t *event);
static bool discovery_backend_model_valid(
    const application_discovery_backend_t *backend);
static esp_err_t copy_discovery_station_model(
    application_controller_t *controller,
    application_station_token_t token,
    station_t *station);

static void update_state(
    application_controller_t *controller,
    const application_event_t *event)
{
    bool dispatch_system_event = false;
    bool dispatch_audio = false;
    bool dispatch_catalog = false;

    if (xSemaphoreTake(controller->state_mutex, portMAX_DELAY) != pdTRUE) {
        return;
    }

    controller->state.last_event = event->type;
    controller->state.last_origin = event->origin;
    controller->state.last_event_timestamp_us = event->timestamp_us;

    switch (event->type) {
    case APPLICATION_EVENT_INPUT_ROTATE_CW:
        ++controller->state.rotate_cw_count;
        if (controller->state.button_pressed) {
            ++controller->state.navigation_gesture_count;
            controller->state.navigation_gesture_direction = 1;
        }
        break;
    case APPLICATION_EVENT_INPUT_ROTATE_CCW:
        ++controller->state.rotate_ccw_count;
        if (controller->state.button_pressed) {
            ++controller->state.navigation_gesture_count;
            controller->state.navigation_gesture_direction = -1;
        }
        break;
    case APPLICATION_EVENT_INPUT_BUTTON_PRESSED:
        ++controller->state.button_press_count;
        controller->state.button_pressed = true;
        break;
    case APPLICATION_EVENT_INPUT_BUTTON_RELEASED:
        ++controller->state.button_release_count;
        controller->state.button_pressed = false;
        break;
    case APPLICATION_EVENT_INPUT_BUTTON_CLICK:
        ++controller->state.button_click_count;
        break;
    case APPLICATION_EVENT_INPUT_BUTTON_LONG_PRESS:
        ++controller->state.button_long_press_count;
        break;
    case APPLICATION_EVENT_AUDIO_TEST_TOGGLE:
    case APPLICATION_EVENT_AUDIO_PLAY:
    case APPLICATION_EVENT_AUDIO_STOP:
        dispatch_audio = true;
        break;
    case APPLICATION_EVENT_AUDIO_STATE_CHANGED:
        if (event->payload.audio.state >=
                APPLICATION_PLAYBACK_STATE_STANDBY &&
            event->payload.audio.state <= APPLICATION_PLAYBACK_STATE_ERROR) {
            update_audio_state_locked(controller, event);
        }
        break;
    case APPLICATION_EVENT_DISCOVERY_PLAY:
    case APPLICATION_EVENT_DISCOVERY_FAVORITE:
    case APPLICATION_EVENT_STATION_FAVORITE:
    case APPLICATION_EVENT_STATION_UNFAVORITE:
        dispatch_catalog = true;
        break;
    case APPLICATION_EVENT_NONE:
    default:
        break;
    }

    xSemaphoreGive(controller->state_mutex);

    if (event->type == APPLICATION_EVENT_INPUT_ROTATE_CW ||
        event->type == APPLICATION_EVENT_INPUT_ROTATE_CCW ||
        event->type == APPLICATION_EVENT_INPUT_BUTTON_PRESSED ||
        event->type == APPLICATION_EVENT_INPUT_BUTTON_RELEASED ||
        event->type == APPLICATION_EVENT_INPUT_BUTTON_CLICK ||
        event->type == APPLICATION_EVENT_INPUT_BUTTON_LONG_PRESS) {
        dispatch_system_event = true;
    }

    if (dispatch_system_event &&
        controller->config.system_sink != NULL) {
        const esp_err_t err = controller->config.system_sink(
            event,
            controller->config.system_sink_context);
        if (err != ESP_OK) {
            ESP_LOGW(
                TAG,
                "application system event failed: %s",
                esp_err_to_name(err));
        }
    }

    if (dispatch_audio) {
        (void)dispatch_audio_command(controller, event, NULL);
    }
    if (event->type == APPLICATION_EVENT_AUDIO_STATE_CHANGED) {
        catalog_process_audio_event(controller, event);
    }
    if (dispatch_catalog) {
        catalog_process_command(controller, event);
    }
}

typedef struct {
    station_t station;
    station_id_t created_id;
} catalog_add_context_t;

typedef struct {
    station_id_t station_id;
    bool favorite;
} catalog_favorite_context_t;

static esp_err_t catalog_add_mutation(
    station_manager_t *manager,
    void *context)
{
    catalog_add_context_t *add = (catalog_add_context_t *)context;
    return station_manager_add(
        manager,
        &add->station,
        &add->created_id);
}

static esp_err_t catalog_set_favorite_mutation(
    station_manager_t *manager,
    void *context)
{
    const catalog_favorite_context_t *favorite =
        (const catalog_favorite_context_t *)context;
    return station_manager_set_favorite(
        manager,
        favorite->station_id,
        favorite->favorite);
}

static esp_err_t catalog_begin(
    application_controller_t *controller,
    application_catalog_operation_state_t state,
    uint64_t *operation_id)
{
    if (xSemaphoreTake(controller->state_mutex, portMAX_DELAY) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }
    if (controller->catalog_operation_pending) {
        xSemaphoreGive(controller->state_mutex);
        return APPLICATION_CATALOG_ERR_BUSY;
    }
    ++controller->next_catalog_operation_id;
    if (controller->next_catalog_operation_id == 0U) {
        controller->next_catalog_operation_id = 1U;
    }
    controller->catalog_operation_pending = true;
    controller->state.last_catalog_operation_id =
        controller->next_catalog_operation_id;
    controller->state.catalog_operation_state = state;
    controller->state.catalog_operation_error = ESP_OK;
    if (operation_id != NULL) {
        *operation_id = controller->next_catalog_operation_id;
    }
    xSemaphoreGive(controller->state_mutex);
    return ESP_OK;
}

static void catalog_finish(
    application_controller_t *controller,
    esp_err_t result)
{
    controller->catalog_operation_pending = false;
    controller->catalog_stop_request_id = 0U;
    controller->catalog_stop_attempts = 0U;
    if (xSemaphoreTake(controller->state_mutex, portMAX_DELAY) != pdTRUE) {
        return;
    }
    controller->state.catalog_operation_error = result;
    controller->state.catalog_operation_state =
        result == ESP_OK
            ? APPLICATION_CATALOG_OPERATION_COMPLETED
            : APPLICATION_CATALOG_OPERATION_ERROR;
    xSemaphoreGive(controller->state_mutex);
}

static esp_err_t catalog_persist_favorite(
    application_controller_t *controller,
    const station_t *station)
{
    if (controller->config.station_manager == NULL ||
        controller->config.station_mutation_sink == NULL ||
        station == NULL) {
        return ESP_ERR_INVALID_STATE;
    }

    station_t selected;
    const bool selected_is_same =
        station_manager_get_selected(
            controller->config.station_manager,
            &selected) == ESP_OK &&
        !selected.favorite &&
        strcmp(selected.stream_url, station->stream_url) == 0 &&
        strcmp(selected.provider_id, station->provider_id) == 0;

    if (selected_is_same) {
        catalog_favorite_context_t context = {
            .station_id = selected.id,
            .favorite = true,
        };
        return controller->config.station_mutation_sink(
            controller->config.station_manager,
            catalog_set_favorite_mutation,
            &context,
            controller->config.station_mutation_context);
    }

    catalog_add_context_t context = {
        .station = *station,
    };
    context.station.id = 0U;
    context.station.favorite = false;
    return controller->config.station_mutation_sink(
        controller->config.station_manager,
        catalog_add_mutation,
        &context,
        controller->config.station_mutation_context);
}

static esp_err_t catalog_persist_unfavorite(
    application_controller_t *controller,
    station_id_t station_id)
{
    if (controller->config.station_manager == NULL ||
        controller->config.station_mutation_sink == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    catalog_favorite_context_t context = {
        .station_id = station_id,
        .favorite = false,
    };
    return controller->config.station_mutation_sink(
        controller->config.station_manager,
        catalog_set_favorite_mutation,
        &context,
        controller->config.station_mutation_context);
}

static esp_err_t catalog_request_stop_attempt(
    application_controller_t *controller)
{
    application_event_t stop = {
        .type = APPLICATION_EVENT_AUDIO_STOP,
        .origin = APPLICATION_EVENT_ORIGIN_UI,
    };
    ++controller->catalog_stop_attempts;
    uint64_t request_id = 0U;
    const esp_err_t err = dispatch_audio_command(
        controller,
        &stop,
        &request_id);
    if (err == ESP_OK) {
        controller->catalog_stop_request_id = request_id;
    }
    return err;
}

static void catalog_fail_stop(
    application_controller_t *controller,
    esp_err_t error)
{
    (void)error;
    catalog_finish(controller, APPLICATION_CATALOG_ERR_STOP_FAILED);
}

static void catalog_process_audio_event(
    application_controller_t *controller,
    const application_event_t *event)
{
    if (!controller->catalog_operation_pending ||
        controller->catalog_stop_request_id == 0U ||
        event == NULL ||
        event->payload.audio.request_id !=
            controller->catalog_stop_request_id) {
        return;
    }

    const application_playback_state_t state =
        (application_playback_state_t)event->payload.audio.state;
    if (state == APPLICATION_PLAYBACK_STATE_STANDBY) {
        const esp_err_t err = catalog_persist_unfavorite(
            controller,
            controller->catalog_station_id);
        catalog_finish(controller, err);
    } else if (state == APPLICATION_PLAYBACK_STATE_ERROR) {
        if (controller->catalog_stop_attempts < 2U) {
            if (catalog_request_stop_attempt(controller) != ESP_OK) {
                if (controller->catalog_stop_attempts < 2U) {
                    if (catalog_request_stop_attempt(controller) != ESP_OK) {
                        catalog_fail_stop(controller, ESP_FAIL);
                    }
                } else {
                    catalog_fail_stop(controller, ESP_FAIL);
                }
            }
        } else {
            catalog_fail_stop(controller, ESP_FAIL);
        }
    }
}

static void catalog_process_discovery_play(
    application_controller_t *controller,
    const application_event_t *event)
{
    if (!discovery_backend_model_valid(
            &controller->config.discovery_backend)) {
        record_command_error(
            controller,
            0U,
            ESP_ERR_NOT_SUPPORTED);
        return;
    }
    station_t *station = &controller->catalog_station_scratch;
    const application_station_token_t token = {
        .discovery_request_id =
            event->payload.discovery.discovery_request_id,
        .page_generation = event->payload.discovery.page_generation,
        .result_index = event->payload.discovery.result_index,
    };
    esp_err_t err = copy_discovery_station_model(
        controller,
        token,
        station);
    if (err == ESP_OK && station->delivery == STATION_DELIVERY_HLS) {
        err = ESP_ERR_NOT_SUPPORTED;
    }
    if (err == ESP_OK && station->codec[0] != '\0') {
        char codec[STATION_CODEC_MAX_LEN + 1U];
        (void)snprintf(codec, sizeof(codec), "%s", station->codec);
        for (size_t index = 0U; codec[index] != '\0'; ++index) {
            if (codec[index] >= 'A' && codec[index] <= 'Z') {
                codec[index] = (char)(codec[index] - 'A' + 'a');
            }
        }
        if (strcmp(codec, "aac") != 0 &&
            strcmp(codec, "he-aac") != 0 &&
            strcmp(codec, "aacp") != 0) {
            err = ESP_ERR_NOT_SUPPORTED;
        }
    }
    if (err != ESP_OK) {
        record_command_error(controller, 0U, err);
        return;
    }
    err = station_manager_select_temporary(
        controller->config.station_manager,
        station);
    if (err != ESP_OK) {
        record_command_error(controller, 0U, err);
        return;
    }
    err = station_manager_get_selected(
        controller->config.station_manager,
        station);
    if (err != ESP_OK) {
        record_command_error(controller, 0U, err);
        return;
    }
    const application_event_t play = {
        .type = APPLICATION_EVENT_AUDIO_PLAY,
        .origin = event->origin,
        .payload = {
            .command = {
                .station_id = station->id,
                .temporary = true,
            },
        },
        .timestamp_us = event->timestamp_us,
    };
    /*
     * Do not enter the audio command path recursively while processing the
     * discovery event.  The audio engine may synchronously inspect or publish
     * state, and keeping this work in the controller queue avoids holding the
     * catalog/event-processing context across that handoff.
     */
    if (application_controller_publish(controller, &play) != ESP_OK) {
        record_command_error(controller, 0U, ESP_ERR_TIMEOUT);
    }
}

static void catalog_process_command(
    application_controller_t *controller,
    const application_event_t *event)
{
    if (event->type == APPLICATION_EVENT_DISCOVERY_PLAY) {
        catalog_process_discovery_play(controller, event);
        return;
    }
    if (controller->catalog_operation_pending) {
        record_command_error(controller, 0U, APPLICATION_CATALOG_ERR_BUSY);
        return;
    }

    if (event->type == APPLICATION_EVENT_DISCOVERY_FAVORITE) {
        if (!discovery_backend_model_valid(
                &controller->config.discovery_backend)) {
            record_command_error(controller, 0U, ESP_ERR_NOT_SUPPORTED);
            return;
        }
        station_t station;
        const application_station_token_t token = {
            .discovery_request_id =
                event->payload.discovery.discovery_request_id,
            .page_generation = event->payload.discovery.page_generation,
            .result_index = event->payload.discovery.result_index,
        };
        esp_err_t err = copy_discovery_station_model(
            controller,
            token,
            &station);
        if (err != ESP_OK) {
            record_command_error(controller, 0U, err);
            return;
        }
        if (catalog_begin(
                controller,
                APPLICATION_CATALOG_OPERATION_FAVORITING,
                NULL) != ESP_OK) {
            record_command_error(
                controller,
                0U,
                APPLICATION_CATALOG_ERR_BUSY);
            return;
        }
        err = catalog_persist_favorite(controller, &station);
        catalog_finish(controller, err);
        return;
    }

    const station_id_t station_id = event->payload.station.station_id;
    station_t station;
    esp_err_t err = station_manager_get(
        controller->config.station_manager,
        station_id,
        &station);
    if (err != ESP_OK) {
        record_command_error(controller, 0U, err);
        return;
    }

    if (event->type == APPLICATION_EVENT_STATION_FAVORITE) {
        if (catalog_begin(
                controller,
                APPLICATION_CATALOG_OPERATION_FAVORITING,
                NULL) != ESP_OK) {
            record_command_error(
                controller,
                0U,
                APPLICATION_CATALOG_ERR_BUSY);
            return;
        }
        err = catalog_persist_favorite(controller, &station);
        catalog_finish(controller, err);
        return;
    }

    if (event->type != APPLICATION_EVENT_STATION_UNFAVORITE ||
        !station.favorite) {
        record_command_error(
            controller,
            0U,
            event->type == APPLICATION_EVENT_STATION_UNFAVORITE
                ? STATION_MANAGER_ERR_INVALID_STATION
                : ESP_ERR_NOT_SUPPORTED);
        return;
    }
    if (catalog_begin(
            controller,
            APPLICATION_CATALOG_OPERATION_UNFAVORITING,
            NULL) != ESP_OK) {
        record_command_error(controller, 0U, APPLICATION_CATALOG_ERR_BUSY);
        return;
    }
    controller->catalog_station_id = station_id;

    bool active = false;
    if (xSemaphoreTake(controller->state_mutex, portMAX_DELAY) == pdTRUE) {
        active = controller->state.playback_session_valid &&
            controller->state.playback_station_valid &&
            controller->state.playback_station.id == station_id;
        xSemaphoreGive(controller->state_mutex);
    }
    if (!active) {
        err = catalog_persist_unfavorite(controller, station_id);
        catalog_finish(controller, err);
        return;
    }

    if (xSemaphoreTake(controller->state_mutex, portMAX_DELAY) == pdTRUE) {
        controller->state.catalog_operation_state =
            APPLICATION_CATALOG_OPERATION_STOPPING;
        xSemaphoreGive(controller->state_mutex);
    }
    if (catalog_request_stop_attempt(controller) != ESP_OK) {
        if (catalog_request_stop_attempt(controller) != ESP_OK) {
            catalog_fail_stop(controller, ESP_FAIL);
        }
    }
}

static void station_to_application_view(
    const station_t *station,
    application_station_view_t *view)
{
    *view = (application_station_view_t) {
        .station_id = station->id,
        .bitrate_bps = station->bitrate_bps,
        .bitrate_valid = station->bitrate_bps > 0U,
        .delivery =
            station->delivery == STATION_DELIVERY_HLS
                ? APPLICATION_STATION_DELIVERY_HLS
                : station->delivery == STATION_DELIVERY_DIRECT_STREAM
                      ? APPLICATION_STATION_DELIVERY_DIRECT_STREAM
                      : APPLICATION_STATION_DELIVERY_UNKNOWN,
        .compatibility = APPLICATION_STATION_COMPATIBILITY_UNKNOWN,
    };
    (void)snprintf(view->name, sizeof(view->name), "%s", station->name);
    (void)snprintf(
        view->country_code,
        sizeof(view->country_code),
        "%s",
        station->country_code);
    (void)snprintf(
        view->country,
        sizeof(view->country),
        "%s",
        station->country);
    (void)snprintf(view->codec, sizeof(view->codec), "%s", station->codec);
    size_t tag_length = 0U;
    for (size_t index = 0U; index < STATION_MAX_TAGS; ++index) {
        if (station->tags[index][0] == '\0') {
            continue;
        }
        const char *separator = tag_length == 0U ? "" : ", ";
        const int written = snprintf(
            &view->tags[tag_length],
            sizeof(view->tags) - tag_length,
            "%s%s",
            separator,
            station->tags[index]);
        if (written < 0 ||
            (size_t)written >= sizeof(view->tags) - tag_length) {
            break;
        }
        tag_length += (size_t)written;
    }
}

static void update_metadata(
    application_controller_t *controller,
    const application_audio_metadata_t *metadata)
{
    if (xSemaphoreTake(controller->state_mutex, portMAX_DELAY) != pdTRUE) {
        return;
    }
    controller->state.audio_metadata_valid = metadata->bytes > 0U;
    controller->state.audio_metadata_truncated = metadata->truncated;
    controller->state.audio_metadata_bytes = metadata->bytes;
    if (metadata->bytes > 0U) {
        memcpy(
            controller->state.audio_metadata,
            metadata->text,
            metadata->bytes);
        controller->state.audio_metadata[metadata->bytes] = '\0';
    } else {
        controller->state.audio_metadata[0] = '\0';
    }
    xSemaphoreGive(controller->state_mutex);
}

static void update_environmental(
    application_controller_t *controller,
    const application_environmental_state_t *environmental)
{
    if (xSemaphoreTake(controller->state_mutex, portMAX_DELAY) != pdTRUE) {
        return;
    }
    controller->state.environmental = *environmental;
    xSemaphoreGive(controller->state_mutex);
}

static uint64_t controller_monotonic_time_us(void)
{
#ifdef ESP_PLATFORM
    return (uint64_t)esp_timer_get_time();
#else
    struct timespec time;
    (void)clock_gettime(CLOCK_MONOTONIC, &time);
    return (uint64_t)time.tv_sec * 1000000ULL +
           (uint64_t)time.tv_nsec / 1000ULL;
#endif
}

static bool discovery_backend_valid(
    const application_discovery_backend_t *backend)
{
    return backend != NULL &&
           backend->search != NULL &&
           backend->page_get_info != NULL &&
           backend->page_copy_station != NULL &&
           backend->page_release != NULL &&
           backend->cancel != NULL;
}

static bool discovery_backend_model_valid(
    const application_discovery_backend_t *backend)
{
    return discovery_backend_valid(backend) &&
           backend->page_copy_station_model != NULL;
}

static void discovery_release_page(
    application_controller_t *controller,
    application_discovery_page_t *page)
{
    if (page != NULL &&
        controller->config.discovery_backend.page_release != NULL) {
        controller->config.discovery_backend.page_release(
            page,
            controller->config.discovery_backend.context);
    }
}

static esp_err_t copy_discovery_station_model(
    application_controller_t *controller,
    application_station_token_t token,
    station_t *station)
{
    if (controller == NULL || station == NULL ||
        !discovery_backend_model_valid(
            &controller->config.discovery_backend)) {
        return ESP_ERR_INVALID_STATE;
    }
    if (xSemaphoreTake(controller->discovery_mutex, portMAX_DELAY) !=
        pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }
    const bool valid =
        controller->discovery_state.page_valid &&
        controller->discovery_page != NULL &&
        token.discovery_request_id ==
            controller->discovery_page_request_id &&
        token.discovery_request_id ==
            controller->discovery_state.discovery_request_id &&
        token.page_generation == controller->discovery_page_generation &&
        token.result_index < controller->discovery_state.count;
    if (!valid) {
        xSemaphoreGive(controller->discovery_mutex);
        return APPLICATION_DISCOVERY_ERR_RESULT_EXPIRED;
    }
    const esp_err_t err =
        controller->config.discovery_backend.page_copy_station_model(
            controller->discovery_page,
            token.result_index,
            station,
            controller->config.discovery_backend.context);
    xSemaphoreGive(controller->discovery_mutex);
    return err;
}

static void discovery_record_terminal_locked(
    application_controller_t *controller,
    uint64_t request_id,
    uint32_t lifecycle_generation,
    esp_err_t result,
    discovery_handoff_state_t state,
    bool page_released)
{
    ++controller->discovery_terminal.sequence;
    controller->discovery_terminal.request_id = request_id;
    controller->discovery_terminal.lifecycle_generation =
        lifecycle_generation;
    controller->discovery_terminal.result = result;
    controller->discovery_terminal.state = state;
    controller->discovery_terminal.page_released = page_released;
}

static void discovery_apply_result_locked(
    application_controller_t *controller,
    uint64_t request_id,
    uint32_t lifecycle_generation,
    esp_err_t result,
    const application_discovery_page_info_t *info)
{
    if (lifecycle_generation != controller->lifecycle_generation ||
        request_id != controller->discovery_state.discovery_request_id) {
        return;
    }

    controller->discovery_state.last_error = result;
    controller->discovery_state.page_valid = false;
    controller->discovery_state.count = 0U;
    controller->discovery_state.has_more = false;

    if (result == ESP_OK && info != NULL) {
        controller->discovery_state.offset = info->offset;
        controller->discovery_state.limit = info->limit;
        controller->discovery_state.count = info->count;
        controller->discovery_state.has_more = info->has_more;
        controller->discovery_state.page_valid = info->count > 0U;
        controller->discovery_state.phase =
            info->count > 0U
                ? APPLICATION_DISCOVERY_READY
                : APPLICATION_DISCOVERY_EMPTY;
        controller->discovery_state.last_error = ESP_OK;
        return;
    }

    controller->discovery_state.phase =
        result == APPLICATION_DISCOVERY_ERR_CANCELLED
            ? APPLICATION_DISCOVERY_CANCELLED
            : result == APPLICATION_DISCOVERY_ERR_DEADLINE
                  ? APPLICATION_DISCOVERY_TIMEOUT
                  : APPLICATION_DISCOVERY_ERROR;
}

static void discovery_reconcile_terminal(
    application_controller_t *controller)
{
    if (xSemaphoreTake(controller->discovery_mutex, 0U) != pdTRUE) {
        return;
    }

    const discovery_terminal_record_t terminal =
        controller->discovery_terminal;
    if (terminal.sequence == 0U ||
        terminal.sequence <= controller->discovery_terminal_consumed_sequence) {
        xSemaphoreGive(controller->discovery_mutex);
        return;
    }

    controller->discovery_terminal_consumed_sequence = terminal.sequence;
    if (terminal.state == DISCOVERY_HANDOFF_PAGE_RELEASED) {
        discovery_apply_result_locked(
            controller,
            terminal.request_id,
            terminal.lifecycle_generation,
            terminal.result,
            NULL);
    }
    xSemaphoreGive(controller->discovery_mutex);
}

static application_discovery_page_t *discovery_process_completion_locked(
    application_controller_t *controller,
    const discovery_completion_t *completion)
{
    if (completion == NULL) {
        return NULL;
    }

    application_discovery_page_info_t info = {0};
    esp_err_t result = completion->result;
    if (result == ESP_OK && completion->page != NULL) {
        result = controller->config.discovery_backend.page_get_info(
            completion->page,
            &info,
            controller->config.discovery_backend.context);
    }

    const bool current =
        completion->lifecycle_generation == controller->lifecycle_generation &&
        completion->request_id ==
            controller->discovery_state.discovery_request_id;
    application_discovery_page_t *page_to_release = NULL;

    if (current && result == ESP_OK && completion->page != NULL) {
        page_to_release = controller->discovery_page;
        controller->discovery_page = completion->page;
        controller->discovery_page_request_id = completion->request_id;
        ++controller->discovery_page_generation;
        controller->discovery_state.page_generation =
            controller->discovery_page_generation;
        discovery_apply_result_locked(
            controller,
            completion->request_id,
            completion->lifecycle_generation,
            ESP_OK,
            &info);
    } else {
        discovery_apply_result_locked(
            controller,
            completion->request_id,
            completion->lifecycle_generation,
            result,
            NULL);
        page_to_release = completion->page;
    }
    return page_to_release;
}

static void discovery_process_deliveries(
    application_controller_t *controller)
{
    discovery_completion_t completion;
    if (xSemaphoreTake(controller->discovery_mutex, 0U) == pdTRUE) {
        if (controller->discovery_mailbox_valid) {
            completion = controller->discovery_mailbox_completion;
            controller->discovery_mailbox_completion =
                (discovery_completion_t){0};
            controller->discovery_mailbox_page = NULL;
            controller->discovery_mailbox_valid = false;
            /*
             * Apply the handoff while holding the lock we already own.  The
             * previous implementation released the mutex and immediately
             * acquired it again, which allowed the worker and UI provider to
             * contend indefinitely during a playback click.
             */
            application_discovery_page_t *page_to_release =
                discovery_process_completion_locked(
                    controller,
                    &completion);
            xSemaphoreGive(controller->discovery_mutex);
            if (page_to_release != NULL) {
                discovery_release_page(controller, page_to_release);
            }
        } else {
            xSemaphoreGive(controller->discovery_mutex);
        }
    }
    discovery_reconcile_terminal(controller);
}

static void discovery_publish_completion(
    application_controller_t *controller,
    const discovery_completion_t *completion)
{
    bool published = false;
    if (xSemaphoreTake(
            controller->discovery_mutex,
            pdMS_TO_TICKS(
                APPLICATION_CONTROLLER_DISCOVERY_HANDOFF_TIMEOUT_MS)) ==
        pdTRUE) {
        if (!controller->discovery_mailbox_valid) {
            controller->discovery_mailbox_completion = *completion;
            controller->discovery_mailbox_page = completion->page;
            controller->discovery_mailbox_valid = true;
            published = true;
            discovery_record_terminal_locked(
                controller,
                completion->request_id,
                completion->lifecycle_generation,
                completion->result,
                DISCOVERY_HANDOFF_PUBLISHED,
                false);
        }
        xSemaphoreGive(controller->discovery_mutex);
    }

    if (!published) {
        if (completion->page != NULL) {
            discovery_release_page(controller, completion->page);
        }
        if (xSemaphoreTake(
                controller->discovery_mutex,
                pdMS_TO_TICKS(
                    APPLICATION_CONTROLLER_DISCOVERY_HANDOFF_TIMEOUT_MS)) ==
            pdTRUE) {
            discovery_record_terminal_locked(
                controller,
                completion->request_id,
                completion->lifecycle_generation,
                completion->result == ESP_OK
                    ? ESP_ERR_TIMEOUT
                    : completion->result,
                DISCOVERY_HANDOFF_PAGE_RELEASED,
                true);
            xSemaphoreGive(controller->discovery_mutex);
        }
    }
}

static void discovery_worker(void *context)
{
    application_controller_t *controller =
        (application_controller_t *)context;

    while (controller->discovery_running) {
        (void)xSemaphoreTake(
            controller->discovery_wakeup,
            pdMS_TO_TICKS(100U));
        if (controller->discovery_stop_requested) {
            break;
        }

        application_discovery_query_t query;
        uint64_t request_id = 0U;
        uint32_t lifecycle_generation = 0U;
        bool should_search = false;
        if (xSemaphoreTake(
                controller->discovery_mutex,
                pdMS_TO_TICKS(
                    APPLICATION_CONTROLLER_DISCOVERY_HANDOFF_TIMEOUT_MS)) ==
            pdTRUE) {
            if (!controller->discovery_active_valid &&
                controller->discovery_pending_valid &&
                !controller->discovery_stop_requested) {
                controller->discovery_active_query =
                    controller->discovery_pending_query;
                controller->discovery_active_request_id =
                    controller->discovery_pending_request_id;
                controller->discovery_active_valid = true;
                controller->discovery_cancel_requested = false;
                controller->discovery_pending_valid = false;
                query = controller->discovery_active_query;
                request_id = controller->discovery_active_request_id;
                lifecycle_generation = controller->lifecycle_generation;
                controller->discovery_state.phase =
                    APPLICATION_DISCOVERY_LOADING;
                should_search = true;
            }
            xSemaphoreGive(controller->discovery_mutex);
        } else {
            continue;
        }
        if (!should_search) {
            continue;
        }

        application_discovery_page_t *page = NULL;
        const uint64_t deadline_us =
            controller_monotonic_time_us() +
            (uint64_t)controller->config.discovery_operation_timeout_ms *
                1000ULL;
        esp_err_t result = controller->config.discovery_backend.search(
            &query,
            request_id,
            deadline_us,
            &page,
            controller->config.discovery_backend.context);
        if (result == ESP_OK && page == NULL) {
            result = ESP_ERR_INVALID_RESPONSE;
        }

        if (result == ESP_OK && page != NULL) {
            application_discovery_page_info_t info = {0};
            const esp_err_t info_err =
                controller->config.discovery_backend.page_get_info(
                    page,
                    &info,
                    controller->config.discovery_backend.context);
            if (info_err != ESP_OK) {
                result = info_err;
            }
        }

        const discovery_completion_t completion = {
            .request_id = request_id,
            .lifecycle_generation = lifecycle_generation,
            .result = result,
            .page = page,
        };
        discovery_publish_completion(controller, &completion);

        if (xSemaphoreTake(
                controller->discovery_mutex,
                pdMS_TO_TICKS(
                    APPLICATION_CONTROLLER_DISCOVERY_HANDOFF_TIMEOUT_MS)) ==
            pdTRUE) {
            if (controller->discovery_active_valid &&
                controller->discovery_active_request_id == request_id) {
                controller->discovery_active_valid = false;
            }
            xSemaphoreGive(controller->discovery_mutex);
        }
        xSemaphoreGive(controller->discovery_wakeup);
    }

    if (xSemaphoreTake(
            controller->discovery_mutex,
            pdMS_TO_TICKS(
                APPLICATION_CONTROLLER_DISCOVERY_HANDOFF_TIMEOUT_MS)) ==
        pdTRUE) {
        controller->discovery_active_valid = false;
        controller->discovery_pending_valid = false;
        xSemaphoreGive(controller->discovery_mutex);
    }
    /*
     * discovery_stopped is the completion barrier. No controller field is
     * touched after this signal: stop() owns clearing the task state and may
     * only destroy the controller after consuming it.
     */
    xSemaphoreGive(controller->discovery_stopped);
    vTaskDelete(NULL);
}

static void application_task(void *context)
{
    application_controller_t *controller =
        (application_controller_t *)context;
    application_event_t event;
    application_audio_metadata_t metadata;
    application_environmental_state_t environmental;

    ESP_LOGI(TAG, "application controller task started");

    while (controller->running) {
        if (xQueueReceive(controller->metadata_queue, &metadata, 0) ==
            pdPASS) {
            update_metadata(controller, &metadata);
        }
        if (xQueueReceive(
                controller->environmental_queue,
                &environmental,
                0) == pdPASS) {
            update_environmental(controller, &environmental);
        }
        if (xQueueReceive(
                controller->event_queue,
                &event,
                pdMS_TO_TICKS(100)) == pdPASS) {
            update_state(controller, &event);
        }
    }

    controller->task = NULL;
    xSemaphoreGive(controller->stopped);
    vTaskDelete(NULL);
}

void application_controller_config_default(
    application_controller_config_t *config)
{
    if (config == NULL) {
        return;
    }

    *config = (application_controller_config_t) {
        .event_queue_length =
            APPLICATION_CONTROLLER_DEFAULT_QUEUE_LENGTH,
        .task_stack_size =
            APPLICATION_CONTROLLER_DEFAULT_TASK_STACK_SIZE,
        .task_priority =
            APPLICATION_CONTROLLER_DEFAULT_TASK_PRIORITY,
        .discovery_operation_timeout_ms =
            APPLICATION_CONTROLLER_DEFAULT_DISCOVERY_OPERATION_TIMEOUT_MS,
        .discovery_stop_timeout_ms =
            APPLICATION_CONTROLLER_DEFAULT_DISCOVERY_STOP_TIMEOUT_MS,
    };
}

esp_err_t application_controller_create(
    application_controller_t **controller,
    const application_controller_config_t *config)
{
    ESP_RETURN_ON_FALSE(
        controller != NULL && config != NULL,
        ESP_ERR_INVALID_ARG,
        TAG,
        "controller or config is null");
    ESP_RETURN_ON_FALSE(
        config->event_queue_length > 0 &&
            config->task_stack_size > 0 &&
            config->discovery_operation_timeout_ms > 0 &&
            config->discovery_stop_timeout_ms > 0,
        ESP_ERR_INVALID_ARG,
        TAG,
        "invalid controller configuration");

    application_controller_t *created = calloc(1, sizeof(*created));
    ESP_RETURN_ON_FALSE(
        created != NULL,
        ESP_ERR_NO_MEM,
        TAG,
        "controller allocation failed");

    created->config = *config;
    created->event_queue = xQueueCreate(
        config->event_queue_length,
        sizeof(application_event_t));
    created->metadata_queue = xQueueCreate(
        1U,
        sizeof(application_audio_metadata_t));
    created->environmental_queue = xQueueCreate(
        1U,
        sizeof(application_environmental_state_t));
    created->state_mutex = xSemaphoreCreateMutex();
    created->stopped = xSemaphoreCreateBinary();
    created->lifecycle_mutex = xSemaphoreCreateMutex();
    created->discovery_mutex = xSemaphoreCreateMutex();
    created->discovery_wakeup = xSemaphoreCreateBinary();
    created->discovery_stopped = xSemaphoreCreateBinary();
    created->discovery_completion_queue = xQueueCreate(
        APPLICATION_CONTROLLER_DISCOVERY_QUEUE_LENGTH,
        sizeof(discovery_completion_t));
    if (created->event_queue == NULL ||
        created->metadata_queue == NULL ||
        created->environmental_queue == NULL ||
        created->state_mutex == NULL ||
        created->stopped == NULL ||
        created->lifecycle_mutex == NULL ||
        created->discovery_mutex == NULL ||
        created->discovery_wakeup == NULL ||
        created->discovery_stopped == NULL ||
        created->discovery_completion_queue == NULL) {
        if (created->event_queue != NULL) {
            vQueueDelete(created->event_queue);
        }
        if (created->metadata_queue != NULL) {
            vQueueDelete(created->metadata_queue);
        }
        if (created->environmental_queue != NULL) {
            vQueueDelete(created->environmental_queue);
        }
        if (created->state_mutex != NULL) {
            vSemaphoreDelete(created->state_mutex);
        }
        if (created->stopped != NULL) {
            vSemaphoreDelete(created->stopped);
        }
        if (created->lifecycle_mutex != NULL) {
            vSemaphoreDelete(created->lifecycle_mutex);
        }
        if (created->discovery_mutex != NULL) {
            vSemaphoreDelete(created->discovery_mutex);
        }
        if (created->discovery_wakeup != NULL) {
            vSemaphoreDelete(created->discovery_wakeup);
        }
        if (created->discovery_stopped != NULL) {
            vSemaphoreDelete(created->discovery_stopped);
        }
        if (created->discovery_completion_queue != NULL) {
            vQueueDelete(created->discovery_completion_queue);
        }
        free(created);
        return ESP_ERR_NO_MEM;
    }

    created->discovery_state.phase = APPLICATION_DISCOVERY_IDLE;
    created->discovery_state.last_error = ESP_OK;
    created->next_discovery_request_id = 0U;
    *controller = created;
    ESP_LOGI(
        TAG,
        "created central event queue length=%" PRIu32,
        config->event_queue_length);
    return ESP_OK;
}

esp_err_t application_controller_start(application_controller_t *controller)
{
    ESP_RETURN_ON_FALSE(
        controller != NULL && controller->event_queue != NULL,
        ESP_ERR_INVALID_STATE,
        TAG,
        "controller is not initialized");
    ESP_RETURN_ON_FALSE(
        !controller->running && controller->task == NULL &&
            !controller->discovery_task_started,
        ESP_ERR_INVALID_STATE,
        TAG,
        "controller already running");

    if (xSemaphoreTake(controller->lifecycle_mutex, portMAX_DELAY) !=
        pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }
    xSemaphoreTake(controller->stopped, 0);
    xSemaphoreTake(controller->discovery_stopped, 0);
    ++controller->lifecycle_generation;
    controller->running = true;
    controller->discovery_running = true;
    controller->discovery_stop_requested = false;
    if (xTaskCreate(
            application_task,
            "application",
            controller->config.task_stack_size,
            controller,
            controller->config.task_priority,
            &controller->task) != pdPASS) {
        controller->running = false;
        controller->discovery_running = false;
        xSemaphoreGive(controller->lifecycle_mutex);
        return ESP_ERR_NO_MEM;
    }
    controller->task_started = true;
    if (xTaskCreate(
            discovery_worker,
            "discovery",
            controller->config.task_stack_size,
            controller,
            controller->config.task_priority,
            &controller->discovery_task) != pdPASS) {
        controller->running = false;
        controller->discovery_running = false;
        xTaskAbortDelay(controller->task);
        (void)xSemaphoreTake(
            controller->stopped,
            pdMS_TO_TICKS(1000U));
        controller->task_started = false;
        xSemaphoreGive(controller->lifecycle_mutex);
        return ESP_ERR_NO_MEM;
    }
    controller->discovery_task_started = true;
    xSemaphoreGive(controller->lifecycle_mutex);
    return ESP_OK;
}

esp_err_t application_controller_stop(application_controller_t *controller)
{
    ESP_RETURN_ON_FALSE(
        controller != NULL,
        ESP_ERR_INVALID_ARG,
        TAG,
        "controller is null");

    if (xSemaphoreTake(controller->lifecycle_mutex, portMAX_DELAY) !=
        pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }

    if (!controller->task_started && !controller->discovery_task_started) {
        xSemaphoreGive(controller->lifecycle_mutex);
        return ESP_OK;
    }

    controller->running = false;
    controller->discovery_stop_requested = true;
    controller->discovery_running = false;

    /*
     * Mark the active identity while protected, then call into the backend
     * without discovery_mutex. This prevents both lock inversion and a stale
     * cancellation from affecting a later request.
     */
    uint64_t cancel_request_id = 0U;
    bool cancel_backend = false;
    if (xSemaphoreTake(controller->discovery_mutex, portMAX_DELAY) ==
        pdTRUE) {
        if (controller->discovery_active_valid &&
            !controller->discovery_cancel_requested &&
            discovery_backend_valid(&controller->config.discovery_backend)) {
            cancel_request_id = controller->discovery_active_request_id;
            controller->discovery_cancel_requested = true;
            cancel_backend = true;
        }
        xSemaphoreGive(controller->discovery_mutex);
    }
    if (cancel_backend) {
        const esp_err_t cancel_err =
            controller->config.discovery_backend.cancel(
                cancel_request_id,
                controller->config.discovery_backend.context);
        if (cancel_err != ESP_OK && cancel_err != ESP_ERR_NOT_FOUND) {
            ESP_LOGW(
                TAG,
                "discovery stop cancellation returned %s",
                esp_err_to_name(cancel_err));
        }
    }
    xSemaphoreGive(controller->discovery_wakeup);
    if (controller->task != NULL) {
        xTaskAbortDelay(controller->task);
    }
    if (controller->discovery_task_started &&
        xSemaphoreTake(
            controller->discovery_stopped,
            pdMS_TO_TICKS(controller->config.discovery_stop_timeout_ms)) !=
            pdTRUE) {
        ESP_LOGE(TAG, "discovery worker did not stop in time");
        xSemaphoreGive(controller->lifecycle_mutex);
        return ESP_ERR_TIMEOUT;
    }
    if (controller->task_started &&
        xSemaphoreTake(
            controller->stopped,
            pdMS_TO_TICKS(controller->config.discovery_stop_timeout_ms)) !=
            pdTRUE) {
        ESP_LOGE(TAG, "application controller task did not stop in time");
        xSemaphoreGive(controller->lifecycle_mutex);
        return ESP_ERR_TIMEOUT;
    }
    discovery_process_deliveries(controller);
    if (xSemaphoreTake(controller->discovery_mutex, portMAX_DELAY) ==
        pdTRUE) {
        application_discovery_page_t *page = controller->discovery_page;
        controller->discovery_page = NULL;
        controller->discovery_state.page_valid = false;
        controller->discovery_page_request_id = 0U;
        xSemaphoreGive(controller->discovery_mutex);
        discovery_release_page(controller, page);
    }
    controller->task_started = false;
    controller->discovery_task_started = false;
    controller->task = NULL;
    controller->discovery_task = NULL;
    xSemaphoreGive(controller->lifecycle_mutex);
    return ESP_OK;
}

esp_err_t application_controller_destroy(application_controller_t *controller)
{
    ESP_RETURN_ON_FALSE(
        controller != NULL,
        ESP_ERR_INVALID_ARG,
        TAG,
        "controller is null");

    ESP_RETURN_ON_ERROR(
        application_controller_stop(controller),
        TAG,
        "controller stop failed");

    if (controller->event_queue != NULL) {
        vQueueDelete(controller->event_queue);
    }
    if (controller->metadata_queue != NULL) {
        vQueueDelete(controller->metadata_queue);
    }
    if (controller->environmental_queue != NULL) {
        vQueueDelete(controller->environmental_queue);
    }
    if (controller->state_mutex != NULL) {
        vSemaphoreDelete(controller->state_mutex);
    }
    if (controller->stopped != NULL) {
        vSemaphoreDelete(controller->stopped);
    }
    if (controller->lifecycle_mutex != NULL) {
        vSemaphoreDelete(controller->lifecycle_mutex);
    }
    if (controller->discovery_mutex != NULL) {
        vSemaphoreDelete(controller->discovery_mutex);
    }
    if (controller->discovery_wakeup != NULL) {
        vSemaphoreDelete(controller->discovery_wakeup);
    }
    if (controller->discovery_stopped != NULL) {
        vSemaphoreDelete(controller->discovery_stopped);
    }
    if (controller->discovery_completion_queue != NULL) {
        vQueueDelete(controller->discovery_completion_queue);
    }
    free(controller);
    return ESP_OK;
}

esp_err_t application_controller_publish(
    application_controller_t *controller,
    const application_event_t *event)
{
    ESP_RETURN_ON_FALSE(
        controller != NULL && event != NULL &&
            controller->event_queue != NULL,
        ESP_ERR_INVALID_ARG,
        TAG,
        "invalid event publication arguments");

    if (xQueueSend(controller->event_queue, event, 0) != pdPASS) {
        if (xSemaphoreTake(
                controller->state_mutex,
                pdMS_TO_TICKS(100)) ==
            pdTRUE) {
            ++controller->state.central_queue_overflow_count;
            xSemaphoreGive(controller->state_mutex);
        }
        ESP_LOGW(
            TAG,
            "central event queue full; event type=%d origin=%d dropped",
            event->type,
            event->origin);
        return ESP_ERR_TIMEOUT;
    }

    return ESP_OK;
}

esp_err_t application_controller_request_play(
    application_controller_t *controller,
    station_id_t station_id,
    bool temporary,
    application_event_origin_t origin)
{
    if (controller == NULL || station_id == 0U) {
        return ESP_ERR_INVALID_ARG;
    }
    const application_event_t event = {
        .type = APPLICATION_EVENT_AUDIO_PLAY,
        .origin = origin,
        .payload = {
            .command = {
                .station_id = station_id,
                .temporary = temporary,
            },
        },
    };
    return application_controller_publish(controller, &event);
}

esp_err_t application_controller_request_stop(
    application_controller_t *controller,
    application_event_origin_t origin)
{
    if (controller == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    const application_event_t event = {
        .type = APPLICATION_EVENT_AUDIO_STOP,
        .origin = origin,
    };
    return application_controller_publish(controller, &event);
}

esp_err_t application_controller_request_discovery_play(
    application_controller_t *controller,
    application_station_token_t token,
    application_event_origin_t origin)
{
    if (controller == NULL || token.discovery_request_id == 0U) {
        return ESP_ERR_INVALID_ARG;
    }
    const application_event_t event = {
        .type = APPLICATION_EVENT_DISCOVERY_PLAY,
        .origin = origin,
        .payload = {
            .discovery = {
                .discovery_request_id = token.discovery_request_id,
                .page_generation = token.page_generation,
                .result_index = token.result_index,
            },
        },
    };
    return application_controller_publish(controller, &event);
}

esp_err_t application_controller_request_discovery_favorite(
    application_controller_t *controller,
    application_station_token_t token,
    application_event_origin_t origin)
{
    if (controller == NULL || token.discovery_request_id == 0U) {
        return ESP_ERR_INVALID_ARG;
    }
    const application_event_t event = {
        .type = APPLICATION_EVENT_DISCOVERY_FAVORITE,
        .origin = origin,
        .payload = {
            .discovery = {
                .discovery_request_id = token.discovery_request_id,
                .page_generation = token.page_generation,
                .result_index = token.result_index,
            },
        },
    };
    return application_controller_publish(controller, &event);
}

esp_err_t application_controller_request_favorite(
    application_controller_t *controller,
    station_id_t station_id,
    application_event_origin_t origin)
{
    if (controller == NULL || station_id == 0U) {
        return ESP_ERR_INVALID_ARG;
    }
    const application_event_t event = {
        .type = APPLICATION_EVENT_STATION_FAVORITE,
        .origin = origin,
        .payload = {
            .station = {
                .station_id = station_id,
            },
        },
    };
    return application_controller_publish(controller, &event);
}

esp_err_t application_controller_request_unfavorite(
    application_controller_t *controller,
    station_id_t station_id,
    application_event_origin_t origin)
{
    if (controller == NULL || station_id == 0U) {
        return ESP_ERR_INVALID_ARG;
    }
    const application_event_t event = {
        .type = APPLICATION_EVENT_STATION_UNFAVORITE,
        .origin = origin,
        .payload = {
            .station = {
                .station_id = station_id,
            },
        },
    };
    return application_controller_publish(controller, &event);
}

esp_err_t application_controller_publish_audio_metadata(
    application_controller_t *controller,
    const char *metadata,
    size_t bytes)
{
    ESP_RETURN_ON_FALSE(
        controller != NULL && controller->metadata_queue != NULL &&
            (metadata != NULL || bytes == 0U),
        ESP_ERR_INVALID_ARG,
        TAG,
        "invalid audio metadata arguments");

    application_audio_metadata_t item = {0};
    item.truncated = bytes > APPLICATION_AUDIO_METADATA_MAX_LEN;
    item.bytes = bytes;
    if (item.bytes > APPLICATION_AUDIO_METADATA_MAX_LEN) {
        item.bytes = APPLICATION_AUDIO_METADATA_MAX_LEN;
    }
    if (item.bytes > 0U) {
        memcpy(item.text, metadata, item.bytes);
    }
    item.text[item.bytes] = '\0';

    /*
     * The queue has exactly one slot and xQueueOverwrite never waits. A
     * newer title replaces stale metadata without affecting audio or input.
     */
    return xQueueOverwrite(controller->metadata_queue, &item) == pdPASS
               ? ESP_OK
               : ESP_ERR_TIMEOUT;
}

esp_err_t application_controller_update_audio_bitrate(
    application_controller_t *controller,
    uint32_t bitrate_bps,
    uint64_t request_id,
    uint32_t session_generation)
{
    ESP_RETURN_ON_FALSE(
        controller != NULL && controller->state_mutex != NULL,
        ESP_ERR_INVALID_ARG,
        TAG,
        "invalid audio bitrate arguments");

    if (xSemaphoreTake(controller->state_mutex, pdMS_TO_TICKS(100)) !=
        pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }
    const bool active_session =
        controller->state.playback_session_valid &&
        controller->state.active_playback_request_id == request_id &&
        controller->state.active_session_generation == session_generation;
    if (active_session) {
        controller->state.audio_bitrate_bps = bitrate_bps;
    }
    xSemaphoreGive(controller->state_mutex);
    return active_session ? ESP_OK : ESP_ERR_INVALID_STATE;
}

esp_err_t application_controller_publish_environmental(
    application_controller_t *controller,
    const application_environmental_state_t *environmental)
{
    ESP_RETURN_ON_FALSE(
        controller != NULL &&
            controller->environmental_queue != NULL &&
            environmental != NULL,
        ESP_ERR_INVALID_ARG,
        TAG,
        "invalid environmental snapshot arguments");

    return xQueueOverwrite(
               controller->environmental_queue,
               environmental) == pdPASS
               ? ESP_OK
               : ESP_ERR_TIMEOUT;
}

esp_err_t application_controller_get_state(
    application_controller_t *controller,
    application_state_t *state)
{
    ESP_RETURN_ON_FALSE(
        controller != NULL && state != NULL &&
            controller->state_mutex != NULL,
        ESP_ERR_INVALID_ARG,
        TAG,
        "invalid state request arguments");

    if (xSemaphoreTake(controller->state_mutex, pdMS_TO_TICKS(100)) !=
        pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }
    memcpy(state, &controller->state, sizeof(*state));
    xSemaphoreGive(controller->state_mutex);
    return ESP_OK;
}

static bool bounded_string_is_valid(
    const char *value,
    size_t capacity)
{
    if (value == NULL) {
        return false;
    }
    return memchr(value, '\0', capacity) != NULL;
}

static bool country_code_is_valid(const char *country_code)
{
    if (country_code[0] == '\0') {
        return true;
    }
    return country_code[1] != '\0' &&
           country_code[2] == '\0' &&
           isalpha((unsigned char)country_code[0]) != 0 &&
           isalpha((unsigned char)country_code[1]) != 0;
}

esp_err_t application_controller_request_search(
    application_controller_t *controller,
    const application_discovery_query_t *query,
    uint64_t *discovery_request_id)
{
    if (controller == NULL || query == NULL ||
        discovery_request_id == NULL ||
        !discovery_backend_valid(&controller->config.discovery_backend)) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!bounded_string_is_valid(
            query->name,
            sizeof(query->name)) ||
        !bounded_string_is_valid(
            query->country_code,
            sizeof(query->country_code)) ||
        !bounded_string_is_valid(query->tag, sizeof(query->tag)) ||
        !country_code_is_valid(query->country_code)) {
        return ESP_ERR_INVALID_ARG;
    }

    application_discovery_query_t normalized = *query;
    if (normalized.limit == 0U ||
        normalized.limit > APPLICATION_DISCOVERY_MAX_RESULTS) {
        normalized.limit = APPLICATION_DISCOVERY_MAX_RESULTS;
    }

    if (xSemaphoreTake(controller->discovery_mutex, portMAX_DELAY) !=
        pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }
    if (!controller->discovery_running ||
        controller->discovery_stop_requested) {
        xSemaphoreGive(controller->discovery_mutex);
        return ESP_ERR_INVALID_STATE;
    }

    const uint64_t request_id = ++controller->next_discovery_request_id;
    controller->discovery_pending_query = normalized;
    controller->discovery_pending_request_id = request_id;
    controller->discovery_pending_valid = true;
    controller->discovery_state.discovery_request_id = request_id;
    ++controller->discovery_page_generation;
    controller->discovery_state.page_generation =
        controller->discovery_page_generation;
    controller->discovery_state.offset = normalized.offset;
    controller->discovery_state.limit = normalized.limit;
    controller->discovery_state.count = 0U;
    controller->discovery_state.has_more = false;
    controller->discovery_state.page_valid = false;
    controller->discovery_state.last_error = ESP_OK;
    controller->discovery_state.phase =
        controller->discovery_active_valid
            ? APPLICATION_DISCOVERY_CANCELLING
            : APPLICATION_DISCOVERY_LOADING;

    application_discovery_page_t *old_page = controller->discovery_page;
    controller->discovery_page = NULL;
    uint64_t cancel_request_id = 0U;
    bool cancel_backend = false;
    if (controller->discovery_active_valid &&
        !controller->discovery_cancel_requested) {
        cancel_request_id = controller->discovery_active_request_id;
        controller->discovery_cancel_requested = true;
        cancel_backend = true;
    }
    xSemaphoreGive(controller->discovery_mutex);

    discovery_release_page(controller, old_page);
    if (cancel_backend) {
        const esp_err_t cancel_err =
            controller->config.discovery_backend.cancel(
                cancel_request_id,
                controller->config.discovery_backend.context);
        if (cancel_err != ESP_OK && cancel_err != ESP_ERR_NOT_FOUND) {
            ESP_LOGW(
                TAG,
                "discovery replacement cancellation returned %s",
                esp_err_to_name(cancel_err));
        }
    }
    *discovery_request_id = request_id;
    xSemaphoreGive(controller->discovery_wakeup);
    return ESP_OK;
}

esp_err_t application_controller_cancel_search(
    application_controller_t *controller,
    uint64_t discovery_request_id)
{
    if (controller == NULL || discovery_request_id == 0U) {
        return ESP_ERR_INVALID_ARG;
    }
    if (xSemaphoreTake(controller->discovery_mutex, portMAX_DELAY) !=
        pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }

    if (controller->discovery_pending_valid &&
        controller->discovery_pending_request_id == discovery_request_id) {
        controller->discovery_pending_valid = false;
        /*
         * The public request is cancelled even when an older request is still
         * unwinding. Its completion is stale by request identity and cannot
         * put this request back into CANCELLING.
         */
        controller->discovery_state.phase =
            APPLICATION_DISCOVERY_CANCELLED;
        xSemaphoreGive(controller->discovery_mutex);
        return ESP_OK;
    }

    if (!controller->discovery_active_valid ||
        controller->discovery_active_request_id != discovery_request_id) {
        xSemaphoreGive(controller->discovery_mutex);
        return ESP_ERR_NOT_FOUND;
    }

    if (controller->discovery_state.discovery_request_id ==
        discovery_request_id) {
        controller->discovery_state.phase = APPLICATION_DISCOVERY_CANCELLING;
    }
    esp_err_t result = ESP_OK;
    bool cancel_backend = false;
    if (!controller->discovery_cancel_requested) {
        controller->discovery_cancel_requested = true;
        cancel_backend = true;
    }
    xSemaphoreGive(controller->discovery_mutex);
    if (cancel_backend) {
        result = controller->config.discovery_backend.cancel(
            discovery_request_id,
            controller->config.discovery_backend.context);
        if (result == ESP_ERR_NOT_FOUND) {
            /*
             * The operation can complete between the identity check and the
             * backend call. The request is still in a valid terminal path.
             */
            result = ESP_OK;
        }
    }
    return result;
}

esp_err_t application_controller_get_discovery_state(
    application_controller_t *controller,
    application_discovery_state_t *state)
{
    if (controller == NULL || state == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    discovery_process_deliveries(controller);
    if (xSemaphoreTake(controller->discovery_mutex, portMAX_DELAY) !=
        pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }
    *state = controller->discovery_state;
    xSemaphoreGive(controller->discovery_mutex);
    return ESP_OK;
}

esp_err_t application_controller_get_discovery_result(
    application_controller_t *controller,
    application_station_token_t token,
    application_station_view_t *view)
{
    if (controller == NULL || view == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    discovery_process_deliveries(controller);
    if (xSemaphoreTake(controller->discovery_mutex, portMAX_DELAY) !=
        pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }
    if (!controller->discovery_state.page_valid ||
        controller->discovery_page == NULL ||
        token.discovery_request_id !=
            controller->discovery_page_request_id ||
        token.discovery_request_id !=
            controller->discovery_state.discovery_request_id ||
        token.page_generation != controller->discovery_page_generation ||
        token.result_index >= controller->discovery_state.count) {
        xSemaphoreGive(controller->discovery_mutex);
        return ESP_ERR_NOT_FOUND;
    }

    application_station_view_t candidate = {
        .token = token,
    };
    const esp_err_t result =
        controller->config.discovery_backend.page_copy_station(
            controller->discovery_page,
            token.result_index,
            &candidate,
            controller->config.discovery_backend.context);
    if (result == ESP_OK) {
        candidate.token = token;
        *view = candidate;
    }
    xSemaphoreGive(controller->discovery_mutex);
    return result;
}

esp_err_t application_controller_get_favorite_count(
    application_controller_t *controller,
    size_t *count)
{
    if (controller == NULL || count == NULL ||
        controller->config.station_manager == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    return station_manager_get_favorite_count(
        controller->config.station_manager,
        count);
}

esp_err_t application_controller_get_favorite_view(
    application_controller_t *controller,
    size_t index,
    application_station_view_t *view)
{
    if (controller == NULL || view == NULL ||
        controller->config.station_manager == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    station_t station;
    const esp_err_t err = station_manager_get_favorite_at(
        controller->config.station_manager,
        index,
        &station);
    if (err != ESP_OK) {
        return err;
    }
    station_to_application_view(&station, view);
    return ESP_OK;
}

