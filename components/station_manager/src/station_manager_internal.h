#pragma once

#include "station_manager/station_manager.h"

#ifndef STATION_MANAGER_HOST_TEST
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#else
#include <pthread.h>
#endif

#ifdef STATION_MANAGER_HOST_TEST
typedef pthread_mutex_t station_mutex_t;
#else
typedef SemaphoreHandle_t station_mutex_t;
#endif

struct station_manager {
    station_mutex_t mutex;
    station_t favorites[STATION_MANAGER_MAX_FAVORITES];
    size_t favorite_count;
    station_id_t selected_id;
    station_id_t next_dynamic_sequence;
    station_t temporary;
    bool initialized;
    bool selected;
    bool temporary_valid;
};

/*
 * The host and target layouts differ because the host uses pthread_mutex_t
 * while ESP-IDF stores a FreeRTOS semaphore handle in the manager.
 */
#ifdef STATION_MANAGER_HOST_TEST
_Static_assert(sizeof(station_manager_t) == 82080U,
               "unexpected host station_manager_t layout");
#else
_Static_assert(sizeof(station_manager_t) == 82048U,
               "unexpected ESP-IDF station_manager_t layout");
#endif
