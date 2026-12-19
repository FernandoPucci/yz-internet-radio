#include "display_platform.h"

#include <string.h>

#include "driver/spi_master.h"
#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_lcd_ili9341.h"
#include "esp_log.h"
#include "freertos/task.h"

#define DISPLAY_HOST SPI2_HOST

static const char *TAG = "display_platform";

static bool IRAM_ATTR on_color_trans_done(
    esp_lcd_panel_io_handle_t panel_io,
    esp_lcd_panel_io_event_data_t *event_data,
    void *user_ctx)
{
    (void)panel_io;
    (void)event_data;

    display_platform_t *display = (display_platform_t *)user_ctx;
    BaseType_t high_task_woken = pdFALSE;
    if (display != NULL && display->color_trans_done != NULL) {
        xSemaphoreGiveFromISR(display->color_trans_done, &high_task_woken);
    }
    return high_task_woken == pdTRUE;
}

esp_err_t display_platform_init(display_platform_t *display)
{
    ESP_RETURN_ON_FALSE(display != NULL, ESP_ERR_INVALID_ARG, TAG, "display is null");
    memset(display, 0, sizeof(*display));

    display->color_trans_done = xSemaphoreCreateBinary();
    ESP_RETURN_ON_FALSE(
        display->color_trans_done != NULL,
        ESP_ERR_NO_MEM,
        TAG,
        "color transfer semaphore allocation failed");

    const spi_bus_config_t bus_config = {
        .sclk_io_num = DISPLAY_PIN_SCLK,
        .mosi_io_num = DISPLAY_PIN_MOSI,
        .miso_io_num = -1,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz =
            DISPLAY_WIDTH * DISPLAY_DRAW_BUFFER_LINES * sizeof(uint16_t),
    };
    ESP_RETURN_ON_ERROR(
        spi_bus_initialize(DISPLAY_HOST, &bus_config, SPI_DMA_CH_AUTO),
        TAG,
        "SPI bus initialization failed");

    const esp_lcd_panel_io_spi_config_t io_config = {
        .dc_gpio_num = DISPLAY_PIN_DC,
        .cs_gpio_num = DISPLAY_PIN_CS,
        .pclk_hz = DISPLAY_PIXEL_CLOCK_HZ,
        .lcd_cmd_bits = 8,
        .lcd_param_bits = 8,
        .spi_mode = 0,
        .trans_queue_depth = 10,
        .on_color_trans_done = on_color_trans_done,
        .user_ctx = display,
    };
    ESP_RETURN_ON_ERROR(
        esp_lcd_new_panel_io_spi(
            (esp_lcd_spi_bus_handle_t)DISPLAY_HOST,
            &io_config,
            &display->io),
        TAG,
        "LCD SPI IO initialization failed");

    const esp_lcd_panel_dev_config_t panel_config = {
        .reset_gpio_num = DISPLAY_PIN_RST,
        .rgb_endian = LCD_RGB_ENDIAN_BGR,
        .bits_per_pixel = 16,
    };
    ESP_RETURN_ON_ERROR(
        esp_lcd_new_panel_ili9341(
            display->io,
            &panel_config,
            &display->panel),
        TAG,
        "ILI9341 panel creation failed");
    ESP_RETURN_ON_ERROR(
        esp_lcd_panel_reset(display->panel),
        TAG,
        "LCD reset failed");
    ESP_RETURN_ON_ERROR(
        esp_lcd_panel_init(display->panel),
        TAG,
        "ILI9341 initialization failed");
    ESP_RETURN_ON_ERROR(
        esp_lcd_panel_disp_on_off(display->panel, true),
        TAG,
        "LCD display enable failed");

    ESP_LOGI(
        TAG,
        "initialized ILI9341 %dx%d landscape=%dx%d SPI=%dHz BGR",
        DISPLAY_PHYSICAL_WIDTH,
        DISPLAY_PHYSICAL_HEIGHT,
        DISPLAY_WIDTH,
        DISPLAY_HEIGHT,
        DISPLAY_PIXEL_CLOCK_HZ);
    ESP_LOGI(
        TAG,
        "pins SCLK=%d MOSI=%d CS=%d DC=%d RST=%d MISO=not_connected",
        DISPLAY_PIN_SCLK,
        DISPLAY_PIN_MOSI,
        DISPLAY_PIN_CS,
        DISPLAY_PIN_DC,
        DISPLAY_PIN_RST);
    return ESP_OK;
}

esp_err_t display_platform_set_landscape(display_platform_t *display)
{
    ESP_RETURN_ON_FALSE(display != NULL, ESP_ERR_INVALID_ARG, TAG, "display is null");
    ESP_RETURN_ON_ERROR(
        esp_lcd_panel_swap_xy(display->panel, true),
        TAG,
        "failed to set landscape axis swap");
    ESP_RETURN_ON_ERROR(
        esp_lcd_panel_mirror(display->panel, false, false),
        TAG,
        "failed to set landscape mirror");
    return ESP_OK;
}

esp_err_t display_platform_draw_rgb565(
    display_platform_t *display,
    const uint8_t *asset_start,
    const uint8_t *asset_end,
    const char *asset_name,
    int width,
    int height)
{
    ESP_RETURN_ON_FALSE(display != NULL, ESP_ERR_INVALID_ARG, TAG, "display is null");
    ESP_RETURN_ON_FALSE(
        asset_start != NULL && asset_end != NULL && asset_end >= asset_start,
        ESP_ERR_INVALID_ARG,
        TAG,
        "invalid asset %s",
        asset_name != NULL ? asset_name : "(unnamed)");

    const size_t expected_size = (size_t)width * height * sizeof(uint16_t);
    const size_t asset_size = (size_t)(asset_end - asset_start);
    ESP_RETURN_ON_FALSE(
        asset_size == expected_size,
        ESP_ERR_INVALID_SIZE,
        TAG,
        "%s has %u bytes; expected %u",
        asset_name != NULL ? asset_name : "(unnamed)",
        (unsigned)asset_size,
        (unsigned)expected_size);

    uint16_t *line = heap_caps_malloc(width * sizeof(uint16_t), MALLOC_CAP_DMA);
    ESP_RETURN_ON_FALSE(
        line != NULL,
        ESP_ERR_NO_MEM,
        TAG,
        "%s DMA line allocation failed",
        asset_name != NULL ? asset_name : "(unnamed)");

    esp_err_t err = ESP_OK;
    for (int y = 0; y < height; ++y) {
        /*
         * Assets are generated as native little-endian RGB565. The ILI9341
         * path is MSB-first, so swap every pixel before submitting the DMA
         * transaction. LVGL uses its own equivalent swap_bytes flag later.
         */
        memcpy(
            line,
            asset_start + ((size_t)y * width * sizeof(uint16_t)),
            width * sizeof(uint16_t));
        for (int x = 0; x < width; ++x) {
            line[x] = SPI_SWAP_DATA_TX(line[x], 16);
        }

        err = esp_lcd_panel_draw_bitmap(display->panel, 0, y, width, y + 1, line);
        if (err != ESP_OK) {
            ESP_LOGE(
                TAG,
                "%s row=%d failed: %s",
                asset_name != NULL ? asset_name : "(unnamed)",
                y,
                esp_err_to_name(err));
            break;
        }
        if (xSemaphoreTake(display->color_trans_done, pdMS_TO_TICKS(1000)) != pdTRUE) {
            ESP_LOGE(
                TAG,
                "%s row=%d DMA completion timeout",
                asset_name != NULL ? asset_name : "(unnamed)",
                y);
            err = ESP_ERR_TIMEOUT;
            break;
        }
    }

    heap_caps_free(line);
    return err;
}
