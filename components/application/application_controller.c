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
    SemaphoreHandle_t state_mutex;
    TaskHandle_t task;
    application_controller_config_t config;
    application_state_t state;
    volatile bool running;
};

static void update_state(
    application_controller_t *controller,
    const application_event_t *event)
{
    if (xSemaphoreTake(controller->state_mutex, portMAX_DELAY) != pdTRUE) {
        return;
    }

    controller->state.last_event = event->type;
    controller->state.last_origin = event->origin;
    controller->state.last_event_timestamp_us = event->timestamp_us;

    switch (event->type) {
    case APPLICATION_EVENT_INPUT_ROTATE_CW:
        ++controller->state.rotate_cw_count;
        break;
    case APPLICATION_EVENT_INPUT_ROTATE_CCW:
        ++controller->state.rotate_ccw_count;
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
    case APPLICATION_EVENT_NONE:
    default:
        break;
    }

    xSemaphoreGive(controller->state_mutex);
}

static void application_task(void *context)
{
    application_controller_t *controller =
        (application_controller_t *)context;
    application_event_t event;

    ESP_LOGI(TAG, "application controller task started");

    while (controller->running) {
        if (xQueueReceive(
                controller->event_queue,
                &event,
                pdMS_TO_TICKS(100)) == pdPASS) {
            update_state(controller, &event);
        }
    }

    controller->task = NULL;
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
    created->state_mutex = xSemaphoreCreateMutex();
    if (created->event_queue == NULL || created->state_mutex == NULL) {
        if (created->event_queue != NULL) {
            vQueueDelete(created->event_queue);
        }
        if (created->state_mutex != NULL) {
            vSemaphoreDelete(created->state_mutex);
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
    return ESP_OK;
}

esp_err_t application_controller_stop(application_controller_t *controller)
{
    ESP_RETURN_ON_FALSE(
        controller != NULL,
        ESP_ERR_INVALID_ARG,
        TAG,
        "controller is null");

    controller->running = false;
    if (controller->task != NULL) {
        vTaskDelete(controller->task);
        controller->task = NULL;
    }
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
    if (controller->state_mutex != NULL) {
        vSemaphoreDelete(controller->state_mutex);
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
        if (xSemaphoreTake(controller->state_mutex, portMAX_DELAY) ==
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

