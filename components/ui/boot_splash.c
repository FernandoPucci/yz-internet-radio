#include "boot_splash.h"

#include "firmware_version.h"
#include "esp_check.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/task.h"
#include "lvgl.h"

#define BOOT_SPLASH_DURATION_US (5LL * 1000 * 1000)

static const char *TAG = "boot_splash";

extern const lv_font_t yz_font_dejavu_sans_bold_14;

extern const uint8_t _binary_boot_splash_rgb565_bin_start[]
    asm("_binary_boot_splash_rgb565_bin_start");
extern const uint8_t _binary_boot_splash_rgb565_bin_end[]
    asm("_binary_boot_splash_rgb565_bin_end");

static void boot_splash_task(void *context)
{
    boot_splash_t *splash = (boot_splash_t *)context;
    /*
     * Delay against the absolute deadline instead of polling at a fixed
     * interval. The final short delay compensates for FreeRTOS tick
     * quantization so the measured visibility cannot be below five seconds.
     */
    while (true) {
        const int64_t remaining_us =
            BOOT_SPLASH_DURATION_US -
            (esp_timer_get_time() - splash->visible_since_us);
        if (remaining_us <= 0) {
            break;
        }

        TickType_t delay_ticks = pdMS_TO_TICKS((remaining_us + 999) / 1000);
        if (delay_ticks == 0) {
            delay_ticks = 1;
        }
        vTaskDelay(delay_ticks);
    }

    ESP_LOGI(
        TAG,
        "minimum visibility elapsed_ms=%lld",
        (esp_timer_get_time() - splash->visible_since_us) / 1000);

    if (!splash->display_ready) {
        ESP_LOGE(TAG, "main UI transition blocked: display is not ready");
        atomic_store(&splash->lifecycle, BOOT_SPLASH_LIFECYCLE_FINISHED);
        vTaskDelete(NULL);
        return;
    }

    uint_fast8_t expected = BOOT_SPLASH_LIFECYCLE_RUNNING;
    if (!atomic_compare_exchange_strong(
            &splash->lifecycle,
            &expected,
            BOOT_SPLASH_LIFECYCLE_TRANSITION_CLAIMED)) {
        ESP_LOGI(TAG, "main UI transition cancelled before deadline");
        vTaskDelete(NULL);
        return;
    }

    if (splash->transition_started) {
        ESP_LOGE(TAG, "main UI transition already started; refusing duplicate call");
        atomic_store(&splash->lifecycle, BOOT_SPLASH_LIFECYCLE_FINISHED);
        vTaskDelete(NULL);
        return;
    }

    splash->transition_started = true;
    ESP_LOGI(TAG, "readiness conditions met; transitioning to main UI");
    esp_err_t err = splash->ready_callback(splash->callback_context);
    if (err != ESP_OK) {
        ESP_LOGE(
            TAG,
            "main UI transition failed; splash remains active: %s",
            esp_err_to_name(err));
    } else {
        splash->ui_ready = true;
        ESP_LOGI(TAG, "main UI transition completed");
    }
    atomic_store(&splash->lifecycle, BOOT_SPLASH_LIFECYCLE_FINISHED);
    vTaskDelete(NULL);
}

esp_err_t boot_splash_start(
    boot_splash_t *splash,
    display_platform_t *display,
    boot_splash_ready_callback_t ready_callback,
    void *callback_context)
{
    if (splash == NULL ||
        display == NULL ||
        display->io == NULL ||
        display->panel == NULL ||
        ready_callback == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    splash->display = display;
    splash->ready_callback = ready_callback;
    splash->callback_context = callback_context;
    splash->display_ready = true;
    splash->transition_started = false;
    splash->ui_ready = false;
    atomic_store(&splash->lifecycle, BOOT_SPLASH_LIFECYCLE_RUNNING);

    ESP_LOGI(TAG, "drawing embedded RGB565 splash");
    ESP_RETURN_ON_ERROR(
        display_platform_draw_rgb565(
            display,
            _binary_boot_splash_rgb565_bin_start,
            _binary_boot_splash_rgb565_bin_end,
            "boot_splash_rgb565",
            DISPLAY_WIDTH,
            DISPLAY_HEIGHT),
        TAG,
        "splash draw failed");

    char version_text[96];
    int version_text_length = snprintf(
        version_text,
        sizeof(version_text),
        "Versão: %s",
        firmware_version_get());
    if (version_text_length < 0 ||
        (size_t)version_text_length >= sizeof(version_text)) {
        return ESP_ERR_INVALID_SIZE;
    }

    ESP_LOGI(
        TAG,
        "drawing firmware version=%s mode=%s",
        firmware_version_get(),
        firmware_version_build_mode_get());
    ESP_RETURN_ON_ERROR(
        display_platform_draw_rgb565_text_overlay(
            display,
            _binary_boot_splash_rgb565_bin_start,
            _binary_boot_splash_rgb565_bin_end,
            DISPLAY_WIDTH,
            DISPLAY_HEIGHT,
            version_text,
            &yz_font_dejavu_sans_bold_14,
            5,
            0xFFE0,
            0x0000),
        TAG,
        "splash version overlay failed");

    splash->visible_since_us = esp_timer_get_time();
    BaseType_t task_created = xTaskCreate(
        boot_splash_task,
        "boot_splash",
        3072,
        splash,
        3,
        NULL);
    if (task_created != pdPASS) {
        ESP_LOGE(TAG, "failed to create splash transition task");
        return ESP_ERR_NO_MEM;
    }

    ESP_LOGI(TAG, "splash visible for at least 5000 ms");
    return ESP_OK;
}

esp_err_t boot_splash_cancel(boot_splash_t *splash)
{
    if (splash == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    uint_fast8_t expected = BOOT_SPLASH_LIFECYCLE_RUNNING;
    if (!atomic_compare_exchange_strong(
            &splash->lifecycle,
            &expected,
            BOOT_SPLASH_LIFECYCLE_CANCELLED)) {
        return expected == BOOT_SPLASH_LIFECYCLE_TRANSITION_CLAIMED
                   ? ESP_ERR_INVALID_STATE
                   : ESP_OK;
    }
    ESP_LOGI(TAG, "main UI transition cancelled by standby request");
    return ESP_OK;
}

boot_splash_lifecycle_t boot_splash_get_lifecycle(
    const boot_splash_t *splash)
{
    if (splash == NULL) {
        return BOOT_SPLASH_LIFECYCLE_FINISHED;
    }
    return (boot_splash_lifecycle_t)atomic_load(&splash->lifecycle);
}
