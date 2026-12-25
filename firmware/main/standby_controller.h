#pragma once

#include "application_events.h"
#include "esp_err.h"
#include "freertos/FreeRTOS.h"

#include <stdbool.h>
#include <stdint.h>

typedef struct standby_controller standby_controller_t;

typedef enum {
    STANDBY_CONTROLLER_ACTIVE = 0,
    STANDBY_CONTROLLER_SHUTDOWN,
    STANDBY_CONTROLLER_WAITING,
    STANDBY_CONTROLLER_STANDBY_PRESENTING,
    STANDBY_CONTROLLER_STANDBY,
    STANDBY_CONTROLLER_ERROR,
    STANDBY_CONTROLLER_REBOOT_PENDING,
} standby_controller_state_t;

typedef enum {
    STANDBY_UI_REQUEST_SHUTDOWN_ANIMATION = 0,
    STANDBY_UI_REQUEST_STANDBY,
    STANDBY_UI_REQUEST_ERROR,
} standby_ui_request_t;

typedef enum {
    STANDBY_UI_EVENT_PRESENTATION_STARTED = 0,
    STANDBY_UI_EVENT_ANIMATION_DONE,
    STANDBY_UI_EVENT_STANDBY_PRESENTED,
} standby_ui_event_t;

typedef esp_err_t (*standby_prepare_ui_callback_t)(void *context);
typedef esp_err_t (*standby_ui_request_callback_t)(
    standby_ui_request_t request,
    void *context);
typedef esp_err_t (*standby_audio_shutdown_callback_t)(void *context);

typedef struct {
    uint32_t task_stack_size;
    UBaseType_t task_priority;
    uint32_t audio_task_stack_size;
    UBaseType_t audio_task_priority;
    uint32_t queue_length;
    standby_prepare_ui_callback_t prepare_ui;
    void *prepare_ui_context;
    standby_ui_request_callback_t ui_request;
    void *ui_context;
    standby_audio_shutdown_callback_t audio_shutdown;
    void *audio_context;
} standby_controller_config_t;

#define STANDBY_CONTROLLER_DEFAULT_TASK_STACK_SIZE 6144U
#define STANDBY_CONTROLLER_DEFAULT_TASK_PRIORITY 5U
#define STANDBY_CONTROLLER_DEFAULT_AUDIO_TASK_STACK_SIZE 8192U
#define STANDBY_CONTROLLER_DEFAULT_AUDIO_TASK_PRIORITY 4U
#define STANDBY_CONTROLLER_DEFAULT_QUEUE_LENGTH 16U

void standby_controller_config_default(
    standby_controller_config_t *config);

esp_err_t standby_controller_create(
    standby_controller_t **controller,
    const standby_controller_config_t *config);

esp_err_t standby_controller_start(
    standby_controller_t *controller);

esp_err_t standby_controller_stop(
    standby_controller_t *controller);

esp_err_t standby_controller_destroy(
    standby_controller_t *controller);

/*
 * This callback is called by the Application Controller and must remain
 * non-blocking. Input events are copied to the private coordinator queue.
 */
esp_err_t standby_controller_handle_input(
    standby_controller_t *controller,
    const application_event_t *event);

/*
 * This callback is called by the UI task and must remain non-blocking.
 */
esp_err_t standby_controller_notify_ui_event(
    standby_controller_t *controller,
    standby_ui_event_t event);

esp_err_t standby_controller_get_state(
    standby_controller_t *controller,
    standby_controller_state_t *state);
