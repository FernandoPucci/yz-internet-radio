#include "board_config.h"
#include "display_platform.h"
#include "encoder_driver.h"
#include "encoder_test_ui.h"

#include "esp_idf_version.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"

#include <stdbool.h>

static const char *TAG = "encoder_app";
static display_platform_t s_display;
static encoder_driver_t s_encoder;

void app_main(void)
{
    ESP_LOGI(TAG, "YZ INTERNET RÁDIO encoder test start");
    ESP_LOGI(TAG, "ESP-IDF %s, ILI9341, LVGL 9", esp_get_idf_version());

    ESP_ERROR_CHECK(display_platform_init(&s_display));
    ESP_ERROR_CHECK(display_platform_set_landscape(&s_display));
    ESP_ERROR_CHECK(encoder_test_ui_start(&s_display));

    encoder_driver_config_t encoder_config;
    encoder_driver_config_default(&encoder_config);
    encoder_config.clk_gpio = YZ_BOARD_ENCODER1_CLK_GPIO;
    encoder_config.dt_gpio = YZ_BOARD_ENCODER1_DT_GPIO;
    encoder_config.sw_gpio = YZ_BOARD_ENCODER1_SW_GPIO;
    /*
     * Bench validation showed that the module's electrical positive
     * quadrature sequence is physically counter-clockwise. Keep the
     * correction in the driver configuration, not in the UI.
     */
    encoder_config.invert_direction = true;
    ESP_ERROR_CHECK(encoder_driver_init(&s_encoder, &encoder_config));
    ESP_ERROR_CHECK(encoder_driver_start(&s_encoder));

    ESP_LOGI(TAG, "encoder test UI and driver ready");

    while (true) {
        encoder_event_t event;
        if (encoder_driver_get_event(&s_encoder, &event, portMAX_DELAY) == ESP_OK) {
            encoder_test_ui_handle_event(&event);
        }
    }
}
