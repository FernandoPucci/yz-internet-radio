#include "stream_transport/stream_transport_idle.h"

#include <stddef.h>

void stream_transport_idle_tracker_initialize(
    stream_transport_idle_tracker_t *tracker,
    int64_t now_us)
{
    if (tracker == NULL) {
        return;
    }
    tracker->last_activity_us = now_us;
}

void stream_transport_idle_tracker_record_activity(
    stream_transport_idle_tracker_t *tracker,
    int64_t now_us)
{
    if (tracker == NULL) {
        return;
    }
    tracker->last_activity_us = now_us;
}

bool stream_transport_idle_tracker_expired(
    const stream_transport_idle_tracker_t *tracker,
    int64_t now_us,
    uint32_t max_idle_time_ms)
{
    if (tracker == NULL || now_us < tracker->last_activity_us) {
        return false;
    }

    return now_us - tracker->last_activity_us >=
           (int64_t)max_idle_time_ms * 1000LL;
}
