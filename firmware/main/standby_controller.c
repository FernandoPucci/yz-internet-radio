#include "standby_controller.h"

#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include <stdlib.h>

static const char *TAG = "standby";

typedef enum {
    STANDBY_COMMAND_INPUT = 0,
    STANDBY_COMMAND_UI,
    STANDBY_COMMAND_AUDIO_RESULT,
} standby_command_type_t;

typedef struct {
    standby_command_type_t type;
    union {
        application_event_t input;
        standby_ui_event_t ui;
        esp_err_t audio_result;
    } payload;
} standby_command_t;

struct standby_controller {
    standby_controller_config_t config;
    QueueHandle_t queue;
    SemaphoreHandle_t stopped;
    SemaphoreHandle_t state_mutex;
    TaskHandle_t task;
    TaskHandle_t audio_task;
    volatile bool running;
    bool task_started;
    bool audio_task_started;
    standby_controller_state_t state;
    bool button_pressed;
    bool button_rearmed;
    bool pending_button_press;
    bool animation_done;
    bool audio_done;
    bool ui_presentation_started;
    bool standby_presented;
    int64_t standby_entry_us;
};

static void set_state(
    standby_controller_t *controller,
    standby_controller_state_t state)
{
    if (xSemaphoreTake(controller->state_mutex, pdMS_TO_TICKS(100)) ==
        pdTRUE) {
        controller->state = state;
        xSemaphoreGive(controller->state_mutex);
    }
    ESP_LOGI(TAG, "state=%d", (int)state);
}

static standby_controller_state_t get_state_unsafe(
    standby_controller_t *controller)
{
    return controller->state;
}

static void audio_shutdown_task(void *context);

static void request_reboot(standby_controller_t *controller)
{
    if (get_state_unsafe(controller) != STANDBY_CONTROLLER_STANDBY) {
        return;
    }

    set_state(controller, STANDBY_CONTROLLER_REBOOT_PENDING);
    ESP_LOGI(TAG, "encoder wake accepted; restarting ESP32-S3");
    esp_restart();
    ESP_LOGE(TAG, "esp_restart returned unexpectedly");
}

static void enter_standby(standby_controller_t *controller)
{
    if (get_state_unsafe(controller) != STANDBY_CONTROLLER_WAITING ||
        !controller->animation_done ||
        !controller->audio_done) {
        return;
    }

    if (controller->config.ui_request != NULL) {
        const esp_err_t err = controller->config.ui_request(
            STANDBY_UI_REQUEST_STANDBY,
            controller->config.ui_context);
        if (err != ESP_OK) {
            ESP_LOGE(
                TAG,
                "standby clock request failed: %s",
                esp_err_to_name(err));
            set_state(controller, STANDBY_CONTROLLER_ERROR);
            return;
        }
        set_state(
            controller,
            STANDBY_CONTROLLER_STANDBY_PRESENTING);
        return;
    }

    controller->standby_entry_us = esp_timer_get_time();
    controller->button_rearmed = !controller->button_pressed;
    controller->pending_button_press = false;
    set_state(controller, STANDBY_CONTROLLER_STANDBY);
}

static void maybe_wait_for_shutdown(
    standby_controller_t *controller)
{
    if (get_state_unsafe(controller) != STANDBY_CONTROLLER_SHUTDOWN ||
        !controller->animation_done ||
        !controller->audio_done) {
        return;
    }

    set_state(controller, STANDBY_CONTROLLER_WAITING);
    enter_standby(controller);
}

static void process_input(
    standby_controller_t *controller,
    const application_event_t *event)
{
    if (event->type == APPLICATION_EVENT_INPUT_BUTTON_PRESSED) {
        controller->button_pressed = true;
    } else if (event->type == APPLICATION_EVENT_INPUT_BUTTON_RELEASED) {
        controller->button_pressed = false;
    }

    const standby_controller_state_t state =
        get_state_unsafe(controller);

    if (state == STANDBY_CONTROLLER_ACTIVE) {
        if (event->type != APPLICATION_EVENT_INPUT_BUTTON_LONG_PRESS) {
            return;
        }

        set_state(controller, STANDBY_CONTROLLER_SHUTDOWN);
        controller->animation_done = false;
        controller->audio_done = false;

        if (controller->config.prepare_ui != NULL) {
            const esp_err_t err = controller->config.prepare_ui(
                controller->config.prepare_ui_context);
            if (err != ESP_OK) {
                ESP_LOGE(
                    TAG,
                    "UI preparation for shutdown failed: %s",
                    esp_err_to_name(err));
                set_state(controller, STANDBY_CONTROLLER_ERROR);
                if (controller->config.ui_request != NULL) {
                    (void)controller->config.ui_request(
                        STANDBY_UI_REQUEST_ERROR,
                        controller->config.ui_context);
                }
                return;
            }
        }

        if (controller->config.ui_request != NULL) {
            const esp_err_t err = controller->config.ui_request(
                STANDBY_UI_REQUEST_SHUTDOWN_ANIMATION,
                controller->config.ui_context);
            if (err != ESP_OK) {
                ESP_LOGE(
                    TAG,
                    "shutdown animation request failed: %s",
                    esp_err_to_name(err));
                set_state(controller, STANDBY_CONTROLLER_ERROR);
                return;
            }
        }

        if (controller->config.audio_shutdown == NULL) {
            controller->audio_done = true;
            maybe_wait_for_shutdown(controller);
            return;
        }

        controller->audio_task_started = true;
        if (xTaskCreate(
                audio_shutdown_task,
                "standby_audio",
                controller->config.audio_task_stack_size,
                controller,
                controller->config.audio_task_priority,
                &controller->audio_task) != pdPASS) {
            ESP_LOGE(
                TAG,
                "audio cleanup task could not be created: stack=%u "
                "free_internal=%u largest_internal=%u",
                (unsigned)controller->config.audio_task_stack_size,
                (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                (unsigned)heap_caps_get_largest_free_block(
                    MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
            controller->audio_task_started = false;
            set_state(controller, STANDBY_CONTROLLER_ERROR);
            if (controller->config.ui_request != NULL) {
                (void)controller->config.ui_request(
                    STANDBY_UI_REQUEST_ERROR,
                    controller->config.ui_context);
            }
            return;
        }
        ESP_LOGI(TAG, "audio cleanup started independently of UI animation");
        return;
    }

    if (state == STANDBY_CONTROLLER_SHUTDOWN ||
        state == STANDBY_CONTROLLER_WAITING ||
        state == STANDBY_CONTROLLER_ERROR) {
        return;
    }

    if (state != STANDBY_CONTROLLER_STANDBY) {
        return;
    }

    if (event->timestamp_us <= controller->standby_entry_us) {
        if (event->type == APPLICATION_EVENT_INPUT_BUTTON_RELEASED &&
            !controller->button_rearmed) {
            controller->button_rearmed = true;
        }
        return;
    }

    switch (event->type) {
    case APPLICATION_EVENT_INPUT_ROTATE_CW:
    case APPLICATION_EVENT_INPUT_ROTATE_CCW:
        request_reboot(controller);
        break;
    case APPLICATION_EVENT_INPUT_BUTTON_PRESSED:
        if (controller->button_rearmed) {
            controller->pending_button_press = true;
        }
        break;
    case APPLICATION_EVENT_INPUT_BUTTON_RELEASED:
        if (controller->pending_button_press) {
            request_reboot(controller);
        } else if (!controller->button_rearmed) {
            controller->button_rearmed = true;
        }
        break;
    default:
        break;
    }
}

static void process_ui_event(
    standby_controller_t *controller,
    standby_ui_event_t event)
{
    if (event == STANDBY_UI_EVENT_PRESENTATION_STARTED) {
        if (get_state_unsafe(controller) ==
            STANDBY_CONTROLLER_SHUTDOWN) {
            controller->ui_presentation_started = true;
            ESP_LOGI(TAG, "shutdown presentation started");
        }
        return;
    }

    if (event == STANDBY_UI_EVENT_STANDBY_PRESENTED) {
        if (get_state_unsafe(controller) ==
            STANDBY_CONTROLLER_STANDBY_PRESENTING) {
            controller->standby_entry_us = esp_timer_get_time();
            controller->button_rearmed = !controller->button_pressed;
            controller->pending_button_press = false;
            controller->standby_presented = true;
            set_state(controller, STANDBY_CONTROLLER_STANDBY);
            ESP_LOGI(TAG, "standby presentation confirmed");
        }
        return;
    }

    if (event != STANDBY_UI_EVENT_ANIMATION_DONE ||
        get_state_unsafe(controller) != STANDBY_CONTROLLER_SHUTDOWN) {
        return;
    }

    controller->animation_done = true;
    ESP_LOGI(TAG, "shutdown animation completed");
    maybe_wait_for_shutdown(controller);
}

static void process_audio_result(
    standby_controller_t *controller,
    esp_err_t result)
{
    if (get_state_unsafe(controller) != STANDBY_CONTROLLER_SHUTDOWN &&
        get_state_unsafe(controller) != STANDBY_CONTROLLER_WAITING) {
        return;
    }

    controller->audio_task_started = false;
    if (result != ESP_OK) {
        ESP_LOGE(
            TAG,
            "audio cleanup failed; standby is blocked: %s",
            esp_err_to_name(result));
        set_state(controller, STANDBY_CONTROLLER_ERROR);
        if (controller->config.ui_request != NULL) {
            (void)controller->config.ui_request(
                STANDBY_UI_REQUEST_ERROR,
                controller->config.ui_context);
        }
        return;
    }

    controller->audio_done = true;
    ESP_LOGI(TAG, "audio cleanup completed");
    maybe_wait_for_shutdown(controller);
}

static void audio_shutdown_task(void *context)
{
    standby_controller_t *controller =
        (standby_controller_t *)context;
    const esp_err_t result = controller->config.audio_shutdown(
        controller->config.audio_context);
    const standby_command_t command = {
        .type = STANDBY_COMMAND_AUDIO_RESULT,
        .payload.audio_result = result,
    };
    if (xQueueSend(
            controller->queue,
            &command,
            pdMS_TO_TICKS(1000)) != pdPASS) {
        ESP_LOGE(
            TAG,
            "audio cleanup result could not be delivered: %s",
            esp_err_to_name(result));
    }
    controller->audio_task = NULL;
    vTaskDelete(NULL);
}

static void standby_task(void *context)
{
    standby_controller_t *controller = (standby_controller_t *)context;
    standby_command_t command;

    ESP_LOGI(TAG, "standby coordinator task started");
    while (controller->running) {
        if (xQueueReceive(
                controller->queue,
                &command,
                pdMS_TO_TICKS(100)) != pdPASS) {
            continue;
        }

        if (command.type == STANDBY_COMMAND_INPUT) {
            process_input(controller, &command.payload.input);
        } else if (command.type == STANDBY_COMMAND_UI) {
            process_ui_event(controller, command.payload.ui);
        } else {
            process_audio_result(
                controller,
                command.payload.audio_result);
        }
    }

    controller->task = NULL;
    xSemaphoreGive(controller->stopped);
    vTaskDelete(NULL);
}

void standby_controller_config_default(
    standby_controller_config_t *config)
{
    if (config == NULL) {
        return;
    }
    *config = (standby_controller_config_t) {
        .task_stack_size = STANDBY_CONTROLLER_DEFAULT_TASK_STACK_SIZE,
        .task_priority = STANDBY_CONTROLLER_DEFAULT_TASK_PRIORITY,
        .audio_task_stack_size =
            STANDBY_CONTROLLER_DEFAULT_AUDIO_TASK_STACK_SIZE,
        .audio_task_priority =
            STANDBY_CONTROLLER_DEFAULT_AUDIO_TASK_PRIORITY,
        .queue_length = STANDBY_CONTROLLER_DEFAULT_QUEUE_LENGTH,
    };
}

esp_err_t standby_controller_create(
    standby_controller_t **controller,
    const standby_controller_config_t *config)
{
    ESP_RETURN_ON_FALSE(
        controller != NULL && config != NULL &&
            config->task_stack_size > 0U &&
            config->queue_length > 0U,
        ESP_ERR_INVALID_ARG,
        TAG,
        "invalid standby controller arguments");

    standby_controller_t *created = calloc(1, sizeof(*created));
    ESP_RETURN_ON_FALSE(
        created != NULL,
        ESP_ERR_NO_MEM,
        TAG,
        "standby controller allocation failed");

    created->config = *config;
    created->queue = xQueueCreate(
        config->queue_length,
        sizeof(standby_command_t));
    created->stopped = xSemaphoreCreateBinary();
    created->state_mutex = xSemaphoreCreateMutex();
    if (created->queue == NULL ||
        created->stopped == NULL ||
        created->state_mutex == NULL) {
        if (created->queue != NULL) {
            vQueueDelete(created->queue);
        }
        if (created->stopped != NULL) {
            vSemaphoreDelete(created->stopped);
        }
        if (created->state_mutex != NULL) {
            vSemaphoreDelete(created->state_mutex);
        }
        free(created);
        return ESP_ERR_NO_MEM;
    }
    created->state = STANDBY_CONTROLLER_ACTIVE;
    *controller = created;
    return ESP_OK;
}

esp_err_t standby_controller_start(
    standby_controller_t *controller)
{
    ESP_RETURN_ON_FALSE(
        controller != NULL && controller->queue != NULL,
        ESP_ERR_INVALID_STATE,
        TAG,
        "standby controller is not initialized");
    ESP_RETURN_ON_FALSE(
        !controller->task_started && controller->task == NULL,
        ESP_ERR_INVALID_STATE,
        TAG,
        "standby controller already running");

    xSemaphoreTake(controller->stopped, 0);
    controller->running = true;
    if (xTaskCreate(
            standby_task,
            "standby_ctrl",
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

esp_err_t standby_controller_stop(
    standby_controller_t *controller)
{
    ESP_RETURN_ON_FALSE(
        controller != NULL,
        ESP_ERR_INVALID_ARG,
        TAG,
        "standby controller is null");
    if (!controller->task_started) {
        return ESP_OK;
    }
    if (controller->audio_task_started) {
        return ESP_ERR_TIMEOUT;
    }
    controller->running = false;
    if (controller->task != NULL) {
        xTaskAbortDelay(controller->task);
    }
    if (xSemaphoreTake(controller->stopped, pdMS_TO_TICKS(500)) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }
    controller->task_started = false;
    return ESP_OK;
}

esp_err_t standby_controller_destroy(
    standby_controller_t *controller)
{
    ESP_RETURN_ON_FALSE(
        controller != NULL,
        ESP_ERR_INVALID_ARG,
        TAG,
        "standby controller is null");
    ESP_RETURN_ON_ERROR(
        standby_controller_stop(controller),
        TAG,
        "standby controller stop failed");
    vQueueDelete(controller->queue);
    vSemaphoreDelete(controller->stopped);
    vSemaphoreDelete(controller->state_mutex);
    free(controller);
    return ESP_OK;
}

esp_err_t standby_controller_handle_input(
    standby_controller_t *controller,
    const application_event_t *event)
{
    ESP_RETURN_ON_FALSE(
        controller != NULL && event != NULL,
        ESP_ERR_INVALID_ARG,
        TAG,
        "invalid standby input");
    const standby_command_t command = {
        .type = STANDBY_COMMAND_INPUT,
        .payload.input = *event,
    };
    return xQueueSend(controller->queue, &command, 0) == pdPASS
               ? ESP_OK
               : ESP_ERR_TIMEOUT;
}

esp_err_t standby_controller_notify_ui_event(
    standby_controller_t *controller,
    standby_ui_event_t event)
{
    ESP_RETURN_ON_FALSE(
        controller != NULL,
        ESP_ERR_INVALID_ARG,
        TAG,
        "standby controller is null");
    const standby_command_t command = {
        .type = STANDBY_COMMAND_UI,
        .payload.ui = event,
    };
    return xQueueSend(controller->queue, &command, 0) == pdPASS
               ? ESP_OK
               : ESP_ERR_TIMEOUT;
}

esp_err_t standby_controller_get_state(
    standby_controller_t *controller,
    standby_controller_state_t *state)
{
    ESP_RETURN_ON_FALSE(
        controller != NULL && state != NULL,
        ESP_ERR_INVALID_ARG,
        TAG,
        "invalid standby state request");
    if (xSemaphoreTake(controller->state_mutex, pdMS_TO_TICKS(100)) !=
        pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }
    *state = controller->state;
    xSemaphoreGive(controller->state_mutex);
    return ESP_OK;
}
