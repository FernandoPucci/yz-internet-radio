#pragma once

#include "display_platform.h"
#include "esp_err.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define UI_WIFI_SSID_MAX_LEN 32U

typedef enum {
    UI_LAST_INPUT_EVENT_NONE = 0,
    UI_LAST_INPUT_EVENT_ROTATE_CW,
    UI_LAST_INPUT_EVENT_ROTATE_CCW,
    UI_LAST_INPUT_EVENT_BUTTON_PRESSED,
    UI_LAST_INPUT_EVENT_BUTTON_RELEASED,
    UI_LAST_INPUT_EVENT_BUTTON_CLICK,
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

typedef struct {
    uint32_t rotate_cw_count;
    uint32_t rotate_ccw_count;
    uint32_t button_press_count;
    uint32_t button_release_count;
    uint32_t button_click_count;
    uint32_t central_queue_overflow_count;
    ui_last_input_event_t last_event;
    bool button_pressed;
    ui_wifi_diagnostic_state_t wifi;
} ui_diagnostic_state_t;

typedef esp_err_t (*main_ui_diagnostic_provider_t)(
    ui_diagnostic_state_t *state,
    void *context);

esp_err_t main_ui_start(void *context);
esp_err_t main_ui_start_with_provider(
    void *context,
    main_ui_diagnostic_provider_t provider,
    void *provider_context);
