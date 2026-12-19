#include "boot_splash.h"

#include "esp_check.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/task.h"

#define BOOT_SPLASH_DURATION_US (5LL * 1000 * 1000)

static const char *TAG = "boot_splash";

extern const uint8_t _binary_boot_splash_rgb565_bin_start[]
    asm("_binary_boot_splash_rgb565_bin_start");
extern const uint8_t _binary_boot_splash_rgb565_bin_end[]
    asm("_binary_boot_splash_rgb565_bin_end");

static void boot_splash_task(void *context)
{
    boot_splash_t *splash = (boot_splash_t *)context;
    vTaskDelay(pdMS_TO_TICKS(BOOT_SPLASH_DURATION_US / 1000));

    ESP_LOGI(
        TAG,
        "minimum visibility elapsed_ms=%lld",
        (esp_timer_get_time() - splash->visible_since_us) / 1000);

    if (!splash->display_ready) {
        ESP_LOGE(TAG, "main UI transition blocked: display is not ready");
        vTaskDelete(NULL);
        return;
    }

    if (splash->transition_started) {
        ESP_LOGE(TAG, "main UI transition already started; refusing duplicate call");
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
