#include "encoder_test_ui.h"

#include "esp_check.h"
#include "esp_log.h"
#include "esp_lvgl_port.h"
#include "lvgl.h"

#include <inttypes.h>
#include <stdbool.h>
#include <stdio.h>

extern const lv_font_t yz_font_liberation_sans_regular_16;
extern const lv_font_t yz_font_liberation_sans_bold_20;
extern const lv_font_t yz_font_liberation_sans_bold_italic_18;
extern const lv_font_t yz_font_dejavu_sans_bold_14;

static const char *TAG = "encoder_test_ui";

static lv_display_t *s_display;
static lv_obj_t *s_counter;
static lv_obj_t *s_last_event;
static lv_obj_t *s_button_state;
static lv_obj_t *s_direction_left;
static lv_obj_t *s_direction_right;
static int32_t s_count;

static void set_label_style(
    lv_obj_t *label,
    const lv_font_t *font,
    lv_color_t color)
{
    lv_obj_set_style_text_font(label, font, LV_PART_MAIN);
    lv_obj_set_style_text_color(label, color, LV_PART_MAIN);
    lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
}

static void set_direction_colors(bool clockwise)
{
    lv_obj_set_style_text_color(
        s_direction_left,
        clockwise ? lv_color_hex(0x608099) : lv_color_hex(0xFFB000),
        LV_PART_MAIN);
    lv_obj_set_style_text_color(
        s_direction_right,
        clockwise ? lv_color_hex(0x00F0A0) : lv_color_hex(0x608099),
        LV_PART_MAIN);
}

static void refresh_counter(void)
{
    char text[24];
    snprintf(text, sizeof(text), "%" PRId32, s_count);
    lv_label_set_text(s_counter, text);
}

static esp_err_t create_screen(void)
{
    lv_obj_t *screen = lv_screen_active();
    lv_obj_set_style_bg_color(screen, lv_color_hex(0x04101D), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, LV_PART_MAIN);

    lv_obj_t *header = lv_label_create(screen);
    lv_label_set_text(header, "YZ INTERNET RÁDIO - ENCODER TEST");
    set_label_style(header, &yz_font_dejavu_sans_bold_14, lv_color_hex(0x00D9FF));
    lv_obj_align(header, LV_ALIGN_TOP_MID, 0, 6);

    lv_obj_t *rule = lv_obj_create(screen);
    lv_obj_remove_style_all(rule);
    lv_obj_set_size(rule, 304, 1);
    lv_obj_set_style_bg_color(rule, lv_color_hex(0x27729A), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(rule, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_align(rule, LV_ALIGN_TOP_MID, 0, 28);

    lv_obj_t *counter_title = lv_label_create(screen);
    lv_label_set_text(counter_title, "CONTADOR DE ROTAÇÃO");
    set_label_style(
        counter_title,
        &yz_font_liberation_sans_regular_16,
        lv_color_hex(0x9CBBD0));
    lv_obj_align(counter_title, LV_ALIGN_TOP_MID, 0, 37);

    s_counter = lv_label_create(screen);
    set_label_style(s_counter, &yz_font_liberation_sans_bold_20, lv_color_hex(0xF4F8FC));
    lv_obj_align(s_counter, LV_ALIGN_TOP_MID, 0, 59);
    refresh_counter();

    s_direction_left = lv_label_create(screen);
    lv_label_set_text(s_direction_left, "ESQUERDA <");
    set_label_style(s_direction_left, &yz_font_liberation_sans_bold_20, lv_color_hex(0x608099));
    lv_obj_align(s_direction_left, LV_ALIGN_LEFT_MID, 12, 8);

    s_direction_right = lv_label_create(screen);
    lv_label_set_text(s_direction_right, "DIREITA >");
    set_label_style(s_direction_right, &yz_font_liberation_sans_bold_20, lv_color_hex(0x608099));
    lv_obj_align(s_direction_right, LV_ALIGN_RIGHT_MID, -12, 8);

    s_last_event = lv_label_create(screen);
    lv_label_set_text(s_last_event, "AGUARDANDO ROTAÇÃO");
    set_label_style(s_last_event, &yz_font_liberation_sans_bold_italic_18, lv_color_hex(0x00D9FF));
    lv_obj_align(s_last_event, LV_ALIGN_CENTER, 0, 43);

    s_button_state = lv_label_create(screen);
    lv_label_set_text(s_button_state, "BOTÃO: AGUARDANDO");
    set_label_style(s_button_state, &yz_font_liberation_sans_regular_16, lv_color_hex(0xF4F8FC));
    lv_obj_align(s_button_state, LV_ALIGN_BOTTOM_MID, 0, -29);

    lv_obj_t *pins = lv_label_create(screen);
    lv_label_set_text(pins, "CLK GPIO 4 | DT GPIO 5 | SW GPIO 6");
    set_label_style(pins, &yz_font_dejavu_sans_bold_14, lv_color_hex(0x9CBBD0));
    lv_obj_align(pins, LV_ALIGN_BOTTOM_MID, 0, -5);

    return ESP_OK;
}

esp_err_t encoder_test_ui_start(display_platform_t *display)
{
    ESP_RETURN_ON_FALSE(
        display != NULL && display->io != NULL && display->panel != NULL,
        ESP_ERR_INVALID_ARG,
        TAG,
        "invalid display handle");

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
        ESP_LOGE(TAG, "LVGL display registration failed");
        return ESP_ERR_NO_MEM;
    }

    if (!lvgl_port_lock(1000)) {
        return ESP_ERR_TIMEOUT;
    }
    esp_err_t err = create_screen();
    lvgl_port_unlock();
    return err;
}

void encoder_test_ui_handle_event(const encoder_event_t *event)
{
    if (event == NULL || s_display == NULL || !lvgl_port_lock(100)) {
        return;
    }

    switch (event->type) {
    case ENCODER_EVENT_ROTATE_CW:
        ++s_count;
        refresh_counter();
        set_direction_colors(true);
        lv_label_set_text(s_last_event, "ROTAÇÃO DIREITA");
        break;
    case ENCODER_EVENT_ROTATE_CCW:
        --s_count;
        refresh_counter();
        set_direction_colors(false);
        lv_label_set_text(s_last_event, "ROTAÇÃO ESQUERDA");
        break;
    case ENCODER_EVENT_BUTTON_PRESSED:
        lv_label_set_text(s_button_state, "BOTÃO: PRESSIONADO");
        lv_obj_set_style_text_color(s_button_state, lv_color_hex(0xFFB000), LV_PART_MAIN);
        break;
    case ENCODER_EVENT_BUTTON_RELEASED:
        lv_label_set_text(s_button_state, "BOTÃO: AGUARDANDO");
        lv_obj_set_style_text_color(s_button_state, lv_color_hex(0xF4F8FC), LV_PART_MAIN);
        break;
    case ENCODER_EVENT_BUTTON_CLICK:
        s_count = 0;
        refresh_counter();
        lv_label_set_text(s_last_event, "CONTADOR ZERADO");
        break;
    default:
        break;
    }

    lvgl_port_unlock();
}
