#pragma once

#include "radio_browser/radio_browser.h"

#ifdef RADIO_BROWSER_HOST_TEST
#include <pthread.h>
typedef pthread_mutex_t radio_browser_mutex_t;
typedef pthread_cond_t radio_browser_idle_signal_t;
#else
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
typedef SemaphoreHandle_t radio_browser_mutex_t;
typedef SemaphoreHandle_t radio_browser_idle_signal_t;
#endif

struct radio_browser {
    radio_browser_mutex_t mutex;
    radio_browser_idle_signal_t idle_signal;
    radio_browser_config_t config;
    radio_browser_mirror_t mirrors[RADIO_BROWSER_MAX_MIRRORS];
    size_t mirror_count;
    size_t active_operations;
    uint64_t active_request_id;
    uint64_t cancelled_request_id;
    uint64_t cancel_generation;
    bool initialized;
    bool destroying;
};

#ifdef RADIO_BROWSER_HOST_TEST
void radio_browser_host_test_block_http(bool blocked);
void radio_browser_host_test_wait_http_entered(void);
#endif
