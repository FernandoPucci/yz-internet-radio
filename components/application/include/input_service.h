#pragma once

#include "application_controller.h"
#include "encoder_driver.h"
#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#include <stdint.h>

typedef struct input_service input_service_t;

typedef struct {
    uint32_t task_stack_size;
    UBaseType_t task_priority;
    TickType_t receive_timeout_ticks;
} input_service_config_t;

#define INPUT_SERVICE_DEFAULT_TASK_STACK_SIZE 3072U
#define INPUT_SERVICE_DEFAULT_TASK_PRIORITY 5U
#define INPUT_SERVICE_DEFAULT_RECEIVE_TIMEOUT_TICKS pdMS_TO_TICKS(100)

void input_service_config_default(input_service_config_t *config);

esp_err_t input_service_create(
    input_service_t **service,
    encoder_driver_t *encoder,
    application_controller_t *controller,
    const input_service_config_t *config);

esp_err_t input_service_start(input_service_t *service);
esp_err_t input_service_stop(input_service_t *service);
esp_err_t input_service_destroy(input_service_t *service);

