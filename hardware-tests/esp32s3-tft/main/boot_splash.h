#pragma once

#include "display_platform.h"
#include "esp_err.h"
#include <stdbool.h>

typedef esp_err_t (*boot_splash_ready_callback_t)(void *context);

typedef struct {
    display_platform_t *display;
    boot_splash_ready_callback_t ready_callback;
    void *callback_context;
    int64_t visible_since_us;
    bool display_ready;
    bool transition_started;
    bool ui_ready;
} boot_splash_t;

esp_err_t boot_splash_start(
    boot_splash_t *splash,
    display_platform_t *display,
    boot_splash_ready_callback_t ready_callback,
    void *callback_context);
