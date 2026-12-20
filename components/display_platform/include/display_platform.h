#pragma once

#include "board_config.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_err.h"
#include "lvgl.h"

#define DISPLAY_PHYSICAL_WIDTH       240
#define DISPLAY_PHYSICAL_HEIGHT      320
#define DISPLAY_WIDTH                320
#define DISPLAY_HEIGHT               240
#define DISPLAY_PIXEL_CLOCK_HZ       (10 * 1000 * 1000)
#define DISPLAY_DRAW_BUFFER_LINES    24

#define DISPLAY_PIN_SCLK             YZ_BOARD_TFT_SCLK_GPIO
#define DISPLAY_PIN_MOSI             YZ_BOARD_TFT_MOSI_GPIO
#define DISPLAY_PIN_CS               YZ_BOARD_TFT_CS_GPIO
#define DISPLAY_PIN_DC               YZ_BOARD_TFT_DC_GPIO
#define DISPLAY_PIN_RST              YZ_BOARD_TFT_RST_GPIO

typedef struct {
    esp_lcd_panel_io_handle_t io;
    esp_lcd_panel_handle_t panel;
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

/**
 * Draw UTF-8 text over an embedded RGB565 background without using LVGL
 * objects or the LVGL display port.
 */
esp_err_t display_platform_draw_rgb565_text_overlay(
    display_platform_t *display,
    const uint8_t *background_start,
    const uint8_t *background_end,
    int width,
    int height,
    const char *text,
    const lv_font_t *font,
    int bottom_margin,
    uint16_t text_color,
    uint16_t shadow_color);
