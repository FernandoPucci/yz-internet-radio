#include "application_controller.h"

#include "esp_check.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include <inttypes.h>
#include <stdlib.h>
#include <string.h>

static const char *TAG = "application";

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
    return ESP_OK;
}

static void update_state(
    application_controller_t *controller,
    const application_event_t *event)
{
    bool dispatch_system_event = false;
    bool dispatch_command = false;
    application_command_t command = {
        .event = *event,
    };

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
        break;
    case APPLICATION_EVENT_AUDIO_PLAY:
    case APPLICATION_EVENT_AUDIO_STOP:
        command.request_id = ++controller->state.last_command_request_id;
        dispatch_command = true;
        break;
    case APPLICATION_EVENT_AUDIO_STATE_CHANGED:
        if (event->payload.audio.state >=
                APPLICATION_PLAYBACK_STATE_STANDBY &&
            event->payload.audio.state <= APPLICATION_PLAYBACK_STATE_ERROR) {
            update_audio_state_locked(controller, event);
        }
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

    if (event->type == APPLICATION_EVENT_AUDIO_TEST_TOGGLE) {
        command.request_id = 0U;
        dispatch_command = true;
    }

    if (dispatch_command) {
        if (controller->config.command_sink == NULL) {
            if (event->type == APPLICATION_EVENT_AUDIO_PLAY ||
                event->type == APPLICATION_EVENT_AUDIO_STOP) {
                record_command_error(
                    controller,
                    command.request_id,
                    ESP_ERR_INVALID_STATE);
            }
            return;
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
                return;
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
            return;
        }

        if (event->type == APPLICATION_EVENT_AUDIO_PLAY ||
            event->type == APPLICATION_EVENT_AUDIO_STOP) {
            if (xSemaphoreTake(
                    controller->state_mutex,
                    portMAX_DELAY) == pdTRUE) {
                controller->transition_pending = true;
                controller->pending_request_id = command.request_id;
                controller->pending_command = event->type;
                if (event->type == APPLICATION_EVENT_AUDIO_PLAY) {
                    controller->pending_station = command.station;
                    controller->pending_station_valid = true;
                } else {
                    controller->pending_station_valid = false;
                }
                xSemaphoreGive(controller->state_mutex);
            }
        }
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
            config->task_stack_size > 0,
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
    if (created->event_queue == NULL ||
        created->metadata_queue == NULL ||
        created->environmental_queue == NULL ||
        created->state_mutex == NULL ||
        created->stopped == NULL) {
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
        free(created);
        return ESP_ERR_NO_MEM;
    }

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
        !controller->running && controller->task == NULL,
        ESP_ERR_INVALID_STATE,
        TAG,
        "controller already running");

    xSemaphoreTake(controller->stopped, 0);
    controller->running = true;
    if (xTaskCreate(
            application_task,
            "application",
            controller->config.task_stack_size,
            controller,
            controller->config.task_priority,
            &controller->task) != pdPASS) {
        controller->running = false;
        return ESP_ERR_NO_MEM;
    }
    controller->task_started = true;
    return ESP_OK;
}

esp_err_t application_controller_stop(application_controller_t *controller)
{
    ESP_RETURN_ON_FALSE(
        controller != NULL,
        ESP_ERR_INVALID_ARG,
        TAG,
        "controller is null");

    if (!controller->task_started) {
        return ESP_OK;
    }

    controller->running = false;
    if (controller->task != NULL) {
        xTaskAbortDelay(controller->task);
    }
    if (xSemaphoreTake(controller->stopped, pdMS_TO_TICKS(250)) != pdTRUE) {
        ESP_LOGE(TAG, "application controller task did not stop in time");
        return ESP_ERR_TIMEOUT;
    }
    controller->task_started = false;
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

