#pragma once

#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#define DISPLAY_PHYSICAL_WIDTH       240
#define DISPLAY_PHYSICAL_HEIGHT      320
#define DISPLAY_WIDTH                320
#define DISPLAY_HEIGHT               240
#define DISPLAY_PIXEL_CLOCK_HZ       (10 * 1000 * 1000)
#define DISPLAY_DRAW_BUFFER_LINES    24

#define DISPLAY_PIN_SCLK             12
#define DISPLAY_PIN_MOSI             11
#define DISPLAY_PIN_CS               10
#define DISPLAY_PIN_DC               9
#define DISPLAY_PIN_RST              8

typedef struct {
    esp_lcd_panel_io_handle_t io;
    esp_lcd_panel_handle_t panel;
    SemaphoreHandle_t color_trans_done;
} display_platform_t;

esp_err_t display_platform_init(display_platform_t *display);
esp_err_t display_platform_set_landscape(display_platform_t *display);
esp_err_t display_platform_draw_rgb565(
    display_platform_t *display,
    const uint8_t *asset_start,
    const uint8_t *asset_end,
    const char *asset_name,
    int width,
    int height);
