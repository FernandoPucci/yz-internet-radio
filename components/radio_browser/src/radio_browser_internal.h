#pragma once

#include "radio_browser/radio_browser.h"

#ifdef RADIO_BROWSER_HOST_TEST
#include <pthread.h>
typedef pthread_mutex_t radio_browser_mutex_t;
#else
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
typedef SemaphoreHandle_t radio_browser_mutex_t;
#endif

struct radio_browser {
    radio_browser_mutex_t mutex;
    radio_browser_config_t config;
    radio_browser_mirror_t mirrors[RADIO_BROWSER_MAX_MIRRORS];
    size_t mirror_count;
    bool initialized;
};
