#include <stdint.h>
#include <stdbool.h>
#include <string.h>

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
#define TEXT_DURATION_MS        3000
#define FONT_WIDTH              5
#define FONT_HEIGHT             7
#define TEXT_SCALE              3
#define LCD_MAX_DIMENSION       ((LCD_H_RES > LCD_V_RES) ? LCD_H_RES : LCD_V_RES)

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

static const uint8_t FONT_5X7[26][FONT_HEIGHT] = {
    {0x0E, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11}, // A
    {0x1E, 0x11, 0x11, 0x1E, 0x11, 0x11, 0x1E}, // B
    {0x0F, 0x10, 0x10, 0x10, 0x10, 0x10, 0x0F}, // C
    {0x1E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x1E}, // D
    {0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x1F}, // E
    {0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x10}, // F
    {0x0F, 0x10, 0x10, 0x17, 0x11, 0x11, 0x0F}, // G
    {0x11, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11}, // H
    {0x1F, 0x04, 0x04, 0x04, 0x04, 0x04, 0x1F}, // I
    {0x01, 0x01, 0x01, 0x01, 0x11, 0x11, 0x0E}, // J
    {0x11, 0x12, 0x14, 0x18, 0x14, 0x12, 0x11}, // K
    {0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x1F}, // L
    {0x11, 0x1B, 0x15, 0x15, 0x11, 0x11, 0x11}, // M
    {0x11, 0x19, 0x15, 0x13, 0x11, 0x11, 0x11}, // N
    {0x0E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E}, // O
    {0x1E, 0x11, 0x11, 0x1E, 0x10, 0x10, 0x10}, // P
    {0x0E, 0x11, 0x11, 0x11, 0x15, 0x12, 0x0D}, // Q
    {0x1E, 0x11, 0x11, 0x1E, 0x14, 0x12, 0x11}, // R
    {0x0F, 0x10, 0x10, 0x0E, 0x01, 0x01, 0x1E}, // S
    {0x1F, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04}, // T
    {0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E}, // U
    {0x11, 0x11, 0x11, 0x11, 0x11, 0x0A, 0x04}, // V
    {0x11, 0x11, 0x11, 0x15, 0x15, 0x1B, 0x11}, // W
    {0x11, 0x11, 0x0A, 0x04, 0x0A, 0x11, 0x11}, // X
    {0x11, 0x11, 0x0A, 0x04, 0x04, 0x04, 0x04}, // Y
    {0x1F, 0x01, 0x02, 0x04, 0x08, 0x10, 0x1F}, // Z
};

static esp_err_t draw_solid_color(
    esp_lcd_panel_handle_t panel,
    int width,
    int height,
    uint16_t color)
{
    uint16_t *line = heap_caps_malloc(width * sizeof(uint16_t), MALLOC_CAP_DMA);
    ESP_RETURN_ON_FALSE(line != NULL, ESP_ERR_NO_MEM, TAG, "color line allocation failed");

    for (int x = 0; x < width; ++x) {
        // ILI9341 expects each RGB565 pixel most-significant byte first.
        line[x] = SPI_SWAP_DATA_TX(color, 16);
    }

    esp_err_t err = ESP_OK;
    for (int y = 0; y < height; ++y) {
        err = esp_lcd_panel_draw_bitmap(panel, 0, y, width, y + 1, line);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "draw row %d failed: %s", y, esp_err_to_name(err));
            break;
        }
    }

    heap_caps_free(line);
    return err;
}

static const uint8_t *glyph_for_char(char character)
{
    if (character >= 'A' && character <= 'Z') {
        return FONT_5X7[character - 'A'];
    }
    return NULL;
}

static esp_err_t draw_text(
    esp_lcd_panel_handle_t panel,
    int width,
    int height,
    int x,
    int y,
    const char *text,
    uint16_t foreground,
    uint16_t background)
{
    const size_t text_length = strlen(text);
    const int text_width = (int)text_length * (FONT_WIDTH + 1) * TEXT_SCALE;
    const int text_height = FONT_HEIGHT * TEXT_SCALE;

    ESP_RETURN_ON_FALSE(x >= 0 && y >= 0, ESP_ERR_INVALID_ARG, TAG, "text origin is negative");
    ESP_RETURN_ON_FALSE(
        x + text_width <= width && y + text_height <= height,
        ESP_ERR_INVALID_ARG,
        TAG,
        "text does not fit logical area");

    uint16_t *line = heap_caps_malloc(text_width * sizeof(uint16_t), MALLOC_CAP_DMA);
    ESP_RETURN_ON_FALSE(line != NULL, ESP_ERR_NO_MEM, TAG, "text line allocation failed");

    esp_err_t err = ESP_OK;
    for (int row = 0; row < text_height; ++row) {
        const int glyph_row = row / TEXT_SCALE;
        for (size_t character_index = 0; character_index < text_length; ++character_index) {
            const uint8_t *glyph = glyph_for_char(text[character_index]);
            for (int glyph_column = 0; glyph_column < FONT_WIDTH + 1; ++glyph_column) {
                const bool is_pixel =
                    glyph != NULL &&
                    glyph_column < FONT_WIDTH &&
                    (glyph[glyph_row] & (1 << (FONT_WIDTH - 1 - glyph_column))) != 0;
                const uint16_t pixel = is_pixel ? foreground : background;
                for (int scale_column = 0; scale_column < TEXT_SCALE; ++scale_column) {
                    const int column =
                        ((int)character_index * (FONT_WIDTH + 1) + glyph_column) *
                            TEXT_SCALE +
                        scale_column;
                    line[column] = SPI_SWAP_DATA_TX(pixel, 16);
                }
            }
        }

        err = esp_lcd_panel_draw_bitmap(panel, x, y + row, x + text_width, y + row + 1, line);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "draw text row %d failed: %s", row, esp_err_to_name(err));
            break;
        }
    }

    heap_caps_free(line);
    return err;
}

static esp_err_t set_orientation(
    esp_lcd_panel_handle_t panel,
    bool landscape,
    int *width,
    int *height)
{
    ESP_RETURN_ON_ERROR(
        esp_lcd_panel_swap_xy(panel, landscape),
        TAG,
        "failed to set panel axis swap");
    ESP_RETURN_ON_ERROR(
        esp_lcd_panel_mirror(panel, false, !landscape),
        TAG,
        "failed to set panel mirror");

    *width = landscape ? LCD_V_RES : LCD_H_RES;
    *height = landscape ? LCD_H_RES : LCD_V_RES;
    ESP_LOGI(
        TAG,
        "orientation=%s logical_area=%dx%d swap_xy=%s",
        landscape ? "landscape" : "portrait",
        *width,
        *height,
        landscape ? "true" : "false");
    ESP_LOGI(
        TAG,
        "orientation_transform mirror_x=%s mirror_y=%s",
        "false",
        landscape ? "false" : "true");
    return ESP_OK;
}

static esp_err_t show_orientation(
    esp_lcd_panel_handle_t panel,
    bool landscape)
{
    int width = 0;
    int height = 0;
    ESP_RETURN_ON_ERROR(
        set_orientation(panel, landscape, &width, &height),
        TAG,
        "orientation setup failed");

    for (size_t i = 0; i < sizeof(PATTERNS) / sizeof(PATTERNS[0]); ++i) {
        ESP_LOGI(
            TAG,
            "orientation=%s pattern=%s color=0x%04X area=%dx%d",
            landscape ? "landscape" : "portrait",
            PATTERNS[i].name,
            PATTERNS[i].color,
            width,
            height);
        ESP_RETURN_ON_ERROR(
            draw_solid_color(panel, width, height, PATTERNS[i].color),
            TAG,
            "orientation color draw failed");
        vTaskDelay(pdMS_TO_TICKS(PATTERN_DURATION_MS));
    }

    const char *label = landscape ? "LANDSCAPE" : "PORTRAIT";
    ESP_LOGI(
        TAG,
        "text=%s origin=(%d,%d) scale=%d font=%dx%d",
        label,
        10,
        10,
        TEXT_SCALE,
        FONT_WIDTH,
        FONT_HEIGHT);
    ESP_RETURN_ON_ERROR(
        draw_solid_color(panel, width, height, 0x0000),
        TAG,
        "text background draw failed");
    ESP_RETURN_ON_ERROR(
        draw_text(panel, width, height, 10, 10, label, 0xFFFF, 0x0000),
        TAG,
        "text draw failed");
    vTaskDelay(pdMS_TO_TICKS(TEXT_DURATION_MS));
    return ESP_OK;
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
        .max_transfer_sz = LCD_MAX_DIMENSION * sizeof(uint16_t),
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
    ESP_LOGI(TAG, "ILI9341 initialized; starting orientation and text validation");

    while (true) {
        ESP_ERROR_CHECK(show_orientation(panel, false));
        ESP_ERROR_CHECK(show_orientation(panel, true));
    }
}
