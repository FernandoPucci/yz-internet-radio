#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef enum {
    APPLICATION_EVENT_NONE = 0,
    APPLICATION_EVENT_INPUT_ROTATE_CW,
    APPLICATION_EVENT_INPUT_ROTATE_CCW,
    APPLICATION_EVENT_INPUT_BUTTON_PRESSED,
    APPLICATION_EVENT_INPUT_BUTTON_RELEASED,
    APPLICATION_EVENT_INPUT_BUTTON_CLICK,
    APPLICATION_EVENT_AUDIO_TEST_TOGGLE,
    APPLICATION_EVENT_AUDIO_PLAY,
    APPLICATION_EVENT_AUDIO_STOP,
    APPLICATION_EVENT_AUDIO_STATE_CHANGED,
} application_event_type_t;

typedef enum {
    APPLICATION_EVENT_ORIGIN_UNKNOWN = 0,
    APPLICATION_EVENT_ORIGIN_ENCODER_1,
    APPLICATION_EVENT_ORIGIN_UI,
} application_event_origin_t;

typedef enum {
    APPLICATION_PLAYBACK_STATE_STANDBY = 0,
    APPLICATION_PLAYBACK_STATE_CONNECTING,
    APPLICATION_PLAYBACK_STATE_BUFFERING,
    APPLICATION_PLAYBACK_STATE_PLAYING,
    APPLICATION_PLAYBACK_STATE_STOPPING,
    APPLICATION_PLAYBACK_STATE_ERROR,
} application_playback_state_t;

typedef union {
    int32_t value;
    struct {
        int32_t state;
        int32_t error;
    } audio;
} application_event_payload_t;

typedef struct {
    application_event_type_t type;
    application_event_origin_t origin;
    application_event_payload_t payload;
    int64_t timestamp_us;
} application_event_t;

typedef struct {
    uint32_t rotate_cw_count;
    uint32_t rotate_ccw_count;
    uint32_t button_press_count;
    uint32_t button_release_count;
    uint32_t button_click_count;
    uint32_t central_queue_overflow_count;
    uint32_t navigation_gesture_count;
    int32_t navigation_gesture_direction;
    application_event_type_t last_event;
    application_event_origin_t last_origin;
    int64_t last_event_timestamp_us;
    bool button_pressed;
    application_playback_state_t playback_state;
    int32_t playback_error;
} application_state_t;

