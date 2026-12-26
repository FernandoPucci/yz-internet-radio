#pragma once

#include "station_storage/station_storage.h"

#ifdef STATION_STORAGE_HOST_TEST
#include <pthread.h>
typedef pthread_mutex_t station_storage_mutex_t;
typedef int station_storage_wl_handle_t;
#else
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "wear_levelling.h"
typedef SemaphoreHandle_t station_storage_mutex_t;
typedef wl_handle_t station_storage_wl_handle_t;
#endif

struct station_storage {
    station_storage_mutex_t mutex;
    station_storage_mutex_t transaction_mutex;
    station_storage_wl_handle_t wl_handle;
    station_storage_status_t status;
    bool initialized;
};
