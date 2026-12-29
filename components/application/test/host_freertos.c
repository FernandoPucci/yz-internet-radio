#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include <errno.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

struct host_queue {
    pthread_mutex_t mutex;
    pthread_cond_t condition;
    size_t length;
    size_t item_size;
    size_t count;
    unsigned char *storage;
};

struct host_semaphore {
    pthread_mutex_t mutex;
    pthread_cond_t condition;
    unsigned count;
    unsigned maximum;
};

struct host_task {
    pthread_t thread;
    TaskFunction_t function;
    void *context;
};

static void timeout_from_ticks(
    TickType_t timeout_ticks,
    struct timespec *deadline)
{
    (void)clock_gettime(CLOCK_REALTIME, deadline);
    deadline->tv_sec += timeout_ticks / 1000U;
    deadline->tv_nsec +=
        (long)(timeout_ticks % 1000U) * 1000000L;
    if (deadline->tv_nsec >= 1000000000L) {
        ++deadline->tv_sec;
        deadline->tv_nsec -= 1000000000L;
    }
}

QueueHandle_t xQueueCreate(
    UBaseType_t length,
    UBaseType_t item_size)
{
    if (length == 0U || item_size == 0U) {
        return NULL;
    }
    struct host_queue *queue = calloc(1U, sizeof(*queue));
    if (queue == NULL) {
        return NULL;
    }
    queue->storage = calloc((size_t)length, (size_t)item_size);
    if (queue->storage == NULL) {
        free(queue);
        return NULL;
    }
    (void)pthread_mutex_init(&queue->mutex, NULL);
    (void)pthread_cond_init(&queue->condition, NULL);
    queue->length = length;
    queue->item_size = item_size;
    return queue;
}

BaseType_t xQueueSend(
    QueueHandle_t queue,
    const void *item,
    TickType_t timeout_ticks)
{
    (void)timeout_ticks;
    if (queue == NULL || item == NULL) {
        return pdFAIL;
    }
    (void)pthread_mutex_lock(&queue->mutex);
    if (queue->count == queue->length) {
        (void)pthread_mutex_unlock(&queue->mutex);
        return pdFAIL;
    }
    memcpy(
        queue->storage + queue->count * queue->item_size,
        item,
        queue->item_size);
    ++queue->count;
    (void)pthread_cond_signal(&queue->condition);
    (void)pthread_mutex_unlock(&queue->mutex);
    return pdPASS;
}

BaseType_t xQueueReceive(
    QueueHandle_t queue,
    void *item,
    TickType_t timeout_ticks)
{
    if (queue == NULL || item == NULL) {
        return pdFAIL;
    }
    (void)pthread_mutex_lock(&queue->mutex);
    while (queue->count == 0U) {
        if (timeout_ticks == 0U) {
            (void)pthread_mutex_unlock(&queue->mutex);
            return pdFAIL;
        }
        if (timeout_ticks == portMAX_DELAY) {
            (void)pthread_cond_wait(
                &queue->condition,
                &queue->mutex);
            continue;
        }
        struct timespec deadline;
        timeout_from_ticks(timeout_ticks, &deadline);
        const int wait_result = pthread_cond_timedwait(
            &queue->condition,
            &queue->mutex,
            &deadline);
        if (wait_result == ETIMEDOUT) {
            (void)pthread_mutex_unlock(&queue->mutex);
            return pdFAIL;
        }
    }
    memcpy(item, queue->storage, queue->item_size);
    if (queue->count > 1U) {
        memmove(
            queue->storage,
            queue->storage + queue->item_size,
            (queue->count - 1U) * queue->item_size);
    }
    --queue->count;
    (void)pthread_mutex_unlock(&queue->mutex);
    return pdPASS;
}

BaseType_t xQueueOverwrite(
    QueueHandle_t queue,
    const void *item)
{
    if (queue == NULL || item == NULL || queue->length != 1U) {
        return pdFAIL;
    }
    (void)pthread_mutex_lock(&queue->mutex);
    memcpy(queue->storage, item, queue->item_size);
    queue->count = 1U;
    (void)pthread_cond_signal(&queue->condition);
    (void)pthread_mutex_unlock(&queue->mutex);
    return pdPASS;
}

void vQueueDelete(QueueHandle_t queue)
{
    if (queue == NULL) {
        return;
    }
    (void)pthread_cond_destroy(&queue->condition);
    (void)pthread_mutex_destroy(&queue->mutex);
    free(queue->storage);
    free(queue);
}

static SemaphoreHandle_t create_semaphore(
    unsigned count,
    unsigned maximum)
{
    struct host_semaphore *semaphore = calloc(1U, sizeof(*semaphore));
    if (semaphore == NULL) {
        return NULL;
    }
    (void)pthread_mutex_init(&semaphore->mutex, NULL);
    (void)pthread_cond_init(&semaphore->condition, NULL);
    semaphore->count = count;
    semaphore->maximum = maximum;
    return semaphore;
}

SemaphoreHandle_t xSemaphoreCreateMutex(void)
{
    return create_semaphore(1U, 1U);
}

SemaphoreHandle_t xSemaphoreCreateBinary(void)
{
    return create_semaphore(0U, 1U);
}

BaseType_t xSemaphoreTake(
    SemaphoreHandle_t semaphore,
    TickType_t timeout_ticks)
{
    if (semaphore == NULL) {
        return pdFALSE;
    }
    (void)pthread_mutex_lock(&semaphore->mutex);
    while (semaphore->count == 0U) {
        if (timeout_ticks == 0U) {
            (void)pthread_mutex_unlock(&semaphore->mutex);
            return pdFALSE;
        }
        if (timeout_ticks == portMAX_DELAY) {
            (void)pthread_cond_wait(
                &semaphore->condition,
                &semaphore->mutex);
            continue;
        }
        struct timespec deadline;
        timeout_from_ticks(timeout_ticks, &deadline);
        const int wait_result = pthread_cond_timedwait(
            &semaphore->condition,
            &semaphore->mutex,
            &deadline);
        if (wait_result == ETIMEDOUT) {
            (void)pthread_mutex_unlock(&semaphore->mutex);
            return pdFALSE;
        }
    }
    --semaphore->count;
    (void)pthread_mutex_unlock(&semaphore->mutex);
    return pdTRUE;
}

BaseType_t xSemaphoreGive(SemaphoreHandle_t semaphore)
{
    if (semaphore == NULL) {
        return pdFALSE;
    }
    (void)pthread_mutex_lock(&semaphore->mutex);
    if (semaphore->count < semaphore->maximum) {
        ++semaphore->count;
    }
    (void)pthread_cond_signal(&semaphore->condition);
    (void)pthread_mutex_unlock(&semaphore->mutex);
    return pdTRUE;
}

void vSemaphoreDelete(SemaphoreHandle_t semaphore)
{
    if (semaphore == NULL) {
        return;
    }
    (void)pthread_cond_destroy(&semaphore->condition);
    (void)pthread_mutex_destroy(&semaphore->mutex);
    free(semaphore);
}

static void *task_entry(void *context)
{
    struct host_task *task = context;
    (void)usleep(1000U);
    task->function(task->context);
    return NULL;
}

BaseType_t xTaskCreate(
    TaskFunction_t task_function,
    const char *name,
    uint32_t stack_depth,
    void *context,
    UBaseType_t priority,
    TaskHandle_t *task_handle)
{
    (void)name;
    (void)stack_depth;
    (void)priority;
    if (task_function == NULL || task_handle == NULL) {
        return pdFAIL;
    }
    struct host_task *task = calloc(1U, sizeof(*task));
    if (task == NULL) {
        return pdFAIL;
    }
    task->function = task_function;
    task->context = context;
    if (pthread_create(&task->thread, NULL, task_entry, task) != 0) {
        free(task);
        return pdFAIL;
    }
    (void)pthread_detach(task->thread);
    *task_handle = task;
    return pdPASS;
}

void xTaskAbortDelay(TaskHandle_t task_handle)
{
    (void)task_handle;
}

void vTaskDelete(TaskHandle_t task_handle)
{
    (void)task_handle;
}
