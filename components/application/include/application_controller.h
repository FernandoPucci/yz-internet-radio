#pragma once

#include "application_events.h"
#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#include <stdint.h>

typedef struct application_controller application_controller_t;
typedef esp_err_t (*application_command_sink_t)(
    const application_event_t *event,
    void *context);

typedef struct {
    uint32_t event_queue_length;
    uint32_t task_stack_size;
    UBaseType_t task_priority;
    bool playback_control_enabled;
    application_command_sink_t command_sink;
    void *command_sink_context;
} application_controller_config_t;

#define APPLICATION_CONTROLLER_DEFAULT_QUEUE_LENGTH 32U
#define APPLICATION_CONTROLLER_DEFAULT_TASK_STACK_SIZE 4096U
#define APPLICATION_CONTROLLER_DEFAULT_TASK_PRIORITY 5U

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

esp_err_t application_controller_get_state(
    application_controller_t *controller,
    application_state_t *state);

