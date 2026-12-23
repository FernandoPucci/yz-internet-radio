#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    int64_t last_activity_us;
} stream_transport_idle_tracker_t;

void stream_transport_idle_tracker_initialize(
    stream_transport_idle_tracker_t *tracker,
    int64_t now_us);

void stream_transport_idle_tracker_record_activity(
    stream_transport_idle_tracker_t *tracker,
    int64_t now_us);

bool stream_transport_idle_tracker_expired(
    const stream_transport_idle_tracker_t *tracker,
    int64_t now_us,
    uint32_t max_idle_time_ms);
