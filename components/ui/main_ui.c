#include "main_ui.h"

#include "esp_lvgl_port.h"
#include "esp_check.h"
#include "esp_log.h"
#include "freertos/task.h"
#include "lvgl.h"

#include <inttypes.h>
#include <stdio.h>

static const char *TAG = "main_ui";
static lv_display_t *s_display;
static lv_obj_t *s_diagnostic_data;
static main_ui_diagnostic_provider_t s_diagnostic_provider;
static void *s_diagnostic_provider_context;

extern const lv_font_t yz_font_liberation_sans_regular_16;
extern const lv_font_t yz_font_liberation_sans_bold_20;
extern const lv_font_t yz_font_liberation_sans_bold_italic_18;
extern const lv_font_t yz_font_dejavu_sans_bold_14;

static void set_label_style(
    lv_obj_t *label,
    const lv_font_t *font,
    lv_color_t color)
{
    lv_obj_set_style_text_font(label, font, LV_PART_MAIN);
    lv_obj_set_style_text_color(label, color, LV_PART_MAIN);
    lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
}

static const char *last_event_name(ui_last_input_event_t event)
{
    switch (event) {
    case UI_LAST_INPUT_EVENT_ROTATE_CW:
        return "rotação direita";
    case UI_LAST_INPUT_EVENT_ROTATE_CCW:
        return "rotação esquerda";
    case UI_LAST_INPUT_EVENT_BUTTON_PRESSED:
        return "botão pressionado";
    case UI_LAST_INPUT_EVENT_BUTTON_RELEASED:
        return "botão liberado";
    case UI_LAST_INPUT_EVENT_BUTTON_CLICK:
        return "clique";
    case UI_LAST_INPUT_EVENT_NONE:
    default:
        return "aguardando entrada";
    }
}

static void update_diagnostic_data(const ui_diagnostic_state_t *state)
{
    char text[192];
    snprintf(
        text,
        sizeof(text),
        "Wi-Fi: não configurado\n"
        "Reprodução: parada\n"
        "Entrada: %s\n"
        "CW:%" PRIu32 " CCW:%" PRIu32 " clique:%" PRIu32 " ovf:%" PRIu32,
        last_event_name(state->last_event),
        state->rotate_cw_count,
        state->rotate_ccw_count,
        state->button_click_count,
        state->central_queue_overflow_count);
    lv_label_set_text(s_diagnostic_data, text);
}

static esp_err_t create_main_screen(void)
{
    lv_obj_t *screen = lv_screen_active();
    lv_obj_set_style_bg_color(screen, lv_color_hex(0x04101D), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, LV_PART_MAIN);

    lv_obj_t *header = lv_label_create(screen);
    lv_label_set_text(header, "YZ INTERNET RÁDIO");
    set_label_style(header, &yz_font_dejavu_sans_bold_14, lv_color_hex(0x00D9FF));
    lv_obj_align(header, LV_ALIGN_TOP_MID, 0, 8);

    lv_obj_t *header_rule = lv_obj_create(screen);
    lv_obj_remove_style_all(header_rule);
    lv_obj_set_size(header_rule, 304, 1);
    lv_obj_set_style_bg_color(header_rule, lv_color_hex(0x27729A), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(header_rule, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_align(header_rule, LV_ALIGN_TOP_MID, 0, 31);

    lv_obj_t *card = lv_obj_create(screen);
    lv_obj_set_size(card, 304, 140);
    lv_obj_set_style_bg_color(card, lv_color_hex(0x0B2436), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_width(card, 1, LV_PART_MAIN);
    lv_obj_set_style_border_color(card, lv_color_hex(0x27729A), LV_PART_MAIN);
    lv_obj_set_style_radius(card, 8, LV_PART_MAIN);
    lv_obj_set_style_pad_all(card, 8, LV_PART_MAIN);
    lv_obj_align(card, LV_ALIGN_CENTER, 0, -10);

    lv_obj_t *section_title = lv_label_create(card);
    lv_label_set_text(section_title, "INFORMAÇÕES DO RÁDIO");
    set_label_style(
        section_title,
        &yz_font_liberation_sans_regular_16,
        lv_color_hex(0x9CBBD0));
    lv_obj_align(section_title, LV_ALIGN_TOP_MID, 0, 2);

    lv_obj_t *station = lv_label_create(card);
    lv_label_set_text(station, "Nenhuma emissora selecionada");
    set_label_style(station, &yz_font_liberation_sans_bold_20, lv_color_hex(0xF4F8FC));
    lv_obj_align(station, LV_ALIGN_CENTER, 0, 3);

    lv_obj_t *state = lv_label_create(card);
    lv_label_set_text(state, "Aguardando configuração");
    set_label_style(
        state,
        &yz_font_liberation_sans_bold_italic_18,
        lv_color_hex(0x00D9FF));
    lv_obj_align(state, LV_ALIGN_BOTTOM_MID, 0, -20);

    lv_obj_t *status_panel = lv_obj_create(screen);
    lv_obj_set_size(status_panel, 304, 72);
    lv_obj_set_style_bg_color(status_panel, lv_color_hex(0x0B2436), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(status_panel, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_width(status_panel, 1, LV_PART_MAIN);
    lv_obj_set_style_border_color(status_panel, lv_color_hex(0x27729A), LV_PART_MAIN);
    lv_obj_set_style_radius(status_panel, 6, LV_PART_MAIN);
    lv_obj_set_style_pad_all(status_panel, 0, LV_PART_MAIN);
    lv_obj_align(status_panel, LV_ALIGN_BOTTOM_MID, 0, -2);

    lv_obj_t *status_data = lv_label_create(status_panel);
    lv_label_set_text(
        status_data,
        "Wi-Fi: não configurado\n"
        "Reprodução: parada\n"
        "Entrada: aguardando entrada\n"
        "CW:0 CCW:0 clique:0 ovf:0");
    lv_obj_set_width(status_data, 288);
    lv_obj_set_height(status_data, 70);
    set_label_style(
        status_data,
        &yz_font_dejavu_sans_bold_14,
        lv_color_hex(0xF4F8FC));
    lv_obj_set_style_text_line_space(status_data, 0, LV_PART_MAIN);
    lv_obj_align(status_data, LV_ALIGN_CENTER, 0, 0);
    s_diagnostic_data = status_data;

    return ESP_OK;
}

static void diagnostic_task(void *context)
{
    (void)context;

    while (true) {
        ui_diagnostic_state_t state;
        if (s_diagnostic_provider(
                &state,
                s_diagnostic_provider_context) == ESP_OK &&
            lvgl_port_lock(100)) {
            update_diagnostic_data(&state);
            lvgl_port_unlock();
        }
        vTaskDelay(pdMS_TO_TICKS(100));
    }
}

esp_err_t main_ui_start(void *context)
{
    return main_ui_start_with_provider(context, NULL, NULL);
}

esp_err_t main_ui_start_with_provider(
    void *context,
    main_ui_diagnostic_provider_t provider,
    void *provider_context)
{
    display_platform_t *display = (display_platform_t *)context;
    if (display == NULL || display->io == NULL || display->panel == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    const lvgl_port_cfg_t lvgl_config = ESP_LVGL_PORT_INIT_CONFIG();
    ESP_RETURN_ON_ERROR(
        lvgl_port_init(&lvgl_config),
        TAG,
        "LVGL port initialization failed");

    const lvgl_port_display_cfg_t display_config = {
        .io_handle = display->io,
        .panel_handle = display->panel,
        .buffer_size = DISPLAY_WIDTH * DISPLAY_DRAW_BUFFER_LINES,
        .double_buffer = true,
        .hres = DISPLAY_WIDTH,
        .vres = DISPLAY_HEIGHT,
        .monochrome = false,
        .rotation = {
            .swap_xy = true,
            .mirror_x = false,
            .mirror_y = false,
        },
        .color_format = LV_COLOR_FORMAT_RGB565,
        .flags = {
            .buff_dma = true,
            .buff_spiram = false,
            .sw_rotate = false,
            .swap_bytes = true,
            .full_refresh = false,
            .direct_mode = false,
        },
    };

    s_display = lvgl_port_add_disp(&display_config);
    if (s_display == NULL) {
        ESP_LOGE(TAG, "main UI display registration failed: no memory");
        return ESP_ERR_NO_MEM;
    }

    if (!lvgl_port_lock(1000)) {
        ESP_LOGE(TAG, "main UI object creation failed: LVGL lock timeout");
        return ESP_ERR_TIMEOUT;
    }
    esp_err_t err = create_main_screen();
    lvgl_port_unlock();
    if (err == ESP_OK) {
        s_diagnostic_provider = provider;
        s_diagnostic_provider_context = provider_context;
        if (provider != NULL &&
            xTaskCreate(
                diagnostic_task,
                "ui_diagnostic",
                3072,
                NULL,
                4,
                NULL) != pdPASS) {
            ESP_LOGE(TAG, "diagnostic UI task creation failed");
            return ESP_ERR_NO_MEM;
        }
        ESP_LOGI(
            TAG,
            "main UI ready: %dx%d, partial DMA buffers=%d lines, RGB565 swap_bytes=true",
            DISPLAY_WIDTH,
            DISPLAY_HEIGHT,
            DISPLAY_DRAW_BUFFER_LINES);
    }
    return err;
}
