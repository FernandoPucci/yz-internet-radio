#include "boot_splash.h"
#include "display_platform.h"
#include "esp_lvgl_port.h"
#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_idf_version.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "main_ui.h"
#include <stdbool.h>

static const char *TAG = "display_app";
static display_platform_t s_display;
static boot_splash_t s_splash;
static bool s_ui_transition_attempted;
static bool s_ui_ready;

esp_err_t main_ui_start(void *context);

static esp_err_t transition_to_main_ui(void *context)
{
    if (s_ui_transition_attempted || s_ui_ready) {
        ESP_LOGE(TAG, "main UI transition requested more than once");
        return ESP_ERR_INVALID_STATE;
    }

    s_ui_transition_attempted = true;
    esp_err_t err = main_ui_start(context);
    if (err != ESP_OK) {
        ESP_LOGE(
            TAG,
            "main UI initialization failed; UI is not ready: %s",
            esp_err_to_name(err));
        return err;
    }

    s_ui_ready = true;
    ESP_LOGI(TAG, "main UI readiness confirmed");
    return ESP_OK;
}

void app_main(void)
{
    ESP_LOGI(TAG, "YZ INTERNET RÁDIO display application start");
    ESP_LOGI(TAG, "ESP-IDF %s, LVGL 9, ILI9341", esp_get_idf_version());
    ESP_LOGI(
        TAG,
        "heap before UI: internal=%u bytes psram=%u bytes",
        (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
        (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));

    ESP_ERROR_CHECK(display_platform_init(&s_display));
    ESP_ERROR_CHECK(display_platform_set_landscape(&s_display));

    /*
     * The splash is drawn by the validated esp_lcd path. Its five-second
     * deadline runs in a separate task, allowing the application to return
     * immediately instead of blocking startup with a delay(5000)-style wait.
     */
    ESP_ERROR_CHECK(
        boot_splash_start(
            &s_splash,
            &s_display,
            transition_to_main_ui,
            &s_display));
}
