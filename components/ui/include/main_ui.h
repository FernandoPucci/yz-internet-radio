#pragma once

#include "display_platform.h"
#include "esp_err.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define UI_WIFI_SSID_MAX_LEN 32U
#define UI_AUDIO_METADATA_MAX_LEN 256U
#define UI_CLOCK_TEXT_MAX_LEN 8U
#define UI_STANDBY_CLOCK_TEXT_MAX_LEN 8U
#define UI_CLOCK_DATE_MAX_LEN 32U
#define UI_CLOCK_YEAR_MAX_LEN 20U
#define UI_DISCOVERY_NAME_MAX_LEN 96U
#define UI_DISCOVERY_TAG_MAX_LEN 96U
#define UI_DISCOVERY_COUNTRY_MAX_LEN 64U
#define UI_DISCOVERY_CODEC_MAX_LEN 32U
#define UI_DISCOVERY_VISIBLE_RESULTS 4U

typedef enum {
    UI_LAST_INPUT_EVENT_NONE = 0,
    UI_LAST_INPUT_EVENT_ROTATE_CW,
    UI_LAST_INPUT_EVENT_ROTATE_CCW,
    UI_LAST_INPUT_EVENT_BUTTON_PRESSED,
    UI_LAST_INPUT_EVENT_BUTTON_RELEASED,
    UI_LAST_INPUT_EVENT_BUTTON_CLICK,
    UI_LAST_INPUT_EVENT_BUTTON_LONG_PRESS,
} ui_last_input_event_t;

typedef enum {
    UI_WIFI_STATE_UNAVAILABLE = 0,
    UI_WIFI_STATE_NO_CONFIGURATION,
    UI_WIFI_STATE_SCANNING,
    UI_WIFI_STATE_CONNECTING,
    UI_WIFI_STATE_CONNECTED,
    UI_WIFI_STATE_AUTHENTICATION_FAILED,
    UI_WIFI_STATE_AP_UNAVAILABLE,
    UI_WIFI_STATE_DISCONNECTED,
    UI_WIFI_STATE_RECONNECTING,
    UI_WIFI_STATE_ERROR,
} ui_wifi_state_t;

typedef struct {
    ui_wifi_state_t state;
    bool ssid_valid;
    uint8_t ssid[UI_WIFI_SSID_MAX_LEN];
    size_t ssid_len;
    bool rssi_valid;
    int8_t rssi;
    bool ipv4_valid;
    uint8_t ipv4[4];
    bool ipv4_ready;
    uint16_t last_driver_reason;
} ui_wifi_diagnostic_state_t;

typedef enum {
    UI_AUDIO_STATE_UNAVAILABLE = 0,
    UI_AUDIO_STATE_STANDBY,
    UI_AUDIO_STATE_INITIALIZING,
    UI_AUDIO_STATE_CONNECTING,
    UI_AUDIO_STATE_BUFFERING,
    UI_AUDIO_STATE_READY,
    UI_AUDIO_STATE_RUNNING,
    UI_AUDIO_STATE_STOPPING,
    UI_AUDIO_STATE_ERROR,
    UI_AUDIO_STATE_STOPPED,
} ui_audio_state_t;

typedef enum {
    UI_AUDIO_PATTERN_SILENCE = 0,
    UI_AUDIO_PATTERN_LEFT_ONLY,
    UI_AUDIO_PATTERN_RIGHT_ONLY,
    UI_AUDIO_PATTERN_STEREO,
} ui_audio_pattern_t;

typedef enum {
    UI_AUDIO_CODEC_UNKNOWN = 0,
    UI_AUDIO_CODEC_AAC,
} ui_audio_codec_t;

typedef struct {
    bool available;
    bool diagnostic_mode;
    ui_audio_state_t state;
    bool format_valid;
    ui_audio_codec_t codec;
    uint32_t audio_sample_rate_hz;
    uint8_t audio_channels;
    uint8_t audio_bits_per_sample;
    uint32_t audio_bitrate_bps;
    bool metadata_valid;
    bool metadata_truncated;
    size_t metadata_bytes;
    char metadata[UI_AUDIO_METADATA_MAX_LEN + 1U];
    char station_name[UI_DISCOVERY_NAME_MAX_LEN + 1U];
    ui_audio_pattern_t pattern;
    bool left_active;
    bool right_active;
    uint32_t sample_rate_hz;
    uint32_t tone_frequency_hz;
    uint32_t data_bit_width;
    uint32_t slot_bit_width;
    uint32_t dma_desc_num;
    uint32_t dma_frame_num;
    uint32_t stage_duration_ms;
    uint32_t runtime_ms;
    uint32_t cycle_count;
    uint64_t frames_sent;
    uint64_t write_calls;
    uint64_t write_failures;
    uint64_t write_timeouts;
    int32_t last_error;
} ui_audio_diagnostic_state_t;

typedef struct {
    bool initialized;
    bool valid;
    bool ever_valid;
    bool humidity_available;
    float temperature_c;
    float pressure_hpa;
    int64_t timestamp_us;
    int32_t last_error;
} ui_environmental_state_t;

typedef enum {
    UI_DISCOVERY_PHASE_UNAVAILABLE = 0,
    UI_DISCOVERY_PHASE_IDLE,
    UI_DISCOVERY_PHASE_LOADING,
    UI_DISCOVERY_PHASE_CANCELLING,
    UI_DISCOVERY_PHASE_READY,
    UI_DISCOVERY_PHASE_EMPTY,
    UI_DISCOVERY_PHASE_ERROR,
    UI_DISCOVERY_PHASE_COMPLETED,
} ui_discovery_phase_t;

typedef enum {
    UI_DISCOVERY_COMPATIBILITY_UNKNOWN = 0,
    UI_DISCOVERY_COMPATIBILITY_COMPATIBLE,
    UI_DISCOVERY_COMPATIBILITY_INCOMPATIBLE,
} ui_discovery_compatibility_t;

typedef struct {
    uint64_t discovery_request_id;
    uint32_t page_generation;
    uint16_t result_index;
} ui_discovery_token_t;

typedef struct {
    ui_discovery_token_t token;
    uint64_t station_id;
    char name[UI_DISCOVERY_NAME_MAX_LEN + 1U];
    char country[UI_DISCOVERY_COUNTRY_MAX_LEN + 1U];
    char tags[UI_DISCOVERY_TAG_MAX_LEN + 1U];
    char codec[UI_DISCOVERY_CODEC_MAX_LEN + 1U];
    uint32_t bitrate_bps;
    bool bitrate_valid;
    ui_discovery_compatibility_t compatibility;
} ui_discovery_result_t;

typedef struct {
    bool available;
    ui_discovery_phase_t phase;
    uint64_t discovery_request_id;
    uint32_t page_generation;
    uint32_t offset;
    uint32_t limit;
    uint32_t window_offset;
    size_t count;
    bool has_more;
    size_t visible_count;
    ui_discovery_result_t results[UI_DISCOVERY_VISIBLE_RESULTS];
    size_t favorite_count;
    size_t favorite_visible_count;
    ui_discovery_result_t favorites[UI_DISCOVERY_VISIBLE_RESULTS];
    uint64_t catalog_operation_id;
    int32_t catalog_error;
    bool catalog_operation_pending;
} ui_discovery_state_t;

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
    ui_last_input_event_t last_event;
    bool button_pressed;
    ui_wifi_diagnostic_state_t wifi;
    ui_audio_diagnostic_state_t audio;
    ui_environmental_state_t environmental;
    ui_discovery_state_t discovery;
} ui_diagnostic_state_t;

typedef enum {
    UI_COMMAND_NONE = 0,
    UI_COMMAND_AUDIO_TEST_TOGGLE,
    UI_COMMAND_AUDIO_PLAY,
    UI_COMMAND_AUDIO_STOP,
} ui_command_t;

typedef enum {
    UI_DISCOVERY_COMMAND_NONE = 0,
    UI_DISCOVERY_COMMAND_SEARCH,
    UI_DISCOVERY_COMMAND_CANCEL,
    UI_DISCOVERY_COMMAND_PLAY_RESULT,
    UI_DISCOVERY_COMMAND_FAVORITE_RESULT,
    UI_DISCOVERY_COMMAND_PLAY_FAVORITE,
    UI_DISCOVERY_COMMAND_UNFAVORITE,
    UI_DISCOVERY_COMMAND_NEXT_PAGE,
    UI_DISCOVERY_COMMAND_PREVIOUS_PAGE,
} ui_discovery_command_type_t;

typedef struct {
    ui_discovery_command_type_t type;
    ui_discovery_token_t token;
    uint64_t station_id;
    uint32_t offset;
    uint32_t limit;
    char name[UI_DISCOVERY_NAME_MAX_LEN + 1U];
    char country_code[3];
    char tag[UI_DISCOVERY_TAG_MAX_LEN + 1U];
} ui_discovery_command_t;

typedef enum {
    MAIN_UI_MODE_NORMAL = 0,
    MAIN_UI_MODE_SHUTDOWN_ANIMATION,
    MAIN_UI_MODE_STANDBY,
    MAIN_UI_MODE_SHUTDOWN_ERROR,
} main_ui_mode_t;

typedef enum {
    MAIN_UI_LIFECYCLE_PRESENTATION_STARTED = 0,
    MAIN_UI_LIFECYCLE_ANIMATION_DONE,
    MAIN_UI_LIFECYCLE_STANDBY_PRESENTED,
} main_ui_lifecycle_event_t;

typedef esp_err_t (*main_ui_diagnostic_provider_t)(
    ui_diagnostic_state_t *state,
    void *context);
typedef esp_err_t (*main_ui_command_sink_t)(
    ui_command_t command,
    void *context);
typedef esp_err_t (*main_ui_discovery_provider_t)(
    ui_discovery_state_t *state,
    void *context);
typedef esp_err_t (*main_ui_discovery_command_sink_t)(
    const ui_discovery_command_t *command,
    void *context);
typedef void (*main_ui_lifecycle_sink_t)(
    main_ui_lifecycle_event_t event,
    void *context);
typedef struct {
    bool valid;
    char text[UI_CLOCK_TEXT_MAX_LEN + 1U];
    char standby_text[UI_STANDBY_CLOCK_TEXT_MAX_LEN + 1U];
    char date_text[UI_CLOCK_DATE_MAX_LEN + 1U];
    char year_text[UI_CLOCK_YEAR_MAX_LEN + 1U];
    uint32_t generation;
    int64_t next_minute_monotonic_us;
} main_ui_clock_snapshot_t;
typedef esp_err_t (*main_ui_clock_provider_t)(
    bool refresh,
    main_ui_clock_snapshot_t *snapshot,
    void *context);

esp_err_t main_ui_set_lifecycle_sink(
    main_ui_lifecycle_sink_t sink,
    void *context);

esp_err_t main_ui_set_discovery_provider(
    main_ui_discovery_provider_t provider,
    void *context);

esp_err_t main_ui_set_discovery_command_sink(
    main_ui_discovery_command_sink_t sink,
    void *context);

esp_err_t main_ui_request_mode(main_ui_mode_t mode);

bool main_ui_is_discovery_active(void);

esp_err_t main_ui_start(void *context);
esp_err_t main_ui_start_with_provider(
    void *context,
    main_ui_diagnostic_provider_t provider,
    void *provider_context);
esp_err_t main_ui_start_with_provider_and_command(
    void *context,
    main_ui_diagnostic_provider_t provider,
    void *provider_context,
    main_ui_command_sink_t command_sink,
    void *command_context);
esp_err_t main_ui_start_with_provider_and_command_and_clock(
    void *context,
    main_ui_diagnostic_provider_t provider,
    void *provider_context,
    main_ui_command_sink_t command_sink,
    void *command_context,
    main_ui_clock_provider_t clock_provider,
    void *clock_context);
