#pragma once

#include "freertos/FreeRTOS.h"

#include <stddef.h>

typedef struct host_queue *QueueHandle_t;

QueueHandle_t xQueueCreate(
    UBaseType_t length,
    UBaseType_t item_size);
BaseType_t xQueueSend(
    QueueHandle_t queue,
    const void *item,
    TickType_t timeout_ticks);
BaseType_t xQueueReceive(
    QueueHandle_t queue,
    void *item,
    TickType_t timeout_ticks);
BaseType_t xQueueOverwrite(
    QueueHandle_t queue,
    const void *item);
void vQueueDelete(QueueHandle_t queue);
