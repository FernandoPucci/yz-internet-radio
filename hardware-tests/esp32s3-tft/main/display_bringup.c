#include <stdint.h>

#include "driver/spi_master.h"
#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_idf_version.h"
#include "esp_lcd_ili9341.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#define LCD_HOST                SPI2_HOST
#define LCD_H_RES               240
#define LCD_V_RES               320
#define LCD_PIXEL_CLOCK_HZ      (10 * 1000 * 1000)
#define LCD_CMD_BITS            8
#define LCD_PARAM_BITS          8

#define LCD_PIN_SCLK            12
#define LCD_PIN_MOSI            11
#define LCD_PIN_CS              10
#define LCD_PIN_DC              9
#define LCD_PIN_RST             8

#define PATTERN_DURATION_MS     3000

static const char *TAG = "display_bringup";

typedef struct {
    const char *name;
    uint16_t color;
} color_pattern_t;

static const color_pattern_t PATTERNS[] = {
    {"red", 0xF800},
    {"green", 0x07E0},
    {"blue", 0x001F},
    {"white", 0xFFFF},
    {"black", 0x0000},
};

static esp_err_t draw_solid_color(esp_lcd_panel_handle_t panel, uint16_t color)
{
    uint16_t *line = heap_caps_malloc(LCD_H_RES * sizeof(uint16_t), MALLOC_CAP_DMA);
    ESP_RETURN_ON_FALSE(line != NULL, ESP_ERR_NO_MEM, TAG, "color line allocation failed");

    for (int x = 0; x < LCD_H_RES; ++x) {
        // ILI9341 expects each RGB565 pixel most-significant byte first.
        line[x] = SPI_SWAP_DATA_TX(color, 16);
    }

    esp_err_t err = ESP_OK;
    for (int y = 0; y < LCD_V_RES; ++y) {
        err = esp_lcd_panel_draw_bitmap(panel, 0, y, LCD_H_RES, y + 1, line);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "draw row %d failed: %s", y, esp_err_to_name(err));
            break;
        }
    }

    heap_caps_free(line);
    return err;
}

static esp_err_t init_panel(esp_lcd_panel_handle_t *panel_out)
{
    ESP_LOGI(TAG, "initializing SPI host=%d", LCD_HOST);

    const spi_bus_config_t bus_config = {
        .sclk_io_num = LCD_PIN_SCLK,
        .mosi_io_num = LCD_PIN_MOSI,
        .miso_io_num = -1,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = LCD_H_RES * sizeof(uint16_t),
    };
    ESP_RETURN_ON_ERROR(
        spi_bus_initialize(LCD_HOST, &bus_config, SPI_DMA_CH_AUTO),
        TAG,
        "SPI bus initialization failed");

    const esp_lcd_panel_io_spi_config_t io_config = {
        .dc_gpio_num = LCD_PIN_DC,
        .cs_gpio_num = LCD_PIN_CS,
        .pclk_hz = LCD_PIXEL_CLOCK_HZ,
        .lcd_cmd_bits = LCD_CMD_BITS,
        .lcd_param_bits = LCD_PARAM_BITS,
        .spi_mode = 0,
        .trans_queue_depth = 10,
    };

    esp_lcd_panel_io_handle_t io = NULL;
    ESP_RETURN_ON_ERROR(
        esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)LCD_HOST, &io_config, &io),
        TAG,
        "LCD SPI IO initialization failed");

    const esp_lcd_panel_dev_config_t panel_config = {
        .reset_gpio_num = LCD_PIN_RST,
        .rgb_endian = LCD_RGB_ENDIAN_BGR,
        .bits_per_pixel = 16,
    };

    esp_lcd_panel_handle_t panel = NULL;
    ESP_RETURN_ON_ERROR(
        esp_lcd_new_panel_ili9341(io, &panel_config, &panel),
        TAG,
        "ILI9341 panel creation failed");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_reset(panel), TAG, "LCD reset failed");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_init(panel), TAG, "ILI9341 initialization failed");
    ESP_RETURN_ON_ERROR(
        esp_lcd_panel_disp_on_off(panel, true),
        TAG,
        "LCD display enable failed");

    *panel_out = panel;
    return ESP_OK;
}

void app_main(void)
{
    ESP_LOGI(TAG, "TFT bring-up start");
    ESP_LOGI(TAG, "ESP-IDF %s, controller ILI9341", esp_get_idf_version());
    ESP_LOGI(
        TAG,
        "resolution=%dx%d bpp=16 spi_clock=%dHz host=%d",
        LCD_H_RES,
        LCD_V_RES,
        LCD_PIXEL_CLOCK_HZ,
        LCD_HOST);
    ESP_LOGI(
        TAG,
        "pins: SCLK=%d MOSI=%d CS=%d DC=%d RST=%d MISO=not_connected",
        LCD_PIN_SCLK,
        LCD_PIN_MOSI,
        LCD_PIN_CS,
        LCD_PIN_DC,
        LCD_PIN_RST);

    esp_lcd_panel_handle_t panel = NULL;
    ESP_ERROR_CHECK(init_panel(&panel));
    ESP_LOGI(TAG, "ILI9341 initialized");

    while (true) {
        for (size_t i = 0; i < sizeof(PATTERNS) / sizeof(PATTERNS[0]); ++i) {
            ESP_LOGI(TAG, "pattern=%s color=0x%04X", PATTERNS[i].name, PATTERNS[i].color);
            ESP_ERROR_CHECK(draw_solid_color(panel, PATTERNS[i].color));
            vTaskDelay(pdMS_TO_TICKS(PATTERN_DURATION_MS));
        }
    }
}
