#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_system.h"

static const char *TAG = "YZ_RADIO";

void app_main(void)
{
    ESP_LOGI(TAG, "================================");
    ESP_LOGI(TAG, "     YZ INTERNET RADIO");
    ESP_LOGI(TAG, "     Primeiro teste ESP32-S3");
    ESP_LOGI(TAG, "================================");

    int contador = 0;

    while (1) {
        ESP_LOGI(TAG, "Firmware funcionando! Contador: %d", contador++);
        vTaskDelay(pdMS_TO_TICKS(2000));
    }
}
