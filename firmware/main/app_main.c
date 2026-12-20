#include <inttypes.h>

#include "esp_chip_info.h"
#include "esp_idf_version.h"
#include "esp_log.h"
#include "esp_system.h"

static const char *TAG = "yz_firmware";

void app_main(void)
{
    esp_chip_info_t chip_info;
    esp_chip_info(&chip_info);

    ESP_LOGI(TAG, "YZ INTERNET RÁDIO integrated firmware boot");
    ESP_LOGI(TAG, "ESP-IDF %s, target=%s", esp_get_idf_version(), CONFIG_IDF_TARGET);
    ESP_LOGI(
        TAG,
        "chip revision=%d cores=%d features=0x%" PRIx32,
        chip_info.revision,
        chip_info.cores,
        chip_info.features);
}

