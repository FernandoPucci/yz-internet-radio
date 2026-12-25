#include "input_service.h"

#include "esp_check.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/task.h"

#include <stdlib.h>

static const char *TAG = "input_service";
#define INPUT_SERVICE_LONG_PRESS_US (6LL * 1000LL * 1000LL)

struct input_service {
    encoder_driver_t *encoder;
    application_controller_t *controller;
    input_service_config_t config;
    SemaphoreHandle_t stopped;
    TaskHandle_t task;
    volatile bool running;
    bool task_started;
    bool button_pressed;
    bool suppress_click;
    bool long_press_fired;
    int64_t button_pressed_since_us;
};

static bool translate_event(
    input_service_t *service,
    const encoder_event_t *source,
    application_event_t *target)
{
    target->origin = APPLICATION_EVENT_ORIGIN_ENCODER_1;
    target->payload.value = 0;
    target->timestamp_us = source->timestamp_us;

    switch (source->type) {
    case ENCODER_EVENT_ROTATE_CW:
        if (service->button_pressed) {
            service->suppress_click = true;
        }
        target->type = APPLICATION_EVENT_INPUT_ROTATE_CW;
        target->payload.value = 1;
        return true;
    case ENCODER_EVENT_ROTATE_CCW:
        if (service->button_pressed) {
            service->suppress_click = true;
        }
        target->type = APPLICATION_EVENT_INPUT_ROTATE_CCW;
        target->payload.value = -1;
        return true;
    case ENCODER_EVENT_BUTTON_PRESSED:
        service->button_pressed = true;
        service->suppress_click = false;
        service->long_press_fired = false;
        service->button_pressed_since_us = source->timestamp_us;
        target->type = APPLICATION_EVENT_INPUT_BUTTON_PRESSED;
        return true;
    case ENCODER_EVENT_BUTTON_RELEASED:
        service->button_pressed = false;
        target->type = APPLICATION_EVENT_INPUT_BUTTON_RELEASED;
        return true;
    case ENCODER_EVENT_BUTTON_CLICK:
        if (service->suppress_click) {
            service->suppress_click = false;
            service->long_press_fired = false;
            ESP_LOGI(TAG, "combined press-and-rotate gesture; click suppressed");
            return false;
        }
        target->type = APPLICATION_EVENT_INPUT_BUTTON_CLICK;
        return true;
    default:
        return false;
    }
}

static void input_task(void *context)
{
    input_service_t *service = (input_service_t *)context;
    encoder_event_t encoder_event;
    application_event_t application_event;

    ESP_LOGI(TAG, "input service task started");

    while (service->running) {
        if (service->button_pressed &&
            !service->long_press_fired &&
            esp_timer_get_time() - service->button_pressed_since_us >=
                INPUT_SERVICE_LONG_PRESS_US) {
            const application_event_t long_press_event = {
                .type = APPLICATION_EVENT_INPUT_BUTTON_LONG_PRESS,
                .origin = APPLICATION_EVENT_ORIGIN_ENCODER_1,
                .payload = { .value = 0 },
                .timestamp_us = esp_timer_get_time(),
            };
            service->long_press_fired = true;
            service->suppress_click = true;
            (void)application_controller_publish(
                service->controller,
                &long_press_event);
            ESP_LOGI(TAG, "button long press detected at 6 seconds");
            continue;
        }

        TickType_t receive_timeout = service->config.receive_timeout_ticks;
        if (service->button_pressed && !service->long_press_fired) {
            const int64_t remaining_us =
                INPUT_SERVICE_LONG_PRESS_US -
                (esp_timer_get_time() - service->button_pressed_since_us);
            if (remaining_us <= 0) {
                receive_timeout = 0;
            } else {
                TickType_t deadline_ticks = pdMS_TO_TICKS(
                    (remaining_us + 999) / 1000);
                if (deadline_ticks == 0) {
                    deadline_ticks = 1;
                }
                if (deadline_ticks < receive_timeout) {
                    receive_timeout = deadline_ticks;
                }
            }
        }

        if (encoder_driver_get_event(
                service->encoder,
                &encoder_event,
                receive_timeout) != ESP_OK) {
            continue;
        }

        if (!translate_event(service, &encoder_event, &application_event)) {
            ESP_LOGW(TAG, "encoder event ignored");
            continue;
        }

        /*
         * The controller owns the central queue. A full queue is reported by
         * application_controller_publish() and never causes an indefinite
         * block in the encoder acquisition path.
         */
        application_controller_publish(
            service->controller,
            &application_event);
    }

    service->task = NULL;
    xSemaphoreGive(service->stopped);
    vTaskDelete(NULL);
}

void input_service_config_default(input_service_config_t *config)
{
    if (config == NULL) {
        return;
    }

    *config = (input_service_config_t) {
        .task_stack_size = INPUT_SERVICE_DEFAULT_TASK_STACK_SIZE,
        .task_priority = INPUT_SERVICE_DEFAULT_TASK_PRIORITY,
        .receive_timeout_ticks =
            INPUT_SERVICE_DEFAULT_RECEIVE_TIMEOUT_TICKS,
    };
}

esp_err_t input_service_create(
    input_service_t **service,
    encoder_driver_t *encoder,
    application_controller_t *controller,
    const input_service_config_t *config)
{
    ESP_RETURN_ON_FALSE(
        service != NULL && encoder != NULL &&
            controller != NULL && config != NULL,
        ESP_ERR_INVALID_ARG,
        TAG,
        "invalid input service arguments");
    ESP_RETURN_ON_FALSE(
        config->task_stack_size > 0,
        ESP_ERR_INVALID_ARG,
        TAG,
        "invalid input service stack size");

    input_service_t *created = calloc(1, sizeof(*created));
    ESP_RETURN_ON_FALSE(
        created != NULL,
        ESP_ERR_NO_MEM,
        TAG,
        "input service allocation failed");

    created->encoder = encoder;
    created->controller = controller;
    created->config = *config;
    created->stopped = xSemaphoreCreateBinary();
    if (created->stopped == NULL) {
        free(created);
        return ESP_ERR_NO_MEM;
    }
    *service = created;
    return ESP_OK;
}

esp_err_t input_service_start(input_service_t *service)
{
    ESP_RETURN_ON_FALSE(
        service != NULL && service->encoder != NULL &&
            service->controller != NULL,
        ESP_ERR_INVALID_STATE,
        TAG,
        "input service is not initialized");
    ESP_RETURN_ON_FALSE(
        !service->running && service->task == NULL,
        ESP_ERR_INVALID_STATE,
        TAG,
        "input service already running");

    xSemaphoreTake(service->stopped, 0);
    service->running = true;
    if (xTaskCreate(
            input_task,
            "input_service",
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

esp_err_t input_service_stop(input_service_t *service)
{
    ESP_RETURN_ON_FALSE(
        service != NULL,
        ESP_ERR_INVALID_ARG,
        TAG,
        "input service is null");

    if (!service->task_started) {
        return ESP_OK;
    }

    service->running = false;
    if (service->task != NULL) {
        xTaskAbortDelay(service->task);
    }
    if (xSemaphoreTake(service->stopped, pdMS_TO_TICKS(250)) != pdTRUE) {
        ESP_LOGE(TAG, "input service task did not stop in time");
        return ESP_ERR_TIMEOUT;
    }
    service->task_started = false;
    return ESP_OK;
}

esp_err_t input_service_destroy(input_service_t *service)
{
    ESP_RETURN_ON_FALSE(
        service != NULL,
        ESP_ERR_INVALID_ARG,
        TAG,
        "input service is null");

    ESP_RETURN_ON_ERROR(
        input_service_stop(service),
        TAG,
        "input service stop failed");
    vSemaphoreDelete(service->stopped);
    free(service);
    return ESP_OK;
}

