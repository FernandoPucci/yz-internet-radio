#include "display_platform.h"

#include <string.h>

#include "driver/spi_master.h"
#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_lcd_ili9341.h"
#include "esp_log.h"

#define DISPLAY_HOST SPI2_HOST
#define DISPLAY_TEXT_MAX_UTF8_BYTES 128

static const char *TAG = "display_platform";

static bool utf8_next(
    const char **cursor,
    uint32_t *codepoint)
{
    const unsigned char *text = (const unsigned char *)*cursor;
    if (text == NULL || *text == '\0') {
        return false;
    }

    uint32_t value;
    size_t length;
    if (text[0] < 0x80) {
        value = text[0];
        length = 1;
    } else if ((text[0] & 0xE0) == 0xC0) {
        value = text[0] & 0x1F;
        length = 2;
    } else if ((text[0] & 0xF0) == 0xE0) {
        value = text[0] & 0x0F;
        length = 3;
    } else if ((text[0] & 0xF8) == 0xF0) {
        value = text[0] & 0x07;
        length = 4;
    } else {
        return false;
    }

    for (size_t index = 1; index < length; ++index) {
        if (text[index] == '\0' || (text[index] & 0xC0) != 0x80) {
            return false;
        }
        value = (value << 6) | (text[index] & 0x3F);
    }

    if ((length == 2 && value < 0x80) ||
        (length == 3 && value < 0x800) ||
        (length == 4 && value < 0x10000) ||
        value > 0x10FFFF ||
        (value >= 0xD800 && value <= 0xDFFF)) {
        return false;
    }

    *cursor += length;
    *codepoint = value;
    return true;
}

static uint8_t glyph_alpha(
    const uint8_t *bitmap,
    const lv_font_glyph_dsc_t *glyph,
    int x,
    int y)
{
    const uint8_t bits_per_pixel = (uint8_t)glyph->format;
    const uint32_t row_bits = (uint32_t)glyph->box_w * bits_per_pixel;
    const uint32_t stride_bits =
        glyph->stride != 0 ? (uint32_t)glyph->stride * 8 : row_bits;
    const uint32_t bit_index =
        (uint32_t)y * stride_bits + (uint32_t)x * bits_per_pixel;
    const uint8_t byte = bitmap[bit_index / 8];
    const uint8_t shift = (uint8_t)(8 - bits_per_pixel - (bit_index % 8));
    const uint8_t value = (byte >> shift) & ((1U << bits_per_pixel) - 1U);

    switch (bits_per_pixel) {
    case LV_FONT_GLYPH_FORMAT_A1:
        return value != 0 ? 0xFF : 0;
    case LV_FONT_GLYPH_FORMAT_A2:
        return (uint8_t)(value * 85U);
    case LV_FONT_GLYPH_FORMAT_A3:
        return (uint8_t)((value * 255U) / 7U);
    case LV_FONT_GLYPH_FORMAT_A4:
        return (uint8_t)(value * 17U);
    case LV_FONT_GLYPH_FORMAT_A8:
        return value;
    default:
        return 0;
    }
}

static uint16_t blend_rgb565(
    uint16_t background,
    uint16_t foreground,
    uint8_t alpha)
{
    if (alpha == 0) {
        return background;
    }
    if (alpha == 0xFF) {
        return foreground;
    }

    const uint32_t inverse = 255U - alpha;
    const uint32_t red =
        (((background >> 11) & 0x1F) * inverse +
         ((foreground >> 11) & 0x1F) * alpha + 127U) /
        255U;
    const uint32_t green =
        (((background >> 5) & 0x3F) * inverse +
         ((foreground >> 5) & 0x3F) * alpha + 127U) /
        255U;
    const uint32_t blue =
        ((background & 0x1F) * inverse +
         (foreground & 0x1F) * alpha + 127U) /
        255U;
    return (uint16_t)((red << 11) | (green << 5) | blue);
}

static esp_err_t draw_text_glyphs_on_line(
    uint16_t *line,
    int width,
    int line_y,
    int text_top,
    int text_x,
    const char *text,
    const lv_font_t *font,
    uint16_t text_color,
    uint16_t shadow_color)
{
    const char *cursor = text;
    int glyph_x = text_x;
    while (*cursor != '\0') {
        uint32_t codepoint;
        if (!utf8_next(&cursor, &codepoint)) {
            return ESP_ERR_INVALID_ARG;
        }

        const char *next_cursor = cursor;
        uint32_t next_codepoint = 0;
        if (*next_cursor != '\0' &&
            !utf8_next(&next_cursor, &next_codepoint)) {
            return ESP_ERR_INVALID_ARG;
        }

        lv_font_glyph_dsc_t glyph;
        if (!lv_font_get_glyph_dsc(
                font,
                &glyph,
                codepoint,
                next_codepoint)) {
            ESP_LOGE(TAG, "font has no glyph for U+%04X", (unsigned)codepoint);
            return ESP_ERR_NOT_FOUND;
        }

        if (glyph.box_w > 0 && glyph.box_h > 0) {
            glyph.req_raw_bitmap = 1;
            const void *bitmap =
                glyph.resolved_font->get_glyph_bitmap(&glyph, NULL);
            if (bitmap == NULL) {
                ESP_LOGE(TAG, "could not get glyph bitmap for U+%04X", (unsigned)codepoint);
                return ESP_ERR_INVALID_STATE;
            }

            const int glyph_origin_x = glyph_x + glyph.ofs_x;
            const int glyph_y =
                text_top +
                lv_font_get_line_height(font) -
                font->base_line -
                glyph.box_h -
                glyph.ofs_y;
            for (int glyph_y_offset = 0;
                 glyph_y_offset < glyph.box_h;
                 ++glyph_y_offset) {
                const int target_y = glyph_y + glyph_y_offset;
                if (target_y != line_y) {
                    continue;
                }

                for (int glyph_x_offset = 0;
                     glyph_x_offset < glyph.box_w;
                     ++glyph_x_offset) {
                    const uint8_t alpha = glyph_alpha(
                        (const uint8_t *)bitmap,
                        &glyph,
                        glyph_x_offset,
                        glyph_y_offset);
                    if (alpha == 0) {
                        continue;
                    }

                    const int target_x = glyph_origin_x + glyph_x_offset;
                    if (target_x >= 0 && target_x < width) {
                        if (target_x + 1 < width) {
                            line[target_x + 1] = blend_rgb565(
                                line[target_x + 1],
                                shadow_color,
                                alpha);
                        }
                        line[target_x] = blend_rgb565(
                            line[target_x],
                            text_color,
                            alpha);
                    }
                }
            }
            lv_font_glyph_release_draw_data(&glyph);
        }

        glyph_x += glyph.adv_w;
    }

    return ESP_OK;
}

esp_err_t display_platform_init(display_platform_t *display)
{
    ESP_RETURN_ON_FALSE(display != NULL, ESP_ERR_INVALID_ARG, TAG, "display is null");
    memset(display, 0, sizeof(*display));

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
        .flags = {
            /*
             * LVGL draw buffers may reside in PSRAM. Let the ESP32-S3
             * SPI DMA engine access external RAM directly instead of
             * allocating an internal bounce buffer.
             */
            .psram_dma_direct = true,
        },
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
         * path is MSB-first, so swap every pixel before submitting the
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

        /*
         * A polling command with lcd_cmd=-1 is used as a queue barrier. It
         * waits for the asynchronous color transaction to finish before the
         * line buffer is reused, without installing a callback that LVGL
         * would later have to overwrite.
         */
        err = esp_lcd_panel_io_tx_param(display->io, -1, NULL, 0);
        if (err != ESP_OK) {
            ESP_LOGE(
                TAG,
                "%s row=%d DMA completion barrier failed: %s",
                asset_name != NULL ? asset_name : "(unnamed)",
                y,
                esp_err_to_name(err));
            break;
        }
    }

    heap_caps_free(line);
    return err;
}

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
    uint16_t shadow_color)
{
    ESP_RETURN_ON_FALSE(display != NULL, ESP_ERR_INVALID_ARG, TAG, "display is null");
    ESP_RETURN_ON_FALSE(
        background_start != NULL &&
            background_end != NULL &&
            background_end >= background_start &&
            text != NULL &&
            font != NULL &&
            width > 0 &&
            height > 0 &&
            bottom_margin >= 0,
        ESP_ERR_INVALID_ARG,
        TAG,
        "invalid RGB565 text overlay arguments");
    ESP_RETURN_ON_FALSE(
        strlen(text) < DISPLAY_TEXT_MAX_UTF8_BYTES,
        ESP_ERR_INVALID_SIZE,
        TAG,
        "text overlay is too long");

    const size_t expected_size = (size_t)width * height * sizeof(uint16_t);
    const size_t asset_size = (size_t)(background_end - background_start);
    ESP_RETURN_ON_FALSE(
        asset_size == expected_size,
        ESP_ERR_INVALID_SIZE,
        TAG,
        "RGB565 text overlay background has %u bytes; expected %u",
        (unsigned)asset_size,
        (unsigned)expected_size);

    const char *cursor = text;
    int text_width = 0;
    while (*cursor != '\0') {
        uint32_t codepoint;
        if (!utf8_next(&cursor, &codepoint)) {
            return ESP_ERR_INVALID_ARG;
        }
        const char *next_cursor = cursor;
        uint32_t next_codepoint = 0;
        if (*next_cursor != '\0' &&
            !utf8_next(&next_cursor, &next_codepoint)) {
            return ESP_ERR_INVALID_ARG;
        }

        lv_font_glyph_dsc_t glyph;
        if (!lv_font_get_glyph_dsc(
                font,
                &glyph,
                codepoint,
                next_codepoint)) {
            ESP_LOGE(TAG, "font has no glyph for U+%04X", (unsigned)codepoint);
            return ESP_ERR_NOT_FOUND;
        }
        text_width += glyph.adv_w;
    }

    const int32_t text_top =
        height - bottom_margin - lv_font_get_line_height(font);
    ESP_RETURN_ON_FALSE(
        text_width > 0 &&
            text_width <= width &&
            text_top >= 0 &&
            text_top + lv_font_get_line_height(font) <= height,
        ESP_ERR_INVALID_SIZE,
        TAG,
        "text overlay does not fit: width=%d height=%d",
        (int)text_width,
        (int)lv_font_get_line_height(font));

    uint16_t *line = heap_caps_malloc(width * sizeof(uint16_t), MALLOC_CAP_DMA);
    ESP_RETURN_ON_FALSE(
        line != NULL,
        ESP_ERR_NO_MEM,
        TAG,
        "RGB565 text overlay line allocation failed");

    const int text_x = (width - text_width) / 2;
    esp_err_t err = ESP_OK;
    for (int y = text_top;
         y < text_top + lv_font_get_line_height(font);
         ++y) {
        memcpy(
            line,
            background_start + ((size_t)y * width * sizeof(uint16_t)),
            width * sizeof(uint16_t));
        err = draw_text_glyphs_on_line(
            line,
            width,
            y,
            text_top,
            text_x,
            text,
            font,
            text_color,
            shadow_color);
        if (err != ESP_OK) {
            break;
        }

        for (int x = 0; x < width; ++x) {
            line[x] = SPI_SWAP_DATA_TX(line[x], 16);
        }
        err = esp_lcd_panel_draw_bitmap(
            display->panel,
            0,
            y,
            width,
            y + 1,
            line);
        if (err != ESP_OK) {
            break;
        }
        err = esp_lcd_panel_io_tx_param(display->io, -1, NULL, 0);
        if (err != ESP_OK) {
            break;
        }
    }

    heap_caps_free(line);
    return err;
}
