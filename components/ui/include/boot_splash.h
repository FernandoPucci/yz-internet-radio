#pragma once

#include "display_platform.h"
#include "esp_err.h"
#include <stdbool.h>
#include <stdatomic.h>

typedef esp_err_t (*boot_splash_ready_callback_t)(void *context);

typedef struct {
    display_platform_t *display;
    boot_splash_ready_callback_t ready_callback;
    void *callback_context;
    int64_t visible_since_us;
    bool display_ready;
    bool transition_started;
    bool ui_ready;
    atomic_uint_fast8_t lifecycle;
} boot_splash_t;

typedef enum {
    BOOT_SPLASH_LIFECYCLE_RUNNING = 0,
    BOOT_SPLASH_LIFECYCLE_CANCELLED,
    BOOT_SPLASH_LIFECYCLE_TRANSITION_CLAIMED,
    BOOT_SPLASH_LIFECYCLE_FINISHED,
} boot_splash_lifecycle_t;

esp_err_t boot_splash_start(
    boot_splash_t *splash,
    display_platform_t *display,
    boot_splash_ready_callback_t ready_callback,
    void *callback_context);

/*
 * Cancels the future Splash -> main UI transition. This operation is
 * successful only while the Splash task still owns the RUNNING state.
 */
esp_err_t boot_splash_cancel(boot_splash_t *splash);

boot_splash_lifecycle_t boot_splash_get_lifecycle(
    const boot_splash_t *splash);
