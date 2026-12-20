#pragma once

#include "display_platform.h"
#include "esp_err.h"

#include <stdbool.h>
#include <stdint.h>

typedef enum {
    UI_LAST_INPUT_EVENT_NONE = 0,
    UI_LAST_INPUT_EVENT_ROTATE_CW,
    UI_LAST_INPUT_EVENT_ROTATE_CCW,
    UI_LAST_INPUT_EVENT_BUTTON_PRESSED,
    UI_LAST_INPUT_EVENT_BUTTON_RELEASED,
    UI_LAST_INPUT_EVENT_BUTTON_CLICK,
} ui_last_input_event_t;

typedef struct {
    uint32_t rotate_cw_count;
    uint32_t rotate_ccw_count;
    uint32_t button_press_count;
    uint32_t button_release_count;
    uint32_t button_click_count;
    uint32_t central_queue_overflow_count;
    ui_last_input_event_t last_event;
    bool button_pressed;
} ui_diagnostic_state_t;

typedef esp_err_t (*main_ui_diagnostic_provider_t)(
    ui_diagnostic_state_t *state,
    void *context);

esp_err_t main_ui_start(void *context);
esp_err_t main_ui_start_with_provider(
    void *context,
    main_ui_diagnostic_provider_t provider,
    void *provider_context);
