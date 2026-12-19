#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "driver/spi_master.h"
#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_idf_version.h"
#include "esp_lcd_ili9341.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#define LCD_HOST                SPI2_HOST
#define LCD_H_RES               240
#define LCD_V_RES               320
#define LCD_LANDSCAPE_WIDTH    LCD_V_RES
#define LCD_LANDSCAPE_HEIGHT   LCD_H_RES
#define LCD_PIXEL_CLOCK_HZ      (10 * 1000 * 1000)
#define LCD_CMD_BITS            8
#define LCD_PARAM_BITS         8

#define LCD_PIN_SCLK            12
#define LCD_PIN_MOSI            11
#define LCD_PIN_CS              10
#define LCD_PIN_DC              9
#define LCD_PIN_RST             8

#define SPLASH_DURATION_US      (5LL * 1000 * 1000)
#define GALLERY_DURATION_US     (5000LL * 1000)
#define DISPLAY_POLL_MS         10

static const char *TAG = "display_bringup";
static SemaphoreHandle_t s_color_trans_done;

extern const uint8_t _binary_boot_splash_rgb565_bin_start[]
    asm("_binary_boot_splash_rgb565_bin_start");
extern const uint8_t _binary_boot_splash_rgb565_bin_end[]
    asm("_binary_boot_splash_rgb565_bin_end");
extern const uint8_t _binary_font_gallery_bin_start[]
    asm("_binary_font_gallery_bin_start");
extern const uint8_t _binary_font_gallery_bin_end[]
    asm("_binary_font_gallery_bin_end");

typedef struct {
    const char *name;
    const uint8_t *start;
    const uint8_t *end;
} embedded_asset_t;

static const embedded_asset_t SPLASH_ASSET = {
    .name = "boot_splash_rgb565",
    .start = _binary_boot_splash_rgb565_bin_start,
    .end = _binary_boot_splash_rgb565_bin_end,
};

static const embedded_asset_t GALLERY_ASSET = {
    .name = "font_gallery",
    .start = _binary_font_gallery_bin_start,
    .end = _binary_font_gallery_bin_end,
};

static bool IRAM_ATTR on_color_trans_done(
    esp_lcd_panel_io_handle_t panel_io,
    esp_lcd_panel_io_event_data_t *event_data,
    void *user_ctx)
{
    (void)panel_io;
    (void)event_data;
    SemaphoreHandle_t done = (SemaphoreHandle_t)user_ctx;
    BaseType_t high_task_woken = pdFALSE;
    if (done != NULL) {
        xSemaphoreGiveFromISR(done, &high_task_woken);
    }
    return high_task_woken == pdTRUE;
}

static esp_err_t draw_embedded_rgb565(
    esp_lcd_panel_handle_t panel,
    const embedded_asset_t *asset,
    int width,
    int height)
{
    const size_t expected_size = (size_t)width * height * sizeof(uint16_t);
    const size_t asset_size = (size_t)(asset->end - asset->start);
    ESP_RETURN_ON_FALSE(
        asset_size == expected_size,
        ESP_ERR_INVALID_SIZE,
        TAG,
        "%s has %u bytes; expected %u",
        asset->name,
        (unsigned)asset_size,
        (unsigned)expected_size);

    uint16_t *line = heap_caps_malloc(width * sizeof(uint16_t), MALLOC_CAP_DMA);
    ESP_RETURN_ON_FALSE(
        line != NULL,
        ESP_ERR_NO_MEM,
        TAG,
        "%s DMA line allocation failed",
        asset->name);

    ESP_LOGI(
        TAG,
        "drawing asset=%s size=%dx%d bytes=%u",
        asset->name,
        width,
        height,
        (unsigned)asset_size);

    esp_err_t err = ESP_OK;
    for (int y = 0; y < height; ++y) {
        /*
         * The generator stores native little-endian RGB565 values. The
         * validated SPI path still performs the required MSB-first swap here.
         */
        memcpy(
            line,
            asset->start + ((size_t)y * width * sizeof(uint16_t)),
            width * sizeof(uint16_t));
        for (int x = 0; x < width; ++x) {
            line[x] = SPI_SWAP_DATA_TX(line[x], 16);
        }

        err = esp_lcd_panel_draw_bitmap(panel, 0, y, width, y + 1, line);
        if (err != ESP_OK) {
            ESP_LOGE(
                TAG,
                "asset=%s row=%d failed: %s",
                asset->name,
                y,
                esp_err_to_name(err));
            break;
        }
        if (xSemaphoreTake(s_color_trans_done, pdMS_TO_TICKS(1000)) != pdTRUE) {
            ESP_LOGE(TAG, "asset=%s row=%d DMA completion timeout", asset->name, y);
            err = ESP_ERR_TIMEOUT;
            break;
        }
    }

    heap_caps_free(line);
    return err;
}

static esp_err_t set_landscape(esp_lcd_panel_handle_t panel)
{
    ESP_RETURN_ON_ERROR(
        esp_lcd_panel_swap_xy(panel, true),
        TAG,
        "failed to set landscape axis swap");
    ESP_RETURN_ON_ERROR(
        esp_lcd_panel_mirror(panel, false, false),
        TAG,
        "failed to set landscape mirror");

    ESP_LOGI(
        TAG,
        "orientation=landscape logical_area=%dx%d swap_xy=true mirror_x=false mirror_y=false",
        LCD_LANDSCAPE_WIDTH,
        LCD_LANDSCAPE_HEIGHT);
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
        .max_transfer_sz = LCD_LANDSCAPE_WIDTH * sizeof(uint16_t),
    };
    ESP_RETURN_ON_ERROR(
        spi_bus_initialize(LCD_HOST, &bus_config, SPI_DMA_CH_AUTO),
        TAG,
        "SPI bus initialization failed");

    s_color_trans_done = xSemaphoreCreateBinary();
    ESP_RETURN_ON_FALSE(
        s_color_trans_done != NULL,
        ESP_ERR_NO_MEM,
        TAG,
        "color transfer semaphore allocation failed");

    const esp_lcd_panel_io_spi_config_t io_config = {
        .dc_gpio_num = LCD_PIN_DC,
        .cs_gpio_num = LCD_PIN_CS,
        .pclk_hz = LCD_PIXEL_CLOCK_HZ,
        .lcd_cmd_bits = LCD_CMD_BITS,
        .lcd_param_bits = LCD_PARAM_BITS,
        .spi_mode = 0,
        .trans_queue_depth = 10,
        .on_color_trans_done = on_color_trans_done,
        .user_ctx = s_color_trans_done,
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
    ESP_RETURN_ON_ERROR(
        esp_lcd_panel_init(panel),
        TAG,
        "ILI9341 initialization failed");
    ESP_RETURN_ON_ERROR(
        esp_lcd_panel_disp_on_off(panel, true),
        TAG,
        "LCD display enable failed");

    *panel_out = panel;
    return ESP_OK;
}

static esp_err_t run_splash(esp_lcd_panel_handle_t panel)
{
    ESP_LOGI(
        TAG,
        "splash_start asset=%s nominal_duration_ms=%lld",
        SPLASH_ASSET.name,
        SPLASH_DURATION_US / 1000);
    ESP_RETURN_ON_ERROR(
        draw_embedded_rgb565(
            panel,
            &SPLASH_ASSET,
            LCD_LANDSCAPE_WIDTH,
            LCD_LANDSCAPE_HEIGHT),
        TAG,
        "boot splash draw failed");

    /*
     * This is an elapsed-time state machine. The task yields in small
     * intervals instead of blocking for the complete splash duration.
     */
    const int64_t started_at = esp_timer_get_time();
    bool active = true;
    while (active) {
        const int64_t elapsed = esp_timer_get_time() - started_at;
        if (elapsed >= SPLASH_DURATION_US) {
            active = false;
        } else {
            vTaskDelay(pdMS_TO_TICKS(DISPLAY_POLL_MS));
        }
    }

    const int64_t elapsed = esp_timer_get_time() - started_at;
    ESP_LOGI(
        TAG,
        "splash_end elapsed_ms=%lld transition=font_gallery",
        elapsed / 1000);
    return ESP_OK;
}

static esp_err_t run_font_gallery(esp_lcd_panel_handle_t panel)
{
    ESP_LOGI(
        TAG,
        "font_gallery_start asset=%s duration_ms=%lld",
        GALLERY_ASSET.name,
        GALLERY_DURATION_US / 1000);
    ESP_RETURN_ON_ERROR(
        draw_embedded_rgb565(
            panel,
            &GALLERY_ASSET,
            LCD_LANDSCAPE_WIDTH,
            LCD_LANDSCAPE_HEIGHT),
        TAG,
        "font gallery draw failed");

    const int64_t started_at = esp_timer_get_time();
    while (esp_timer_get_time() - started_at < GALLERY_DURATION_US) {
        vTaskDelay(pdMS_TO_TICKS(DISPLAY_POLL_MS));
    }
    ESP_LOGI(
        TAG,
        "font_gallery_end elapsed_ms=%lld",
        (esp_timer_get_time() - started_at) / 1000);
    return ESP_OK;
}

void app_main(void)
{
    ESP_LOGI(TAG, "TFT boot splash validation start");
    ESP_LOGI(TAG, "ESP-IDF %s, controller ILI9341", esp_get_idf_version());
    ESP_LOGI(
        TAG,
        "resolution=%dx%d landscape=%dx%d bpp=16 spi_clock=%dHz host=%d",
        LCD_H_RES,
        LCD_V_RES,
        LCD_LANDSCAPE_WIDTH,
        LCD_LANDSCAPE_HEIGHT,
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
    ESP_LOGI(
        TAG,
        "assets: splash=%u bytes gallery=%u bytes",
        (unsigned)(SPLASH_ASSET.end - SPLASH_ASSET.start),
        (unsigned)(GALLERY_ASSET.end - GALLERY_ASSET.start));

    esp_lcd_panel_handle_t panel = NULL;
    ESP_ERROR_CHECK(init_panel(&panel));
    ESP_ERROR_CHECK(set_landscape(panel));
    ESP_ERROR_CHECK(run_splash(panel));

    while (true) {
        ESP_ERROR_CHECK(run_font_gallery(panel));
    }
}
