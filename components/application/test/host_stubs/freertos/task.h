#pragma once

#include "freertos/FreeRTOS.h"

typedef void *TaskHandle_t;
typedef void (*TaskFunction_t)(void *context);

BaseType_t xTaskCreate(
    TaskFunction_t task_function,
    const char *name,
    uint32_t stack_depth,
    void *context,
    UBaseType_t priority,
    TaskHandle_t *task_handle);
void xTaskAbortDelay(TaskHandle_t task_handle);
void vTaskDelete(TaskHandle_t task_handle);
