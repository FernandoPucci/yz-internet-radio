#include "stream_transport/stream_transport_idle.h"

#include <assert.h>

static void test_positive_read_restarts_idle_window(void)
{
    stream_transport_idle_tracker_t tracker;
    stream_transport_idle_tracker_initialize(&tracker, 0);

    assert(!stream_transport_idle_tracker_expired(
        &tracker,
        14999000,
        15000U));

    /*
     * A positive body read at 14.999 s must become the new reference.
     * Without this reset, the next check at 20 s would expire against the
     * original reference at zero.
     */
    stream_transport_idle_tracker_record_activity(&tracker, 14999000);
    assert(!stream_transport_idle_tracker_expired(
        &tracker,
        20000000,
        15000U));
    assert(stream_transport_idle_tracker_expired(
        &tracker,
        29999000,
        15000U));
}

static void test_clock_regression_does_not_expire(void)
{
    stream_transport_idle_tracker_t tracker;
    stream_transport_idle_tracker_initialize(&tracker, 10000);

    assert(!stream_transport_idle_tracker_expired(
        &tracker,
        9999,
        15000U));
}

int main(void)
{
    test_positive_read_restarts_idle_window();
    test_clock_regression_does_not_expire();
    return 0;
}
