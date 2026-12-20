#pragma once

#include "driver/gpio.h"
#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include <stdint.h>
#include <stdbool.h>

#define ENCODER_DRIVER_DEFAULT_SAMPLE_PERIOD_MS 1U
#define ENCODER_DRIVER_DEFAULT_BUTTON_DEBOUNCE_MS 30U
#define ENCODER_DRIVER_DEFAULT_TRANSITIONS_PER_DETENT 2U
#define ENCODER_DRIVER_DEFAULT_QUEUE_LENGTH 16U
#define ENCODER_DRIVER_DEFAULT_TASK_PRIORITY 5U
#define ENCODER_DRIVER_DEFAULT_TASK_STACK_SIZE 3072U

typedef enum {
    ENCODER_EVENT_ROTATE_CW = 0,
    ENCODER_EVENT_ROTATE_CCW,
    ENCODER_EVENT_BUTTON_PRESSED,
    ENCODER_EVENT_BUTTON_RELEASED,
    ENCODER_EVENT_BUTTON_CLICK,
} encoder_event_type_t;

typedef struct {
    encoder_event_type_t type;
    int64_t timestamp_us;
} encoder_event_t;

typedef struct {
    gpio_num_t clk_gpio;
    gpio_num_t dt_gpio;
    gpio_num_t sw_gpio;
    uint32_t sample_period_ms;
    uint32_t button_debounce_ms;
    uint8_t transitions_per_detent;
    uint32_t event_queue_length;
    uint32_t task_stack_size;
    UBaseType_t task_priority;
    int8_t button_active_level;
    bool button_pullup_enable;
    bool invert_direction;
} encoder_driver_config_t;

typedef struct {
    QueueHandle_t event_queue;
    SemaphoreHandle_t stopped;
    TaskHandle_t task;
    encoder_driver_config_t config;
    volatile bool running;
    bool task_started;
} encoder_driver_t;

void encoder_driver_config_default(encoder_driver_config_t *config);
esp_err_t encoder_driver_init(
    encoder_driver_t *driver,
    const encoder_driver_config_t *config);
esp_err_t encoder_driver_start(encoder_driver_t *driver);
esp_err_t encoder_driver_stop(encoder_driver_t *driver);
esp_err_t encoder_driver_deinit(encoder_driver_t *driver);
esp_err_t encoder_driver_get_event(
    encoder_driver_t *driver,
    encoder_event_t *event,
    TickType_t timeout_ticks);
