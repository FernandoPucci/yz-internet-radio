#pragma once

#include <stddef.h>
#include <stdbool.h>
#include <stdint.h>

#include "station_manager/station_model.h"

#define APPLICATION_AUDIO_METADATA_MAX_LEN 256U

typedef enum {
    APPLICATION_EVENT_NONE = 0,
    APPLICATION_EVENT_INPUT_ROTATE_CW,
    APPLICATION_EVENT_INPUT_ROTATE_CCW,
    APPLICATION_EVENT_INPUT_BUTTON_PRESSED,
    APPLICATION_EVENT_INPUT_BUTTON_RELEASED,
    APPLICATION_EVENT_INPUT_BUTTON_CLICK,
    APPLICATION_EVENT_INPUT_BUTTON_LONG_PRESS,
    APPLICATION_EVENT_AUDIO_TEST_TOGGLE,
    APPLICATION_EVENT_AUDIO_PLAY,
    APPLICATION_EVENT_AUDIO_STOP,
    APPLICATION_EVENT_AUDIO_STATE_CHANGED,
    APPLICATION_EVENT_DISCOVERY_PLAY,
    APPLICATION_EVENT_DISCOVERY_FAVORITE,
    APPLICATION_EVENT_STATION_FAVORITE,
    APPLICATION_EVENT_STATION_UNFAVORITE,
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

typedef enum {
    APPLICATION_AUDIO_CODEC_UNKNOWN = 0,
    APPLICATION_AUDIO_CODEC_AAC,
} application_audio_codec_t;

typedef enum {
    APPLICATION_CATALOG_OPERATION_IDLE = 0,
    APPLICATION_CATALOG_OPERATION_FAVORITING,
    APPLICATION_CATALOG_OPERATION_UNFAVORITING,
    APPLICATION_CATALOG_OPERATION_STOPPING,
    APPLICATION_CATALOG_OPERATION_COMPLETED,
    APPLICATION_CATALOG_OPERATION_ERROR,
} application_catalog_operation_state_t;

typedef union {
    int32_t value;
    struct {
        station_id_t station_id;
        bool temporary;
    } command;
    struct {
        int32_t state;
        int32_t error;
        bool format_valid;
        int32_t codec;
        uint32_t sample_rate_hz;
        uint8_t channels;
        uint8_t bits_per_sample;
        uint32_t bitrate_bps;
        uint64_t request_id;
        uint32_t session_generation;
    } audio;
    struct {
        uint64_t discovery_request_id;
        uint32_t page_generation;
        uint16_t result_index;
    } discovery;
    struct {
        station_id_t station_id;
    } station;
} application_event_payload_t;

typedef struct {
    application_event_type_t type;
    application_event_origin_t origin;
    application_event_payload_t payload;
    int64_t timestamp_us;
} application_event_t;

typedef struct {
    bool initialized;
    bool valid;
    bool ever_valid;
    bool humidity_available;
    float temperature_c;
    float pressure_hpa;
    int64_t timestamp_us;
    int32_t last_error;
} application_environmental_state_t;

typedef struct {
    uint32_t rotate_cw_count;
    uint32_t rotate_ccw_count;
    uint32_t button_press_count;
    uint32_t button_release_count;
    uint32_t button_click_count;
    uint32_t button_long_press_count;
    uint32_t central_queue_overflow_count;
    uint32_t navigation_gesture_count;
    int32_t navigation_gesture_direction;
    application_event_type_t last_event;
    application_event_origin_t last_origin;
    int64_t last_event_timestamp_us;
    bool button_pressed;
    application_playback_state_t playback_state;
    int32_t playback_error;
    bool audio_format_valid;
    application_audio_codec_t audio_codec;
    uint32_t audio_sample_rate_hz;
    uint8_t audio_channels;
    uint8_t audio_bits_per_sample;
    uint32_t audio_bitrate_bps;
    bool audio_metadata_valid;
    bool audio_metadata_truncated;
    size_t audio_metadata_bytes;
    char audio_metadata[APPLICATION_AUDIO_METADATA_MAX_LEN + 1U];
    uint64_t last_command_request_id;
    uint64_t active_playback_request_id;
    uint32_t active_session_generation;
    bool playback_session_valid;
    bool playback_station_valid;
    station_t playback_station;
    uint64_t last_command_error_request_id;
    int32_t last_command_error;
    uint64_t last_catalog_operation_id;
    application_catalog_operation_state_t catalog_operation_state;
    int32_t catalog_operation_error;
    application_environmental_state_t environmental;
} application_state_t;

typedef struct {
    bool truncated;
    size_t bytes;
    char text[APPLICATION_AUDIO_METADATA_MAX_LEN + 1U];
} application_audio_metadata_t;
