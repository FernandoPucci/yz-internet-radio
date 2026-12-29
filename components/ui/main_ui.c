#include "main_ui.h"

#include "esp_lvgl_port.h"
#include "esp_check.h"
#include "esp_log.h"
#include "esp_memory_utils.h"
#include "esp_timer.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "lvgl.h"

#include <ctype.h>
#include <inttypes.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

static const char *TAG = "main_ui";
#define MAIN_UI_DIAGNOSTIC_TASK_STACK_SIZE 6144U
#define MAIN_UI_DIAGNOSTIC_UPDATE_PERIOD_MS 100U
#define MAIN_UI_BITRATE_UPDATE_PERIOD_MS 500U
#define MAIN_UI_CLOCK_COLON_BLINK_PERIOD_MS 500U
#define MAIN_UI_SCREEN_FADE_DURATION_MS 600U

static lv_display_t *s_display;
static lv_obj_t *s_clock;
static lv_obj_t *s_clock_colon;
static lv_obj_t *s_clock_minutes;
static lv_obj_t *s_environment_temperature;
static lv_obj_t *s_environment_pressure;
static lv_obj_t *s_diagnostic_data;
static lv_obj_t *s_section_title;
static lv_obj_t *s_station;
static lv_obj_t *s_state;
static int32_t s_station_width;
static char s_station_title[UI_AUDIO_METADATA_MAX_LEN + 1U];
static bool s_station_title_initialized;
static bool s_audio_bitrate_initialized;
static bool s_audio_bitrate_available;
static char s_audio_bitrate[32];
static main_ui_diagnostic_provider_t s_diagnostic_provider;
static void *s_diagnostic_provider_context;
static main_ui_command_sink_t s_command_sink;
static void *s_command_context;
static main_ui_clock_provider_t s_clock_provider;
static void *s_clock_context;
static main_ui_discovery_provider_t s_discovery_provider;
static void *s_discovery_provider_context;
static main_ui_discovery_command_sink_t s_discovery_command_sink;
static void *s_discovery_command_context;
static main_ui_lifecycle_sink_t s_lifecycle_sink;
static void *s_lifecycle_context;
static QueueHandle_t s_mode_queue;
static main_ui_mode_t s_mode = MAIN_UI_MODE_NORMAL;
static int64_t s_shutdown_started_us;
static bool s_shutdown_animation_notified;
static bool s_standby_presented_notified;
static char s_clock_text[UI_CLOCK_TEXT_MAX_LEN + 1U];
static bool s_clock_initialized;
static uint32_t s_clock_generation;
static int64_t s_clock_next_minute_monotonic_us;
static bool s_clock_colon_visible = true;
static int64_t s_clock_next_colon_blink_monotonic_us;
static char s_environment_temperature_text[16];
static char s_environment_pressure_text[16];
static bool s_environment_header_initialized;
static uint32_t s_previous_button_click_count;
static uint32_t s_previous_screen_rotation_cw_count;
static uint32_t s_previous_screen_rotation_ccw_count;
static bool s_screen_input_initialized;
static uint32_t s_previous_discovery_rotation_cw_count;
static uint32_t s_previous_discovery_rotation_ccw_count;
static uint32_t s_previous_discovery_button_click_count;
static uint32_t s_previous_discovery_long_press_count;
static bool s_discovery_initialized;
static uint8_t s_discovery_action;
static uint8_t s_discovery_filter;
static size_t s_discovery_selected;
static uint32_t s_discovery_window_offset;

typedef enum {
    UI_SCREEN_ENCODER = 0,
    UI_SCREEN_WIFI,
    UI_SCREEN_AUDIO,
    UI_SCREEN_DISCOVERY,
} ui_screen_t;

static ui_screen_t s_screen;

static lv_obj_t *s_discovery_panel;
static lv_obj_t *s_discovery_title;
static lv_obj_t *s_discovery_query;
static lv_obj_t *s_discovery_rows[UI_DISCOVERY_VISIBLE_RESULTS];
static lv_obj_t *s_discovery_status;
static lv_obj_t *s_discovery_footer;

typedef enum {
    UI_DISCOVERY_VIEW_SEARCH = 0,
    UI_DISCOVERY_VIEW_RESULTS,
    UI_DISCOVERY_VIEW_LIBRARY,
    UI_DISCOVERY_VIEW_MENU,
} ui_discovery_view_t;

static ui_discovery_view_t s_discovery_view;

typedef enum {
    UI_DISCOVERY_FILTER_ALL = 0,
    UI_DISCOVERY_FILTER_BRAZIL,
    UI_DISCOVERY_FILTER_ROCK,
    UI_DISCOVERY_FILTER_FAVORITES,
    UI_DISCOVERY_FILTER_COUNT,
} ui_discovery_filter_t;

static const char *const s_discovery_filter_names[] = {
    "TODAS",
    "BRASIL",
    "ROCK",
    "FAVORITAS",
};

static const char *discovery_filter_name(uint8_t filter)
{
    return filter < UI_DISCOVERY_FILTER_COUNT
        ? s_discovery_filter_names[filter]
        : s_discovery_filter_names[UI_DISCOVERY_FILTER_ALL];
}

static const char *discovery_phase_name(ui_discovery_phase_t phase)
{
    switch (phase) {
    case UI_DISCOVERY_PHASE_LOADING:
        return "BUSCANDO...";
    case UI_DISCOVERY_PHASE_CANCELLING:
        return "CANCELANDO...";
    case UI_DISCOVERY_PHASE_EMPTY:
        return "NENHUMA EMISSORA";
    case UI_DISCOVERY_PHASE_ERROR:
        return "ERRO NA BUSCA";
    case UI_DISCOVERY_PHASE_READY:
        return "RESULTADOS";
    case UI_DISCOVERY_PHASE_COMPLETED:
        return "CONCLUIDO";
    case UI_DISCOVERY_PHASE_UNAVAILABLE:
        return "INDISPONIVEL";
    case UI_DISCOVERY_PHASE_IDLE:
    default:
        return "BUSCA";
    }
}

static lv_color_t discovery_compatibility_color(
    ui_discovery_compatibility_t compatibility)
{
    switch (compatibility) {
    case UI_DISCOVERY_COMPATIBILITY_COMPATIBLE:
        return lv_color_hex(0x4DFF88);
    case UI_DISCOVERY_COMPATIBILITY_INCOMPATIBLE:
        return lv_color_hex(0xFF5C5C);
    case UI_DISCOVERY_COMPATIBILITY_UNKNOWN:
    default:
        return lv_color_hex(0xFFD166);
    }
}

static void discovery_set_visible(bool visible)
{
    if (s_discovery_panel != NULL) {
        lv_obj_set_hidden(s_discovery_panel, !visible);
    }
}

static void discovery_style_row(
    lv_obj_t *row,
    bool selected,
    lv_color_t text_color)
{
    lv_obj_set_style_text_color(row, text_color, LV_PART_MAIN);
    lv_obj_set_style_bg_color(
        row,
        selected ? lv_color_hex(0x064A63) : lv_color_hex(0x04101D),
        LV_PART_MAIN);
    lv_obj_set_style_bg_opa(
        row,
        selected ? LV_OPA_COVER : LV_OPA_TRANSP,
        LV_PART_MAIN);
    lv_obj_set_style_border_color(
        row,
        selected ? lv_color_hex(0x00D9FF) : lv_color_hex(0x04101D),
        LV_PART_MAIN);
    lv_obj_set_style_border_width(
        row,
        selected ? 1U : 0U,
        LV_PART_MAIN);
}

static void update_discovery_screen(const ui_discovery_state_t *state)
{
    if (state == NULL || s_discovery_panel == NULL) {
        return;
    }

    const bool library = s_discovery_view == UI_DISCOVERY_VIEW_LIBRARY;
    const bool search = s_discovery_view == UI_DISCOVERY_VIEW_SEARCH;
    const bool menu = s_discovery_view == UI_DISCOVERY_VIEW_MENU;
    const bool menu_library =
        menu && s_discovery_filter == UI_DISCOVERY_FILTER_FAVORITES;
    lv_label_set_text(
        s_discovery_title,
        library
            ? "FAVORITAS"
            : search
                  ? "BUSCA RAPIDA"
                  : menu ? "OPCOES" : "EMISSORAS");

    if (search) {
        char query[220];
        snprintf(
            query,
            sizeof(query),
            "Filtro selecionado: %s\n"
            "Gire para escolher uma lista",
            discovery_filter_name(s_discovery_filter));
        lv_label_set_text(s_discovery_query, query);
        for (size_t index = 0U;
             index < UI_DISCOVERY_VISIBLE_RESULTS;
             ++index) {
            if (index < UI_DISCOVERY_FILTER_COUNT) {
                char row[64];
                snprintf(
                    row,
                    sizeof(row),
                    "%c %s",
                    index == s_discovery_filter ? '>' : ' ',
                    discovery_filter_name((uint8_t)index));
                lv_label_set_text(s_discovery_rows[index], row);
                discovery_style_row(
                    s_discovery_rows[index],
                    index == s_discovery_filter,
                    index == s_discovery_filter
                        ? lv_color_hex(0x00D9FF)
                        : lv_color_hex(0xF4F8FC));
            } else {
                lv_label_set_text(s_discovery_rows[index], "");
            }
        }
        lv_label_set_text(s_discovery_status, "Clique para abrir a lista");
        lv_label_set_text(
            s_discovery_footer,
            "Pressao longa: voltar | clique: confirmar");
        return;
    }

    if (menu) {
        static const char *const result_menu[] = {
            "REPRODUZIR",
            "FAVORITAR EMISSORA",
            "BUSCAR OUTRA LISTA",
            "VOLTAR",
        };
        static const char *const library_menu[] = {
            "REPRODUZIR",
            "DESFAVORITAR EMISSORA",
            "BUSCAR OUTRA LISTA",
            "VOLTAR",
        };
        const char *const *items_menu =
            menu_library ? library_menu : result_menu;
        const size_t item_count = menu_library ? 3U : 4U;
        for (size_t index = 0U;
             index < UI_DISCOVERY_VISIBLE_RESULTS;
             ++index) {
            if (index < item_count) {
                char row[96];
                snprintf(
                    row,
                    sizeof(row),
                    "%c %s",
                    index == s_discovery_action ? '>' : ' ',
                    items_menu[index]);
                lv_label_set_text(s_discovery_rows[index], row);
                discovery_style_row(
                    s_discovery_rows[index],
                    index == s_discovery_action,
                    lv_color_hex(0xF4F8FC));
            } else {
                lv_label_set_text(s_discovery_rows[index], "");
            }
        }
        lv_label_set_text(
            s_discovery_query,
            "Acoes da emissora selecionada");
        lv_label_set_text(s_discovery_status, "Clique para confirmar");
        lv_label_set_text(
            s_discovery_footer,
            "Gire: escolher | clique: confirmar");
        return;
    }

    const ui_discovery_result_t *items =
        library ? state->favorites : state->results;
    const size_t count =
        library ? state->favorite_visible_count : state->visible_count;
    char query[220];
    if (library) {
        snprintf(
            query,
            sizeof(query),
            "Biblioteca: %u favoritas",
            (unsigned)state->favorite_count);
    } else {
        snprintf(
            query,
            sizeof(query),
            "%s  filtro %s  %lu-%lu",
            discovery_phase_name(state->phase),
            discovery_filter_name(s_discovery_filter),
            (unsigned long)(state->offset + state->window_offset + 1U),
            (unsigned long)(
                state->offset + state->window_offset + state->visible_count));
    }
    lv_label_set_text(s_discovery_query, query);

    for (size_t index = 0U;
         index < UI_DISCOVERY_VISIBLE_RESULTS;
         ++index) {
        if (index >= count) {
            lv_label_set_text(s_discovery_rows[index], "");
            discovery_style_row(
                s_discovery_rows[index],
                false,
                lv_color_hex(0xF4F8FC));
            continue;
        }
        char row[320];
        const ui_discovery_result_t *item = &items[index];
        snprintf(
            row,
            sizeof(row),
            "%c %.96s\n%.64s%s%.96s",
            index == s_discovery_selected ? '>' : ' ',
            item->name[0] != '\0' ? item->name : "(sem nome)",
            item->country[0] != '\0' ? item->country : "--",
            item->tags[0] != '\0' ? "  " : "",
            item->tags[0] != '\0' ? item->tags : "");
        lv_label_set_text(s_discovery_rows[index], row);
        discovery_style_row(
            s_discovery_rows[index],
            index == s_discovery_selected,
            index == s_discovery_selected
                ? lv_color_hex(0x00D9FF)
                : discovery_compatibility_color(item->compatibility));
    }

    lv_label_set_text(
        s_discovery_footer,
        "Gire: escolher | clique: abrir");
    if (state->catalog_operation_pending) {
        lv_label_set_text(s_discovery_status, "ATUALIZANDO FAVORITOS...");
    } else if (state->catalog_error != ESP_OK) {
        lv_label_set_text(s_discovery_status, "OPERACAO FALHOU");
    } else if (!library && state->phase == UI_DISCOVERY_PHASE_LOADING) {
        lv_label_set_text(s_discovery_status, "Aguarde ou clique para cancelar");
    } else {
        lv_label_set_text(
            s_discovery_status,
            state->has_more && !library
                ? "Ha mais resultados"
                : "Fim da lista");
    }
}

static void discovery_copy_command_query(
    ui_discovery_command_t *command,
    uint32_t offset)
{
    command->offset = offset;
    command->limit = 20U;
    command->name[0] = '\0';
    command->country_code[0] = '\0';
    command->tag[0] = '\0';
    switch (s_discovery_filter) {
    case UI_DISCOVERY_FILTER_BRAZIL:
        snprintf(
            command->country_code,
            sizeof(command->country_code),
            "BR");
        break;
    case UI_DISCOVERY_FILTER_ROCK:
        snprintf(command->tag, sizeof(command->tag), "rock");
        break;
    case UI_DISCOVERY_FILTER_ALL:
    case UI_DISCOVERY_FILTER_FAVORITES:
    default:
        break;
    }
}

static void discovery_emit(
    ui_discovery_command_type_t type,
    const ui_discovery_state_t *state)
{
    if (s_discovery_command_sink == NULL || state == NULL) {
        return;
    }
    ui_discovery_command_t command = {
        .type = type,
    };
    if (type == UI_DISCOVERY_COMMAND_SEARCH ||
        type == UI_DISCOVERY_COMMAND_NEXT_PAGE ||
        type == UI_DISCOVERY_COMMAND_PREVIOUS_PAGE) {
        uint32_t offset = 0U;
        if (type == UI_DISCOVERY_COMMAND_NEXT_PAGE) {
            offset = state->offset + state->limit;
        } else if (type == UI_DISCOVERY_COMMAND_PREVIOUS_PAGE &&
                   state->offset >= state->limit) {
            offset = state->offset - state->limit;
        }
        discovery_copy_command_query(&command, offset);
    } else if (
        s_discovery_view == UI_DISCOVERY_VIEW_LIBRARY ||
        (s_discovery_view == UI_DISCOVERY_VIEW_MENU &&
         s_discovery_filter == UI_DISCOVERY_FILTER_FAVORITES)) {
        if (s_discovery_selected < state->favorite_visible_count) {
            command.station_id =
                state->favorites[s_discovery_selected].station_id;
        }
        if (s_discovery_view == UI_DISCOVERY_VIEW_MENU &&
            s_discovery_filter == UI_DISCOVERY_FILTER_FAVORITES &&
            s_discovery_selected < state->favorite_visible_count) {
            command.station_id =
                state->favorites[s_discovery_selected].station_id;
        }
    } else if (s_discovery_selected < state->visible_count) {
        command.token = state->results[s_discovery_selected].token;
    }
    (void)s_discovery_command_sink(
        &command,
        s_discovery_command_context);
}

static void update_discovery_input(
    const ui_diagnostic_state_t *state)
{
    const ui_discovery_state_t *discovery = &state->discovery;
    if (!s_discovery_initialized) {
        s_discovery_initialized = true;
        s_discovery_view =
            discovery->phase == UI_DISCOVERY_PHASE_READY ||
                    discovery->phase == UI_DISCOVERY_PHASE_LOADING
                ? UI_DISCOVERY_VIEW_RESULTS
                : UI_DISCOVERY_VIEW_SEARCH;
        s_discovery_selected = 0U;
        s_discovery_action = 0U;
        s_discovery_filter = UI_DISCOVERY_FILTER_BRAZIL;
        s_discovery_window_offset = 0U;
        if (discovery->phase == UI_DISCOVERY_PHASE_IDLE) {
            s_discovery_view = UI_DISCOVERY_VIEW_RESULTS;
            discovery_emit(UI_DISCOVERY_COMMAND_SEARCH, discovery);
        }
    }

    const uint32_t cw_delta =
        state->rotate_cw_count - s_previous_discovery_rotation_cw_count;
    const uint32_t ccw_delta =
        state->rotate_ccw_count - s_previous_discovery_rotation_ccw_count;
    const uint32_t click_delta =
        state->button_click_count - s_previous_discovery_button_click_count;
    const uint32_t long_press_delta =
        state->button_long_press_count -
        s_previous_discovery_long_press_count;
    s_previous_discovery_rotation_cw_count = state->rotate_cw_count;
    s_previous_discovery_rotation_ccw_count = state->rotate_ccw_count;
    s_previous_discovery_button_click_count = state->button_click_count;
    s_previous_discovery_long_press_count = state->button_long_press_count;

    /*
     * The system sink deliberately ignores the global shutdown gesture while
     * discovery is active. Use that same gesture locally as the unambiguous
     * "leave discovery" action instead of trapping the user in this screen.
     */
    if (long_press_delta > 0U) {
        s_screen = UI_SCREEN_AUDIO;
        s_discovery_initialized = false;
        return;
    }
    if (s_discovery_view == UI_DISCOVERY_VIEW_SEARCH) {
        for (uint32_t index = 0U; index < cw_delta; ++index) {
            s_discovery_filter =
                (uint8_t)((s_discovery_filter + 1U) %
                          UI_DISCOVERY_FILTER_COUNT);
        }
        for (uint32_t index = 0U; index < ccw_delta; ++index) {
            s_discovery_filter =
                s_discovery_filter == 0U
                    ? UI_DISCOVERY_FILTER_COUNT - 1U
                    : s_discovery_filter - 1U;
        }
        if (click_delta > 0U) {
            if (s_discovery_filter == UI_DISCOVERY_FILTER_FAVORITES) {
                s_discovery_view = UI_DISCOVERY_VIEW_LIBRARY;
                s_discovery_selected = 0U;
                s_discovery_window_offset = 0U;
            } else {
                discovery_emit(UI_DISCOVERY_COMMAND_SEARCH, discovery);
                s_discovery_view = UI_DISCOVERY_VIEW_RESULTS;
                s_discovery_selected = 0U;
                s_discovery_window_offset = 0U;
            }
        }
        return;
    }

    if (s_discovery_view == UI_DISCOVERY_VIEW_MENU) {
        const bool menu_library =
            s_discovery_filter == UI_DISCOVERY_FILTER_FAVORITES;
        const size_t item_count = 4U;
        for (uint32_t index = 0U; index < cw_delta; ++index) {
            s_discovery_action =
                (uint8_t)((s_discovery_action + 1U) % item_count);
        }
        for (uint32_t index = 0U; index < ccw_delta; ++index) {
            s_discovery_action =
                s_discovery_action == 0U
                    ? (uint8_t)(item_count - 1U)
                    : s_discovery_action - 1U;
        }
        if (click_delta == 0U) {
            return;
        }
        if (menu_library) {
            if (s_discovery_action == 0U) {
                discovery_emit(UI_DISCOVERY_COMMAND_PLAY_FAVORITE, discovery);
                s_screen = UI_SCREEN_AUDIO;
                s_discovery_initialized = false;
            } else if (s_discovery_action == 1U) {
                discovery_emit(UI_DISCOVERY_COMMAND_UNFAVORITE, discovery);
                s_discovery_view = UI_DISCOVERY_VIEW_LIBRARY;
            } else if (s_discovery_action == 2U) {
                s_discovery_view = UI_DISCOVERY_VIEW_SEARCH;
            } else {
                s_screen = UI_SCREEN_AUDIO;
            }
        } else if (s_discovery_action == 0U) {
            discovery_emit(UI_DISCOVERY_COMMAND_PLAY_RESULT, discovery);
            s_screen = UI_SCREEN_AUDIO;
            s_discovery_initialized = false;
        } else if (s_discovery_action == 1U) {
            discovery_emit(UI_DISCOVERY_COMMAND_FAVORITE_RESULT, discovery);
            s_discovery_view = UI_DISCOVERY_VIEW_RESULTS;
        } else if (s_discovery_action == 2U) {
            s_discovery_view = UI_DISCOVERY_VIEW_SEARCH;
            s_discovery_window_offset = 0U;
        } else {
            s_screen = UI_SCREEN_AUDIO;
        }
        return;
    }

    const size_t count =
        s_discovery_view == UI_DISCOVERY_VIEW_LIBRARY
            ? discovery->favorite_visible_count
            : discovery->visible_count;
    if (cw_delta > 0U && count > 0U) {
        for (uint32_t index = 0U; index < cw_delta; ++index) {
            if (s_discovery_selected + 1U < count) {
                ++s_discovery_selected;
            } else if (
                s_discovery_view == UI_DISCOVERY_VIEW_RESULTS &&
                s_discovery_window_offset + count < discovery->count) {
                s_discovery_window_offset += (uint32_t)count;
                s_discovery_selected = 0U;
            } else if (
                s_discovery_view == UI_DISCOVERY_VIEW_RESULTS &&
                discovery->has_more) {
                discovery_emit(UI_DISCOVERY_COMMAND_NEXT_PAGE, discovery);
                s_discovery_window_offset = 0U;
                s_discovery_selected = 0U;
                break;
            }
        }
    }
    if (ccw_delta > 0U && count > 0U) {
        for (uint32_t index = 0U; index < ccw_delta; ++index) {
            if (s_discovery_selected > 0U) {
                --s_discovery_selected;
            } else if (
                s_discovery_view == UI_DISCOVERY_VIEW_RESULTS &&
                s_discovery_window_offset >= count) {
                s_discovery_window_offset -= (uint32_t)count;
                s_discovery_selected = count - 1U;
            } else if (
                s_discovery_view == UI_DISCOVERY_VIEW_RESULTS &&
                discovery->offset >= discovery->limit) {
                discovery_emit(UI_DISCOVERY_COMMAND_PREVIOUS_PAGE, discovery);
                s_discovery_window_offset = 0U;
                s_discovery_selected = 0U;
                break;
            }
        }
    }

    if (click_delta > 0U && count > 0U) {
        s_discovery_view = UI_DISCOVERY_VIEW_MENU;
        s_discovery_action = 0U;
    }
}

extern const lv_font_t yz_font_liberation_sans_regular_16;
extern const lv_font_t yz_font_liberation_sans_bold_20;
extern const lv_font_t yz_font_liberation_sans_bold_22;
extern const lv_font_t yz_font_liberation_sans_bold_28;
extern const lv_font_t yz_font_liberation_sans_bold_64;
extern const lv_font_t yz_font_liberation_sans_bold_68;
extern const lv_font_t yz_font_liberation_sans_bold_72;
extern const lv_font_t yz_font_liberation_sans_bold_italic_18;
extern const lv_font_t yz_font_dejavu_sans_bold_11;
extern const lv_font_t yz_font_dejavu_sans_bold_14;

static lv_obj_t *s_shutdown_panel;
static lv_obj_t *s_normal_screen;
static lv_obj_t *s_shutdown_animation_view;
static lv_obj_t *s_standby_screen;
static lv_obj_t *s_shutdown_standby_view;
static lv_obj_t *s_shutdown_title;
static lv_obj_t *s_signal_bars[9];
static lv_obj_t *s_standby_clock;
static lv_obj_t *s_standby_clock_hours;
static lv_obj_t *s_standby_clock_colon;
static lv_obj_t *s_standby_clock_minutes;
static lv_obj_t *s_standby_date;
static lv_obj_t *s_standby_year;
static lv_obj_t *s_standby_temperature;
static lv_obj_t *s_standby_pressure;
static char s_standby_temperature_text[16];
static char s_standby_pressure_text[16];
static bool s_standby_environment_initialized;

static void log_lvgl_buffer_capabilities(lv_display_t *display)
{
    lv_draw_buf_t *buffer = lv_display_get_buf_active(display);
    if (buffer == NULL || buffer->data == NULL) {
        ESP_LOGE(TAG, "LVGL active draw buffer is unavailable");
        return;
    }

    const uintptr_t address = (uintptr_t)buffer->data;
    const bool external_ram = esp_ptr_external_ram(buffer->data);
    const bool dma_external = esp_ptr_dma_ext_capable(buffer->data);
    ESP_LOGI(
        TAG,
        "LVGL draw buffer: address=%p size=%" PRIu32
        " external_ram=%s dma_internal=%s dma_external=%s address_mod4=%" PRIuPTR
        " size_mod4=%" PRIu32,
        buffer->data,
        buffer->data_size,
        external_ram ? "true" : "false",
        esp_ptr_dma_capable(buffer->data) ? "true" : "false",
        dma_external ? "true" : "false",
        address % 4U,
        buffer->data_size % 4U);
    if ((!external_ram && !esp_ptr_dma_capable(buffer->data)) ||
        (external_ram && !dma_external)) {
        ESP_LOGW(
            TAG,
            "LVGL draw buffer is not suitable for SPI DMA");
    }
}

static void set_label_style(
    lv_obj_t *label,
    const lv_font_t *font,
    lv_color_t color)
{
    lv_obj_set_style_text_font(label, font, LV_PART_MAIN);
    lv_obj_set_style_text_color(label, color, LV_PART_MAIN);
    lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
}

static int32_t font_text_width(
    const lv_font_t *font,
    const char *text)
{
    if (font == NULL || text == NULL) {
        return 0;
    }

    int32_t width = 0;
    const size_t bytes = strlen(text);
    for (size_t index = 0; index < bytes; ++index) {
        const uint32_t character = (uint8_t)text[index];
        const uint32_t next_character =
            index + 1U < bytes ? (uint8_t)text[index + 1U] : 0U;
        width += (int32_t)lv_font_get_glyph_width(
            font,
            character,
            next_character);
    }
    return width;
}

static const lv_font_t *select_standby_clock_font(void)
{
    static const char clock_sample[] = "00 : 00";
    static const lv_font_t *const candidates[] = {
        &yz_font_liberation_sans_bold_72,
        &yz_font_liberation_sans_bold_68,
        &yz_font_liberation_sans_bold_64,
    };

    for (size_t index = 0;
         index < sizeof(candidates) / sizeof(candidates[0]);
         ++index) {
        if (font_text_width(candidates[index], clock_sample) <= 304) {
            ESP_LOGI(
                TAG,
                "standby clock font selected: line_height=%d width=%" PRId32,
                candidates[index]->line_height,
                font_text_width(candidates[index], clock_sample));
            return candidates[index];
        }
    }
    return &yz_font_liberation_sans_bold_64;
}

static void update_split_clock_labels(
    lv_obj_t *hours_label,
    lv_obj_t *minutes_label,
    const char *clock_text,
    size_t minutes_offset)
{
    if (hours_label == NULL ||
        minutes_label == NULL ||
        clock_text == NULL) {
        return;
    }

    char hours_text[3] = "--";
    char minutes_text[3] = "--";
    const size_t text_length = strlen(clock_text);
    if (text_length >= 2U) {
        hours_text[0] = clock_text[0];
        hours_text[1] = clock_text[1];
    }
    if (text_length >= minutes_offset + 2U) {
        minutes_text[0] = clock_text[minutes_offset];
        minutes_text[1] = clock_text[minutes_offset + 1U];
    }

    if (strcmp(lv_label_get_text(hours_label), hours_text) != 0) {
        lv_label_set_text(hours_label, hours_text);
    }
    if (strcmp(lv_label_get_text(minutes_label), minutes_text) != 0) {
        lv_label_set_text(minutes_label, minutes_text);
    }
}

static void set_clock_colon_visibility(
    lv_obj_t *colon_label,
    bool visible)
{
    if (colon_label == NULL) {
        return;
    }

    const bool hidden = lv_obj_is_hidden(colon_label);
    if (visible && hidden) {
        lv_obj_set_hidden(colon_label, false);
    } else if (!visible && !hidden) {
        lv_obj_set_hidden(colon_label, true);
    }
}

static void standby_screen_loaded_cb(lv_event_t *event)
{
    (void)event;
    if (s_mode != MAIN_UI_MODE_STANDBY ||
        s_standby_presented_notified) {
        return;
    }

    s_standby_presented_notified = true;
    if (s_lifecycle_sink != NULL) {
        s_lifecycle_sink(
            MAIN_UI_LIFECYCLE_STANDBY_PRESENTED,
            s_lifecycle_context);
    }
}

static void set_mode_visibility(main_ui_mode_t mode)
{
    if (s_normal_screen == NULL ||
        s_shutdown_panel == NULL ||
        s_shutdown_animation_view == NULL ||
        s_standby_screen == NULL) {
        return;
    }

    if (mode == MAIN_UI_MODE_NORMAL) {
        lv_screen_load(s_normal_screen);
    } else if (mode == MAIN_UI_MODE_STANDBY) {
        lv_screen_load_anim(
            s_standby_screen,
            LV_SCREEN_LOAD_ANIM_FADE_IN,
            MAIN_UI_SCREEN_FADE_DURATION_MS,
            0,
            false);
    } else {
        lv_screen_load_anim(
            s_shutdown_panel,
            LV_SCREEN_LOAD_ANIM_FADE_IN,
            MAIN_UI_SCREEN_FADE_DURATION_MS,
            0,
            false);
    }
}

static void configure_standby_layout(void)
{
    const lv_font_t *clock_font = select_standby_clock_font();
    const int32_t clock_width = font_text_width(clock_font, "00 : 00");
    const int32_t clock_start_x = (304 - clock_width) / 2;
    const int32_t colon_x =
        clock_start_x + font_text_width(clock_font, "00 ");
    const int32_t minutes_x =
        clock_start_x + font_text_width(clock_font, "00 : ");

    lv_obj_set_width(s_standby_clock, 304);
    lv_obj_set_height(s_standby_clock, clock_font->line_height + 8);
    lv_obj_align(s_standby_clock, LV_ALIGN_TOP_MID, 0, 16);
    lv_obj_set_style_text_font(
        s_standby_clock_hours,
        clock_font,
        LV_PART_MAIN);
    lv_obj_set_style_text_font(
        s_standby_clock_colon,
        clock_font,
        LV_PART_MAIN);
    lv_obj_set_style_text_font(
        s_standby_clock_minutes,
        clock_font,
        LV_PART_MAIN);
    set_label_style(
        s_standby_clock_hours,
        clock_font,
        lv_color_hex(0xFFFFFF));
    set_label_style(
        s_standby_clock_colon,
        clock_font,
        lv_color_hex(0xFFFFFF));
    set_label_style(
        s_standby_clock_minutes,
        clock_font,
        lv_color_hex(0xFFFFFF));
    lv_obj_set_style_text_align(
        s_standby_clock_hours,
        LV_TEXT_ALIGN_LEFT,
        LV_PART_MAIN);
    lv_obj_set_style_text_align(
        s_standby_clock_colon,
        LV_TEXT_ALIGN_LEFT,
        LV_PART_MAIN);
    lv_obj_set_style_text_align(
        s_standby_clock_minutes,
        LV_TEXT_ALIGN_LEFT,
        LV_PART_MAIN);
    lv_obj_set_width(
        s_standby_clock_hours,
        font_text_width(clock_font, "00"));
    lv_obj_set_width(
        s_standby_clock_colon,
        font_text_width(clock_font, ":"));
    lv_obj_set_width(
        s_standby_clock_minutes,
        font_text_width(clock_font, "00"));
    lv_obj_set_height(
        s_standby_clock_hours,
        clock_font->line_height);
    lv_obj_set_height(
        s_standby_clock_colon,
        clock_font->line_height);
    lv_obj_set_height(
        s_standby_clock_minutes,
        clock_font->line_height);
    lv_obj_align(
        s_standby_clock_hours,
        LV_ALIGN_LEFT_MID,
        clock_start_x,
        0);
    lv_obj_align(
        s_standby_clock_colon,
        LV_ALIGN_LEFT_MID,
        colon_x,
        0);
    lv_obj_align(
        s_standby_clock_minutes,
        LV_ALIGN_LEFT_MID,
        minutes_x,
        0);

    set_label_style(
        s_standby_date,
        &yz_font_liberation_sans_bold_28,
        lv_color_hex(0xF4F8FC));
    lv_obj_set_width(s_standby_date, 304);
    lv_obj_align(s_standby_date, LV_ALIGN_TOP_MID, 0, 116);

    set_label_style(
        s_standby_year,
        &yz_font_liberation_sans_bold_22,
        lv_color_hex(0x9CBBD0));
    lv_obj_set_width(s_standby_year, 304);
    lv_obj_align(s_standby_year, LV_ALIGN_TOP_MID, 0, 156);

    if (s_standby_temperature != NULL &&
        s_standby_pressure != NULL) {
        set_label_style(
            s_standby_temperature,
            &yz_font_liberation_sans_bold_20,
            lv_color_hex(0xFFD166));
        lv_label_set_long_mode(
            s_standby_temperature,
            LV_LABEL_LONG_MODE_CLIP);
        lv_obj_set_width(s_standby_temperature, 82);
        lv_obj_set_style_text_align(
            s_standby_temperature,
            LV_TEXT_ALIGN_LEFT,
            LV_PART_MAIN);
        lv_obj_align(s_standby_temperature, LV_ALIGN_TOP_LEFT, 65, 201);

        set_label_style(
            s_standby_pressure,
            &yz_font_liberation_sans_bold_20,
            lv_color_hex(0x4CD7FF));
        lv_label_set_long_mode(
            s_standby_pressure,
            LV_LABEL_LONG_MODE_CLIP);
        lv_obj_set_width(s_standby_pressure, 76);
        lv_obj_set_style_text_align(
            s_standby_pressure,
            LV_TEXT_ALIGN_LEFT,
            LV_PART_MAIN);
        lv_obj_align(s_standby_pressure, LV_ALIGN_TOP_LEFT, 199, 201);
    }
}

static void update_shutdown_visual(int64_t now_us)
{
    if (s_shutdown_animation_view == NULL) {
        return;
    }

    const int64_t elapsed_us = now_us - s_shutdown_started_us;
    const int64_t animation_duration_us = 3LL * 1000LL * 1000LL;
    const int64_t effective_elapsed =
        elapsed_us < animation_duration_us
            ? elapsed_us
            : animation_duration_us;
    const uint32_t phase = (uint32_t)(effective_elapsed / 70000LL);

    if (s_mode == MAIN_UI_MODE_SHUTDOWN_ERROR) {
        lv_label_set_text(s_shutdown_title, "Falha ao desligar");
        lv_obj_set_style_text_color(
            s_shutdown_title,
            lv_color_hex(0xFF5C5C),
            LV_PART_MAIN);
    } else {
        lv_label_set_text(s_shutdown_title, "Desligando...");
        lv_obj_set_style_text_color(
            s_shutdown_title,
            lv_color_hex(0xF4F8FC),
            LV_PART_MAIN);
    }

    for (size_t index = 0;
         index < sizeof(s_signal_bars) / sizeof(s_signal_bars[0]);
         ++index) {
        const uint32_t wave_phase = (phase + (uint32_t)(index * 7U)) % 34U;
        const uint32_t distance =
            wave_phase < 17U ? wave_phase : 34U - wave_phase;
        const int32_t height = 18 + (int32_t)(distance * 4U);
        const int32_t x = 30 + (int32_t)index * 32;
        const int32_t y = 106 - height / 2;
        lv_obj_set_pos(s_signal_bars[index], x, y);
        lv_obj_set_size(s_signal_bars[index], 13, height);
        lv_obj_set_style_bg_color(
            s_signal_bars[index],
            index % 2U == 0U
                ? lv_color_hex(0x00D9FF)
                : lv_color_hex(0xB26BFF),
            LV_PART_MAIN);
    }

    if (s_mode == MAIN_UI_MODE_SHUTDOWN_ANIMATION &&
        elapsed_us >= animation_duration_us &&
        !s_shutdown_animation_notified) {
        s_shutdown_animation_notified = true;
        if (s_lifecycle_sink != NULL) {
            s_lifecycle_sink(
                MAIN_UI_LIFECYCLE_ANIMATION_DONE,
                s_lifecycle_context);
        }
    }
}

static void update_standby_clock(
    const main_ui_clock_snapshot_t *snapshot,
    bool colon_visible)
{
    if (snapshot == NULL ||
        s_shutdown_standby_view == NULL) {
        return;
    }

    update_split_clock_labels(
        s_standby_clock_hours,
        s_standby_clock_minutes,
        snapshot->valid ? snapshot->standby_text : "-- : --",
        5U);
    set_clock_colon_visibility(
        s_standby_clock_colon,
        colon_visible);
    lv_label_set_text(
        s_standby_date,
        snapshot->valid ? snapshot->date_text : "DATA INDISPONÍVEL");
    lv_label_set_text(
        s_standby_year,
        snapshot->valid ? snapshot->year_text : "AGUARDANDO SNTP");
}

static bool update_clock_colon_blink(int64_t now_us)
{
    if (s_clock_next_colon_blink_monotonic_us == 0) {
        s_clock_next_colon_blink_monotonic_us =
            now_us + ((int64_t)MAIN_UI_CLOCK_COLON_BLINK_PERIOD_MS * 1000);
        return false;
    }

    if (now_us >= s_clock_next_colon_blink_monotonic_us) {
        s_clock_colon_visible = !s_clock_colon_visible;
        s_clock_next_colon_blink_monotonic_us =
            now_us + ((int64_t)MAIN_UI_CLOCK_COLON_BLINK_PERIOD_MS * 1000);
        return true;
    }
    return false;
}

static void reset_clock_colon_blink(int64_t now_us)
{
    s_clock_colon_visible = true;
    s_clock_next_colon_blink_monotonic_us =
        now_us + ((int64_t)MAIN_UI_CLOCK_COLON_BLINK_PERIOD_MS * 1000);
}

static uint32_t decode_utf8_character(
    const char *text,
    size_t bytes,
    size_t *consumed)
{
    const uint8_t first = (uint8_t)text[0];
    if (bytes == 0U) {
        *consumed = 0U;
        return 0U;
    }
    if (first < 0x80U || bytes < 2U) {
        *consumed = 1U;
        return first;
    }
    if ((first & 0xE0U) == 0xC0U &&
        (text[1] & 0xC0) == 0x80) {
        *consumed = 2U;
        return ((uint32_t)(first & 0x1FU) << 6U) |
               (uint32_t)(text[1] & 0x3FU);
    }
    if ((first & 0xF0U) == 0xE0U &&
        bytes >= 3U &&
        (text[1] & 0xC0) == 0x80 &&
        (text[2] & 0xC0) == 0x80) {
        *consumed = 3U;
        return ((uint32_t)(first & 0x0FU) << 12U) |
               ((uint32_t)(text[1] & 0x3FU) << 6U) |
               (uint32_t)(text[2] & 0x3FU);
    }
    if ((first & 0xF8U) == 0xF0U &&
        bytes >= 4U &&
        (text[1] & 0xC0) == 0x80 &&
        (text[2] & 0xC0) == 0x80 &&
        (text[3] & 0xC0) == 0x80) {
        *consumed = 4U;
        return ((uint32_t)(first & 0x07U) << 18U) |
               ((uint32_t)(text[1] & 0x3FU) << 12U) |
               ((uint32_t)(text[2] & 0x3FU) << 6U) |
               (uint32_t)(text[3] & 0x3FU);
    }
    *consumed = 1U;
    return '?';
}

static size_t station_character_count(const char *text)
{
    size_t offset = 0U;
    size_t count = 0U;
    const size_t bytes = strlen(text);
    while (offset < bytes) {
        size_t consumed = 0U;
        (void)decode_utf8_character(
            text + offset,
            bytes - offset,
            &consumed);
        if (consumed == 0U) {
            break;
        }
        offset += consumed;
        ++count;
    }
    return count;
}

static size_t station_characters_that_fit(
    const char *text,
    int32_t available_width)
{
    const lv_font_t *font = &yz_font_liberation_sans_bold_28;
    const int32_t letter_space =
        lv_obj_get_style_text_letter_space(s_station, LV_PART_MAIN);
    const size_t bytes = strlen(text);
    size_t offset = 0U;
    size_t count = 0U;
    int32_t width = 0;

    while (offset < bytes) {
        size_t consumed = 0U;
        const uint32_t character = decode_utf8_character(
            text + offset,
            bytes - offset,
            &consumed);
        if (consumed == 0U) {
            break;
        }
        size_t next_consumed = 0U;
        const uint32_t next_character =
            offset + consumed < bytes
                ? decode_utf8_character(
                      text + offset + consumed,
                      bytes - offset - consumed,
                      &next_consumed)
                : 0U;
        (void)next_consumed;
        const int32_t character_width = (int32_t)lv_font_get_glyph_width(
            font,
            character,
            next_character);
        const int32_t candidate_width =
            width + (count > 0U ? letter_space : 0) + character_width;
        if (candidate_width > available_width) {
            break;
        }
        width = candidate_width;
        offset += consumed;
        ++count;
    }
    return count;
}

static bool is_blank_text(const char *text, size_t bytes)
{
    for (size_t index = 0U; index < bytes; ++index) {
        if (!isspace((unsigned char)text[index])) {
            return false;
        }
    }
    return true;
}

static void format_station_title(
    char *destination,
    size_t capacity,
    const ui_audio_diagnostic_state_t *audio)
{
    static const char fallback[] = "Emissora Sem Título";
    static const char stream_title_prefix[] = "StreamTitle='";
    const char *title_start = NULL;
    size_t title_bytes = 0U;

    if (destination == NULL || capacity == 0U) {
        return;
    }
    snprintf(destination, capacity, "%s", fallback);
    if (audio == NULL) {
        return;
    }
    if (!audio->metadata_valid || audio->metadata_bytes == 0U) {
        if (audio->station_name[0] != '\0') {
            snprintf(
                destination,
                capacity,
                "%s",
                audio->station_name);
        }
        return;
    }

    const size_t metadata_bytes =
        audio->metadata_bytes < UI_AUDIO_METADATA_MAX_LEN
            ? audio->metadata_bytes
            : UI_AUDIO_METADATA_MAX_LEN;
    const size_t prefix_bytes = sizeof(stream_title_prefix) - 1U;
    for (size_t index = 0U;
         index + prefix_bytes <= metadata_bytes;
         ++index) {
        if (strncasecmp(
                audio->metadata + index,
                stream_title_prefix,
                prefix_bytes) == 0) {
            title_start = audio->metadata + index + prefix_bytes;
            const size_t remaining = metadata_bytes -
                index - prefix_bytes;
            for (size_t title_index = 0U;
                 title_index < remaining;
                 ++title_index) {
                if (title_start[title_index] == '\'') {
                    title_bytes = title_index;
                    break;
                }
            }
            break;
        }
    }

    if (title_start == NULL) {
        title_start = audio->metadata;
        title_bytes = metadata_bytes;
    }
    while (title_bytes > 0U &&
           isspace((unsigned char)title_start[title_bytes - 1U])) {
        --title_bytes;
    }
    while (title_bytes > 0U &&
           isspace((unsigned char)*title_start)) {
        ++title_start;
        --title_bytes;
    }
    if (title_bytes == 0U || is_blank_text(title_start, title_bytes)) {
        if (audio->station_name[0] != '\0') {
            snprintf(
                destination,
                capacity,
                "%s",
                audio->station_name);
        }
        return;
    }

    const size_t copy_bytes =
        title_bytes < capacity - 1U ? title_bytes : capacity - 1U;
    memcpy(destination, title_start, copy_bytes);
    destination[copy_bytes] = '\0';
}

static void update_station_title(const ui_audio_diagnostic_state_t *audio)
{
    char title[UI_AUDIO_METADATA_MAX_LEN + 1U];
    format_station_title(title, sizeof(title), audio);
    if (s_station_title_initialized &&
        strcmp(s_station_title, title) == 0) {
        return;
    }

    snprintf(
        s_station_title,
        sizeof(s_station_title),
        "%s",
        title);
    s_station_title_initialized = true;
    lv_label_set_text(s_station, s_station_title);

    const size_t total_characters = station_character_count(title);
    const size_t visible_characters = station_characters_that_fit(
        title,
        s_station_width);
    const bool needs_marquee = visible_characters < total_characters;
    lv_label_set_long_mode(
        s_station,
        needs_marquee
            ? LV_LABEL_LONG_MODE_SCROLL_CIRCULAR
            : LV_LABEL_LONG_MODE_CLIP);
    lv_obj_set_width(s_station, s_station_width);
    ESP_LOGI(
        TAG,
        "station title characters=%zu visible=%zu width=%" PRId32
        " marquee=%s",
        total_characters,
        visible_characters,
        s_station_width,
        needs_marquee ? "true" : "false");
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
    case UI_LAST_INPUT_EVENT_BUTTON_LONG_PRESS:
        return "pressão longa";
    case UI_LAST_INPUT_EVENT_NONE:
    default:
        return "aguardando entrada";
    }
}

static const char *wifi_state_name(ui_wifi_state_t state)
{
    switch (state) {
    case UI_WIFI_STATE_NO_CONFIGURATION:
        return "SEM CONFIGURACAO";
    case UI_WIFI_STATE_SCANNING:
        return "PROCURANDO REDE";
    case UI_WIFI_STATE_CONNECTING:
        return "CONECTANDO";
    case UI_WIFI_STATE_CONNECTED:
        return "CONECTADO";
    case UI_WIFI_STATE_AUTHENTICATION_FAILED:
        return "FALHA DE AUTENTICACAO";
    case UI_WIFI_STATE_AP_UNAVAILABLE:
        return "REDE INDISPONIVEL";
    case UI_WIFI_STATE_DISCONNECTED:
        return "DESCONECTADO";
    case UI_WIFI_STATE_RECONNECTING:
        return "RECONECTANDO";
    case UI_WIFI_STATE_ERROR:
        return "ERRO";
    case UI_WIFI_STATE_UNAVAILABLE:
    default:
        return "INDISPONIVEL";
    }
}

static lv_color_t wifi_state_color(ui_wifi_state_t state)
{
    switch (state) {
    case UI_WIFI_STATE_CONNECTED:
        return lv_color_hex(0x4DFF88);
    case UI_WIFI_STATE_CONNECTING:
    case UI_WIFI_STATE_SCANNING:
    case UI_WIFI_STATE_RECONNECTING:
        return lv_color_hex(0xFFD166);
    case UI_WIFI_STATE_NO_CONFIGURATION:
    case UI_WIFI_STATE_AUTHENTICATION_FAILED:
    case UI_WIFI_STATE_AP_UNAVAILABLE:
    case UI_WIFI_STATE_DISCONNECTED:
    case UI_WIFI_STATE_ERROR:
        return lv_color_hex(0xFF5C5C);
    case UI_WIFI_STATE_UNAVAILABLE:
    default:
        return lv_color_hex(0x9CBBD0);
    }
}

static lv_obj_t *create_icon_container(
    lv_obj_t *parent,
    int32_t x,
    int32_t y,
    int32_t width,
    int32_t height)
{
    lv_obj_t *icon = lv_obj_create(parent);
    lv_obj_remove_style_all(icon);
    lv_obj_set_size(icon, width, height);
    lv_obj_set_pos(icon, x, y);
    return icon;
}

static void create_temperature_icon(
    lv_obj_t *parent,
    int32_t x,
    int32_t y,
    int32_t width,
    int32_t height)
{
    const int32_t bulb_size = width >= 20 ? 16 : 10;
    const int32_t stem_width = width >= 20 ? 6 : 4;
    const int32_t stem_height = height - bulb_size / 2;
    lv_obj_t *icon = create_icon_container(parent, x, y, width, height);

    lv_obj_t *stem = lv_obj_create(icon);
    lv_obj_remove_style_all(stem);
    lv_obj_set_size(stem, stem_width, stem_height);
    lv_obj_set_style_bg_color(stem, lv_color_hex(0xFFB52E), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(stem, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_radius(stem, stem_width / 2, LV_PART_MAIN);
    lv_obj_align(stem, LV_ALIGN_TOP_MID, 0, 0);

    lv_obj_t *bulb = lv_obj_create(icon);
    lv_obj_remove_style_all(bulb);
    lv_obj_set_size(bulb, bulb_size, bulb_size);
    lv_obj_set_style_bg_color(bulb, lv_color_hex(0xFF5A45), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(bulb, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_radius(bulb, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_align(bulb, LV_ALIGN_BOTTOM_MID, 0, 0);
}

static void create_pressure_icon(
    lv_obj_t *parent,
    int32_t x,
    int32_t y,
    int32_t size)
{
    const int32_t arc_width = size >= 24 ? 3 : 2;
    const int32_t knob_size = size >= 24 ? 6 : 4;
    lv_obj_t *icon = create_icon_container(parent, x, y, size, size);
    lv_obj_t *gauge = lv_arc_create(icon);
    lv_obj_remove_style_all(gauge);
    lv_obj_set_size(gauge, size, size);
    lv_obj_center(gauge);
    lv_obj_set_style_arc_width(gauge, arc_width, LV_PART_MAIN);
    lv_obj_set_style_arc_color(gauge, lv_color_hex(0x31566B), LV_PART_MAIN);
    lv_obj_set_style_arc_opa(gauge, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_arc_width(gauge, arc_width, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(gauge, lv_color_hex(0x4CD7FF), LV_PART_INDICATOR);
    lv_obj_set_style_arc_opa(gauge, LV_OPA_COVER, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(gauge, lv_color_hex(0xFFD166), LV_PART_KNOB);
    lv_obj_set_style_bg_opa(gauge, LV_OPA_COVER, LV_PART_KNOB);
    lv_obj_set_style_radius(gauge, LV_RADIUS_CIRCLE, LV_PART_KNOB);
    lv_obj_set_style_width(gauge, knob_size, LV_PART_KNOB);
    lv_obj_set_style_height(gauge, knob_size, LV_PART_KNOB);
    lv_arc_set_bg_angles(gauge, 135, 405);
    lv_arc_set_angles(gauge, 135, 300);
}

static void format_environmental_values(
    const ui_environmental_state_t *environmental,
    char *temperature,
    size_t temperature_size,
    char *pressure,
    size_t pressure_size)
{
    if (environmental != NULL && environmental->valid) {
        snprintf(
            temperature,
            temperature_size,
            "%.1fC",
            (double)environmental->temperature_c);
        for (char *cursor = temperature; *cursor != '\0'; ++cursor) {
            if (*cursor == '.') {
                *cursor = ',';
            }
        }
        snprintf(
            pressure,
            pressure_size,
            "%.0fhPa",
            (double)environmental->pressure_hpa);
    } else {
        snprintf(temperature, temperature_size, "--,-C");
        snprintf(pressure, pressure_size, "---hPa");
    }
}

static void update_environmental_header(
    const ui_environmental_state_t *environmental)
{
    char temperature[sizeof(s_environment_temperature_text)];
    char pressure[sizeof(s_environment_pressure_text)];
    format_environmental_values(
        environmental,
        temperature,
        sizeof(temperature),
        pressure,
        sizeof(pressure));

    if (!s_environment_header_initialized ||
        strcmp(s_environment_temperature_text, temperature) != 0) {
        snprintf(
            s_environment_temperature_text,
            sizeof(s_environment_temperature_text),
            "%s",
            temperature);
        lv_label_set_text(s_environment_temperature, s_environment_temperature_text);
    }
    if (!s_environment_header_initialized ||
        strcmp(s_environment_pressure_text, pressure) != 0) {
        snprintf(
            s_environment_pressure_text,
            sizeof(s_environment_pressure_text),
            "%s",
            pressure);
        lv_label_set_text(s_environment_pressure, s_environment_pressure_text);
    }
    s_environment_header_initialized = true;
}

static void update_standby_environment(
    const ui_environmental_state_t *environmental)
{
    if (s_standby_temperature == NULL ||
        s_standby_pressure == NULL) {
        return;
    }

    format_environmental_values(
        environmental,
        s_standby_temperature_text,
        sizeof(s_standby_temperature_text),
        s_standby_pressure_text,
        sizeof(s_standby_pressure_text));
    if (!s_standby_environment_initialized ||
        strcmp(
            lv_label_get_text(s_standby_temperature),
            s_standby_temperature_text) != 0) {
        lv_label_set_text(
            s_standby_temperature,
            s_standby_temperature_text);
    }
    if (!s_standby_environment_initialized ||
        strcmp(
            lv_label_get_text(s_standby_pressure),
            s_standby_pressure_text) != 0) {
        lv_label_set_text(
            s_standby_pressure,
            s_standby_pressure_text);
    }
    s_standby_environment_initialized = true;
}

static const char *audio_state_name(ui_audio_state_t state);

static void format_wifi_ssid(
    char *destination,
    size_t capacity,
    const ui_wifi_diagnostic_state_t *wifi)
{
    if (destination == NULL || capacity == 0U || wifi == NULL ||
        !wifi->ssid_valid || wifi->ssid_len == 0U) {
        if (destination != NULL && capacity > 0U) {
            snprintf(destination, capacity, "nao identificado");
        }
        return;
    }

    size_t length = wifi->ssid_len;
    if (length >= capacity) {
        length = capacity - 1U;
    }
    for (size_t index = 0U; index < length; ++index) {
        const uint8_t character = wifi->ssid[index];
        destination[index] =
            character >= 0x20U && character <= 0x7EU
                ? (char)character
                : '?';
    }
    destination[length] = '\0';
}

static void update_encoder_screen(const ui_diagnostic_state_t *state)
{
    char text[192];
    lv_label_set_text(s_section_title, "DIAGNOSTICO DO ENCODER");
    lv_label_set_text(s_station, "Teste de entrada");
    s_station_title_initialized = false;
    lv_label_set_text(s_state, "Gire ou pressione o botao");
    lv_obj_set_style_text_color(
        s_state,
        lv_color_hex(0x00D9FF),
        LV_PART_MAIN);
    snprintf(
        text,
        sizeof(text),
         "Gire: troca tela | clique: acao\n"
        "Reproducao: %s\n"
        "Ultimo: %s\n"
        "CW:%" PRIu32 " CCW:%" PRIu32 " clique:%" PRIu32 " ovf:%" PRIu32,
        audio_state_name(state->audio.state),
        last_event_name(state->last_event),
        state->rotate_cw_count,
        state->rotate_ccw_count,
        state->button_click_count,
        state->central_queue_overflow_count);
    lv_label_set_text(s_diagnostic_data, text);
    lv_obj_set_style_text_color(
        s_diagnostic_data,
        lv_color_hex(0xF4F8FC),
        LV_PART_MAIN);
}

static void update_wifi_screen(const ui_diagnostic_state_t *state)
{
    char ssid[UI_WIFI_SSID_MAX_LEN + 1U];
    char rssi[24];
    char ip[24];
    char text[192];
    const ui_wifi_diagnostic_state_t *wifi = &state->wifi;
    const lv_color_t status_color = wifi_state_color(wifi->state);

    format_wifi_ssid(ssid, sizeof(ssid), wifi);
    lv_label_set_text(s_section_title, "DIAGNOSTICO WI-FI");
    lv_label_set_text(s_station, ssid);
    s_station_title_initialized = false;
    lv_label_set_text(s_state, wifi_state_name(wifi->state));
    lv_obj_set_style_text_color(s_state, status_color, LV_PART_MAIN);

    if (wifi->rssi_valid) {
        snprintf(rssi, sizeof(rssi), "%d dBm", (int)wifi->rssi);
    } else {
        snprintf(rssi, sizeof(rssi), "nao disponivel");
    }
    if (wifi->ipv4_valid && wifi->ipv4_ready) {
        snprintf(
            ip,
            sizeof(ip),
            "%u.%u.%u.%u",
            (unsigned)wifi->ipv4[0],
            (unsigned)wifi->ipv4[1],
            (unsigned)wifi->ipv4[2],
            (unsigned)wifi->ipv4[3]);
    } else {
        snprintf(ip, sizeof(ip), "aguardando");
    }
    snprintf(
        text,
        sizeof(text),
        "Rede: %s\n"
        "RSSI: %s\n"
        "IP: %s",
        ssid,
        rssi,
        ip);
    lv_label_set_text(s_diagnostic_data, text);
    lv_obj_set_style_text_color(
        s_diagnostic_data,
        status_color,
        LV_PART_MAIN);
}

static const char *audio_state_name(ui_audio_state_t state)
{
    switch (state) {
    case UI_AUDIO_STATE_STANDBY:
        return "Aguardando reprodução";
    case UI_AUDIO_STATE_INITIALIZING:
        return "INICIALIZANDO";
    case UI_AUDIO_STATE_CONNECTING:
        return "Conectando...";
    case UI_AUDIO_STATE_BUFFERING:
        return "Preparando reprodução...";
    case UI_AUDIO_STATE_READY:
        return "PRONTO";
    case UI_AUDIO_STATE_RUNNING:
        return "REPRODUZINDO";
    case UI_AUDIO_STATE_STOPPING:
        return "Encerrando reprodução...";
    case UI_AUDIO_STATE_ERROR:
        return "ERRO";
    case UI_AUDIO_STATE_STOPPED:
        return "PARADO";
    case UI_AUDIO_STATE_UNAVAILABLE:
    default:
        return "INDISPONIVEL";
    }
}

static const char *audio_error_description(esp_err_t error)
{
    switch (error) {
    case ESP_ERR_NO_MEM:
        return "memória insuficiente";
    case ESP_ERR_TIMEOUT:
        return "tempo limite excedido";
    case ESP_ERR_INVALID_STATE:
        return "estado inválido";
    case ESP_ERR_INVALID_RESPONSE:
        return "resposta inválida";
    case ESP_ERR_INVALID_SIZE:
        return "tamanho inválido";
    default:
        return "falha no streaming";
    }
}

static const char *audio_codec_name(ui_audio_codec_t codec)
{
    switch (codec) {
    case UI_AUDIO_CODEC_AAC:
        return "AAC";
    case UI_AUDIO_CODEC_UNKNOWN:
    default:
        return "indisponivel";
    }
}

static const char *audio_pattern_name(ui_audio_pattern_t pattern)
{
    switch (pattern) {
    case UI_AUDIO_PATTERN_LEFT_ONLY:
        return "LEFT ONLY";
    case UI_AUDIO_PATTERN_RIGHT_ONLY:
        return "RIGHT ONLY";
    case UI_AUDIO_PATTERN_STEREO:
        return "STEREO";
    case UI_AUDIO_PATTERN_SILENCE:
    default:
        return "SILENCIO";
    }
}

static lv_color_t audio_state_color(ui_audio_state_t state)
{
    switch (state) {
    case UI_AUDIO_STATE_STANDBY:
        return lv_color_hex(0xB26BFF);
    case UI_AUDIO_STATE_READY:
        return lv_color_hex(0x4DFF88);
    case UI_AUDIO_STATE_INITIALIZING:
    case UI_AUDIO_STATE_CONNECTING:
    case UI_AUDIO_STATE_BUFFERING:
    case UI_AUDIO_STATE_STOPPING:
        return lv_color_hex(0xFFD166);
    case UI_AUDIO_STATE_RUNNING:
        return lv_color_hex(0x4DFF88);
    case UI_AUDIO_STATE_ERROR:
        return lv_color_hex(0xFF5C5C);
    case UI_AUDIO_STATE_STOPPED:
    case UI_AUDIO_STATE_UNAVAILABLE:
    default:
        return lv_color_hex(0x9CBBD0);
    }
}

static bool audio_state_shows_playback_data(ui_audio_state_t state)
{
    return state == UI_AUDIO_STATE_CONNECTING ||
           state == UI_AUDIO_STATE_BUFFERING ||
           state == UI_AUDIO_STATE_RUNNING ||
           state == UI_AUDIO_STATE_ERROR;
}

static void update_audio_screen(
    const ui_diagnostic_state_t *state,
    bool refresh_bitrate)
{
    const ui_audio_diagnostic_state_t *audio = &state->audio;
    char text[192];
    const lv_color_t status_color = audio_state_color(audio->state);

    lv_label_set_text(
        s_section_title,
        audio->diagnostic_mode ? "TESTE DE AUDIO I2S" : "REPRODUCAO");
    if (audio->diagnostic_mode) {
        lv_label_set_long_mode(s_station, LV_LABEL_LONG_MODE_CLIP);
        lv_obj_set_width(s_station, s_station_width);
        lv_label_set_text(s_station, audio_pattern_name(audio->pattern));
        s_station_title_initialized = false;
    } else {
        update_station_title(audio);
    }
    lv_label_set_text(s_state, audio_state_name(audio->state));
    lv_obj_set_style_text_color(s_state, status_color, LV_PART_MAIN);

    if (!audio->available) {
        snprintf(
            text,
            sizeof(text),
            "Modo diagnostico desabilitado\n"
            "Ative CONFIG_YZ_AUDIO_I2S_DIAGNOSTIC\n"
            "e recompile o firmware");
    } else if (!audio->diagnostic_mode) {
        if (!audio_state_shows_playback_data(audio->state)) {
            lv_label_set_text(s_diagnostic_data, "");
            lv_obj_set_style_text_color(
                s_diagnostic_data,
                status_color,
                LV_PART_MAIN);
            return;
        }
        const bool bitrate_available =
            audio->format_valid && audio->audio_bitrate_bps > 0U;
        if (!s_audio_bitrate_initialized ||
            refresh_bitrate ||
            bitrate_available != s_audio_bitrate_available) {
            char next_bitrate[sizeof(s_audio_bitrate)];
            if (bitrate_available) {
                snprintf(
                    next_bitrate,
                    sizeof(next_bitrate),
                    "%lu.%02lu kbps",
                    (unsigned long)(audio->audio_bitrate_bps / 1000U),
                    (unsigned long)((audio->audio_bitrate_bps % 1000U) / 10U));
            } else {
                snprintf(
                    next_bitrate,
                    sizeof(next_bitrate),
                    "indisponivel");
            }
            if (!s_audio_bitrate_initialized ||
                strcmp(s_audio_bitrate, next_bitrate) != 0) {
                snprintf(
                    s_audio_bitrate,
                    sizeof(s_audio_bitrate),
                    "%s",
                    next_bitrate);
            }
            s_audio_bitrate_initialized = true;
            s_audio_bitrate_available = bitrate_available;
        }
        if (audio->state == UI_AUDIO_STATE_ERROR) {
            const esp_err_t error = (esp_err_t)audio->last_error;
            const esp_err_t display_error =
                error == ESP_OK ? ESP_FAIL : error;
            snprintf(
                text,
                sizeof(text),
                "Codec: %s %lu Hz %u ch\n"
                "Bitrate: %s\n"
                "Clique para reconectar\n"
                "Erro: %s (%s)",
                audio->format_valid
                    ? audio_codec_name(audio->codec)
                    : "indisponivel",
                (unsigned long)audio->audio_sample_rate_hz,
                (unsigned)audio->audio_channels,
                s_audio_bitrate,
                audio_error_description(display_error),
                esp_err_to_name(display_error));
        } else {
            snprintf(
                text,
                sizeof(text),
                "Codec: %s %lu Hz %u ch\n"
                "Bitrate: %s\n"
                "Clique para alternar\n"
                "Estado: %s",
                audio->format_valid
                    ? audio_codec_name(audio->codec)
                    : "indisponivel",
                (unsigned long)audio->audio_sample_rate_hz,
                (unsigned)audio->audio_channels,
                s_audio_bitrate,
                audio_state_name(audio->state));
        }
    } else {
        snprintf(
            text,
            sizeof(text),
            "L:%s R:%s %lu Hz PCM:%lu/%lu bits\n"
            "DMA:%lu x %lu frames\n"
            "Frames enviados:%" PRIu64 "\n"
            "Escritas:%" PRIu64 " falhas:%" PRIu64 "\n"
            "Timeouts:%" PRIu64 " tempo:%" PRIu32 "s E:%s",
            audio->left_active ? "ON" : "OFF",
            audio->right_active ? "ON" : "OFF",
            (unsigned long)audio->sample_rate_hz,
            (unsigned long)audio->data_bit_width,
            (unsigned long)audio->slot_bit_width,
            (unsigned long)audio->dma_desc_num,
            (unsigned long)audio->dma_frame_num,
            audio->frames_sent,
            audio->write_calls,
            audio->write_failures,
            audio->write_timeouts,
            audio->runtime_ms / 1000U,
            esp_err_to_name((esp_err_t)audio->last_error));
    }
    lv_label_set_text(s_diagnostic_data, text);
    lv_obj_set_style_text_color(
        s_diagnostic_data,
        status_color,
        LV_PART_MAIN);
}

static ui_command_t update_screen_from_input(
    const ui_diagnostic_state_t *state)
{
    const uint32_t screen_count =
        state->audio.available ? 4U : 3U;

    if (!s_screen_input_initialized) {
        s_screen_input_initialized = true;
        s_previous_screen_rotation_cw_count = state->rotate_cw_count;
        s_previous_screen_rotation_ccw_count =
            state->rotate_ccw_count;
    }

    if (s_screen == UI_SCREEN_DISCOVERY) {
        update_discovery_input(state);
        s_previous_screen_rotation_cw_count = state->rotate_cw_count;
        s_previous_screen_rotation_ccw_count =
            state->rotate_ccw_count;
        s_previous_button_click_count = state->button_click_count;
        return UI_COMMAND_NONE;
    }

    if ((uint32_t)s_screen >= screen_count) {
        s_screen = UI_SCREEN_ENCODER;
    }

    const uint32_t cw_delta =
        state->rotate_cw_count - s_previous_screen_rotation_cw_count;
    const uint32_t ccw_delta =
        state->rotate_ccw_count - s_previous_screen_rotation_ccw_count;
    s_previous_screen_rotation_cw_count = state->rotate_cw_count;
    s_previous_screen_rotation_ccw_count = state->rotate_ccw_count;
    for (uint32_t index = 0U; index < cw_delta; ++index) {
        s_screen = (ui_screen_t)(
            ((uint32_t)s_screen + 1U) % screen_count);
        if (s_screen == UI_SCREEN_DISCOVERY) {
            s_discovery_initialized = false;
            s_discovery_selected = 0U;
            s_discovery_action = 0U;
            s_previous_discovery_rotation_cw_count =
                state->rotate_cw_count;
            s_previous_discovery_rotation_ccw_count =
                state->rotate_ccw_count;
            s_previous_discovery_button_click_count =
                state->button_click_count;
            s_previous_discovery_long_press_count =
                state->button_long_press_count;
        }
    }
    for (uint32_t index = 0U; index < ccw_delta; ++index) {
        s_screen = (ui_screen_t)(
            s_screen == UI_SCREEN_ENCODER
                ? screen_count - 1U
                : (uint32_t)s_screen - 1U);
        if (s_screen == UI_SCREEN_DISCOVERY) {
            s_discovery_initialized = false;
            s_discovery_selected = 0U;
            s_discovery_action = 0U;
            s_previous_discovery_rotation_cw_count =
                state->rotate_cw_count;
            s_previous_discovery_rotation_ccw_count =
                state->rotate_ccw_count;
            s_previous_discovery_button_click_count =
                state->button_click_count;
            s_previous_discovery_long_press_count =
                state->button_long_press_count;
        }
    }

    const bool button_click =
        state->button_click_count != s_previous_button_click_count;
    s_previous_button_click_count = state->button_click_count;

    if (!button_click || s_screen != UI_SCREEN_AUDIO) {
        return UI_COMMAND_NONE;
    }
    if (state->audio.diagnostic_mode) {
        return UI_COMMAND_AUDIO_TEST_TOGGLE;
    }

    switch (state->audio.state) {
    case UI_AUDIO_STATE_STANDBY:
    case UI_AUDIO_STATE_ERROR:
        return UI_COMMAND_AUDIO_PLAY;
    case UI_AUDIO_STATE_CONNECTING:
    case UI_AUDIO_STATE_BUFFERING:
    case UI_AUDIO_STATE_RUNNING:
        return UI_COMMAND_AUDIO_STOP;
    case UI_AUDIO_STATE_STOPPING:
    default:
        return UI_COMMAND_NONE;
    }
}

static ui_command_t update_diagnostic_data(
    const ui_diagnostic_state_t *state,
    bool refresh_bitrate)
{
    const ui_screen_t previous_screen = s_screen;
    const ui_command_t command = update_screen_from_input(state);
    if (s_screen == UI_SCREEN_WIFI) {
        update_wifi_screen(state);
    } else if (s_screen == UI_SCREEN_AUDIO) {
        update_audio_screen(
            state,
            refresh_bitrate || previous_screen != UI_SCREEN_AUDIO);
    } else if (s_screen == UI_SCREEN_DISCOVERY) {
        update_discovery_screen(&state->discovery);
    } else {
        update_encoder_screen(state);
    }
    return command;
}

static esp_err_t create_main_screen(void)
{
    lv_obj_t *screen = lv_screen_active();
    s_normal_screen = screen;
    lv_obj_set_style_bg_color(screen, lv_color_hex(0x04101D), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, LV_PART_MAIN);

    s_clock = lv_label_create(screen);
    s_clock_colon = lv_label_create(screen);
    s_clock_minutes = lv_label_create(screen);
    lv_label_set_text(s_clock, "--");
    lv_label_set_text(s_clock_colon, ":");
    lv_label_set_text(s_clock_minutes, "--");
    set_label_style(
        s_clock,
        &yz_font_dejavu_sans_bold_11,
        lv_color_hex(0xFFFFFF));
    set_label_style(
        s_clock_colon,
        &yz_font_dejavu_sans_bold_11,
        lv_color_hex(0xFFFFFF));
    set_label_style(
        s_clock_minutes,
        &yz_font_dejavu_sans_bold_11,
        lv_color_hex(0xFFFFFF));
    lv_label_set_long_mode(s_clock, LV_LABEL_LONG_MODE_CLIP);
    lv_label_set_long_mode(s_clock_colon, LV_LABEL_LONG_MODE_CLIP);
    lv_label_set_long_mode(s_clock_minutes, LV_LABEL_LONG_MODE_CLIP);
    lv_obj_set_width(s_clock, 43);
    lv_obj_set_width(
        s_clock_colon,
        font_text_width(&yz_font_dejavu_sans_bold_11, ":"));
    lv_obj_set_width(
        s_clock_minutes,
        font_text_width(&yz_font_dejavu_sans_bold_11, "00"));
    lv_obj_set_style_text_align(
        s_clock,
        LV_TEXT_ALIGN_LEFT,
        LV_PART_MAIN);
    lv_obj_set_style_text_align(
        s_clock_colon,
        LV_TEXT_ALIGN_LEFT,
        LV_PART_MAIN);
    lv_obj_set_style_text_align(
        s_clock_minutes,
        LV_TEXT_ALIGN_LEFT,
        LV_PART_MAIN);
    lv_obj_align(s_clock, LV_ALIGN_TOP_LEFT, 2, 5);
    lv_obj_align(
        s_clock_colon,
        LV_ALIGN_TOP_LEFT,
        2 + font_text_width(&yz_font_dejavu_sans_bold_11, "00"),
        5);
    lv_obj_align(
        s_clock_minutes,
        LV_ALIGN_TOP_LEFT,
        2 + font_text_width(&yz_font_dejavu_sans_bold_11, "00:"),
        5);

    lv_obj_t *header = lv_label_create(screen);
    lv_label_set_text(header, "YZ INTERNET RADIO");
    set_label_style(header, &yz_font_dejavu_sans_bold_11, lv_color_hex(0x00D9FF));
    lv_label_set_long_mode(header, LV_LABEL_LONG_MODE_CLIP);
    lv_obj_set_width(header, 126);
    lv_obj_set_style_text_align(
        header,
        LV_TEXT_ALIGN_LEFT,
        LV_PART_MAIN);
    lv_obj_align(header, LV_ALIGN_TOP_LEFT, 48, 5);
    lv_obj_update_layout(screen);
    const int32_t clock_right =
        lv_obj_get_x(s_clock) + lv_obj_get_width(s_clock);
    const int32_t header_left =
        lv_obj_get_x(header);
    if (clock_right > header_left) {
        ESP_LOGE(
            TAG,
            "header clock/title overlap: clock_right=%" PRId32
            " title_left=%" PRId32,
            clock_right,
            header_left);
        return ESP_ERR_INVALID_SIZE;
    }

    create_temperature_icon(screen, 177, 5, 14, 16);
    s_environment_temperature = lv_label_create(screen);
    set_label_style(
        s_environment_temperature,
        &yz_font_dejavu_sans_bold_11,
        lv_color_hex(0xFFD166));
    lv_label_set_long_mode(s_environment_temperature, LV_LABEL_LONG_MODE_CLIP);
    lv_obj_set_width(s_environment_temperature, 44);
    lv_obj_set_style_text_align(
        s_environment_temperature,
        LV_TEXT_ALIGN_LEFT,
        LV_PART_MAIN);
    lv_obj_align(s_environment_temperature, LV_ALIGN_TOP_LEFT, 193, 5);

    create_pressure_icon(screen, 240, 5, 16);
    s_environment_pressure = lv_label_create(screen);
    set_label_style(
        s_environment_pressure,
        &yz_font_dejavu_sans_bold_11,
        lv_color_hex(0x4CD7FF));
    lv_label_set_long_mode(s_environment_pressure, LV_LABEL_LONG_MODE_CLIP);
    lv_obj_set_width(s_environment_pressure, 60);
    lv_obj_set_style_text_align(
        s_environment_pressure,
        LV_TEXT_ALIGN_LEFT,
        LV_PART_MAIN);
    lv_obj_align(s_environment_pressure, LV_ALIGN_TOP_LEFT, 258, 5);

    lv_obj_update_layout(screen);
    const int32_t header_right =
        lv_obj_get_x(header) + lv_obj_get_width(header);
    const int32_t pressure_right =
        lv_obj_get_x(s_environment_pressure) +
        lv_obj_get_width(s_environment_pressure);
    if (header_right > 174 || pressure_right > 318) {
        ESP_LOGE(
            TAG,
            "header does not fit: title_right=%" PRId32
            " pressure_right=%" PRId32,
            header_right,
            pressure_right);
        return ESP_ERR_INVALID_SIZE;
    }
    lv_label_set_text(s_environment_temperature, "--,-C");
    lv_label_set_text(s_environment_pressure, "---hPa");
    s_environment_header_initialized = false;

    lv_obj_t *header_rule = lv_obj_create(screen);
    lv_obj_remove_style_all(header_rule);
    lv_obj_set_size(header_rule, 304, 1);
    lv_obj_set_style_bg_color(header_rule, lv_color_hex(0x27729A), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(header_rule, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_align(header_rule, LV_ALIGN_TOP_MID, 0, 25);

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
    set_label_style(station, &yz_font_liberation_sans_bold_28, lv_color_hex(0xF4F8FC));
    lv_label_set_long_mode(station, LV_LABEL_LONG_MODE_CLIP);
    lv_obj_update_layout(card);
    s_station_width = lv_obj_get_content_width(card);
    if (s_station_width <= 0) {
        s_station_width = 286;
        ESP_LOGW(
            TAG,
            "station content width unavailable; using fallback width=%" PRId32,
            s_station_width);
    }
    lv_obj_set_width(station, s_station_width);
    lv_obj_align(station, LV_ALIGN_CENTER, 0, 3);

    lv_obj_t *state = lv_label_create(card);
    lv_label_set_text(state, "Aguardando reprodução");
    set_label_style(
        state,
        &yz_font_liberation_sans_bold_italic_18,
        lv_color_hex(0xB26BFF));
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
    s_section_title = section_title;
    s_station = station;
    s_state = state;

    s_discovery_panel = lv_obj_create(screen);
    lv_obj_remove_style_all(s_discovery_panel);
    lv_obj_set_size(
        s_discovery_panel,
        DISPLAY_WIDTH,
        DISPLAY_HEIGHT - 27);
    lv_obj_set_pos(s_discovery_panel, 0, 27);
    lv_obj_set_style_bg_color(
        s_discovery_panel,
        lv_color_hex(0x04101D),
        LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_discovery_panel, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_scrollable(s_discovery_panel, false);

    s_discovery_title = lv_label_create(s_discovery_panel);
    set_label_style(
        s_discovery_title,
        &yz_font_liberation_sans_regular_16,
        lv_color_hex(0x00D9FF));
    lv_obj_set_width(s_discovery_title, 304);
    lv_obj_align(s_discovery_title, LV_ALIGN_TOP_MID, 0, 4);

    s_discovery_query = lv_label_create(s_discovery_panel);
    set_label_style(
        s_discovery_query,
        &yz_font_dejavu_sans_bold_11,
        lv_color_hex(0x9CBBD0));
    lv_label_set_long_mode(s_discovery_query, LV_LABEL_LONG_MODE_CLIP);
    lv_obj_set_width(s_discovery_query, 304);
    lv_obj_align(s_discovery_query, LV_ALIGN_TOP_MID, 0, 28);

    for (size_t index = 0U;
         index < UI_DISCOVERY_VISIBLE_RESULTS;
         ++index) {
        s_discovery_rows[index] = lv_label_create(s_discovery_panel);
        set_label_style(
            s_discovery_rows[index],
            &yz_font_dejavu_sans_bold_11,
            lv_color_hex(0xFFD166));
        lv_label_set_long_mode(
            s_discovery_rows[index],
            LV_LABEL_LONG_MODE_CLIP);
        lv_obj_set_width(s_discovery_rows[index], 304);
        lv_obj_set_height(s_discovery_rows[index], 32);
        lv_obj_set_style_text_align(
            s_discovery_rows[index],
            LV_TEXT_ALIGN_LEFT,
            LV_PART_MAIN);
        lv_obj_align(
            s_discovery_rows[index],
            LV_ALIGN_TOP_MID,
            0,
            53 + (int32_t)index * 34);
    }

    s_discovery_status = lv_label_create(s_discovery_panel);
    set_label_style(
        s_discovery_status,
        &yz_font_dejavu_sans_bold_11,
        lv_color_hex(0xF4F8FC));
    lv_obj_set_width(s_discovery_status, 304);
    lv_obj_align(s_discovery_status, LV_ALIGN_BOTTOM_MID, 0, -31);

    s_discovery_footer = lv_label_create(s_discovery_panel);
    set_label_style(
        s_discovery_footer,
        &yz_font_dejavu_sans_bold_11,
        lv_color_hex(0x9CBBD0));
    lv_obj_set_width(s_discovery_footer, 304);
    lv_obj_align(s_discovery_footer, LV_ALIGN_BOTTOM_MID, 0, -5);
    lv_label_set_text(s_discovery_title, "DESCOBRIR EMISSORAS");
    lv_label_set_text(s_discovery_query, "");
    lv_label_set_text(s_discovery_status, "");
    lv_label_set_text(s_discovery_footer, "");
    discovery_set_visible(false);

    s_shutdown_panel = lv_obj_create(NULL);
    lv_obj_remove_style_all(s_shutdown_panel);
    lv_obj_set_size(s_shutdown_panel, DISPLAY_WIDTH, DISPLAY_HEIGHT);
    lv_obj_set_style_bg_color(
        s_shutdown_panel,
        lv_color_hex(0x04101D),
        LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_shutdown_panel, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_scrollable(s_shutdown_panel, false);

    s_shutdown_animation_view = lv_obj_create(s_shutdown_panel);
    lv_obj_remove_style_all(s_shutdown_animation_view);
    lv_obj_set_size(
        s_shutdown_animation_view,
        DISPLAY_WIDTH,
        DISPLAY_HEIGHT);
    lv_obj_set_style_bg_color(
        s_shutdown_animation_view,
        lv_color_hex(0x04101D),
        LV_PART_MAIN);
    lv_obj_set_style_bg_opa(
        s_shutdown_animation_view,
        LV_OPA_COVER,
        LV_PART_MAIN);
    lv_obj_set_scrollable(s_shutdown_animation_view, false);

    s_standby_screen = lv_obj_create(NULL);
    s_shutdown_standby_view = s_standby_screen;
    lv_obj_remove_style_all(s_standby_screen);
    lv_obj_set_size(
        s_standby_screen,
        DISPLAY_WIDTH,
        DISPLAY_HEIGHT);
    lv_obj_set_style_bg_color(
        s_standby_screen,
        lv_color_hex(0x04101D),
        LV_PART_MAIN);
    lv_obj_set_style_bg_opa(
        s_standby_screen,
        LV_OPA_COVER,
        LV_PART_MAIN);
    lv_obj_set_scrollable(s_standby_screen, false);
    lv_obj_add_event_cb(
        s_standby_screen,
        standby_screen_loaded_cb,
        LV_EVENT_SCREEN_LOADED,
        NULL);

    s_shutdown_title = lv_label_create(s_shutdown_animation_view);
    set_label_style(
        s_shutdown_title,
        &yz_font_liberation_sans_bold_28,
        lv_color_hex(0xF4F8FC));
    lv_obj_set_width(s_shutdown_title, 304);
    lv_obj_align(s_shutdown_title, LV_ALIGN_TOP_MID, 0, 174);

    for (size_t index = 0;
         index < sizeof(s_signal_bars) / sizeof(s_signal_bars[0]);
         ++index) {
        s_signal_bars[index] = lv_obj_create(s_shutdown_animation_view);
        lv_obj_remove_style_all(s_signal_bars[index]);
        lv_obj_set_style_radius(
            s_signal_bars[index],
            6,
            LV_PART_MAIN);
        lv_obj_set_style_border_width(
            s_signal_bars[index],
            0,
            LV_PART_MAIN);
        lv_obj_set_style_shadow_width(
            s_signal_bars[index],
            0,
            LV_PART_MAIN);
        lv_obj_set_style_bg_opa(
            s_signal_bars[index],
            LV_OPA_COVER,
            LV_PART_MAIN);
        lv_obj_set_size(s_signal_bars[index], 13, 18);
        lv_obj_set_pos(
            s_signal_bars[index],
            30 + (int32_t)index * 32,
            97);
        lv_obj_set_style_bg_color(
            s_signal_bars[index],
            index % 2U == 0U
                ? lv_color_hex(0x00D9FF)
                : lv_color_hex(0xB26BFF),
            LV_PART_MAIN);
    }

    s_standby_clock = lv_obj_create(s_shutdown_standby_view);
    lv_obj_remove_style_all(s_standby_clock);
    lv_obj_set_scrollable(s_standby_clock, false);
    s_standby_clock_hours = lv_label_create(s_standby_clock);
    s_standby_clock_colon = lv_label_create(s_standby_clock);
    s_standby_clock_minutes = lv_label_create(s_standby_clock);
    s_standby_date = lv_label_create(s_shutdown_standby_view);
    s_standby_year = lv_label_create(s_shutdown_standby_view);
    create_temperature_icon(s_shutdown_standby_view, 35, 198, 24, 28);
    s_standby_temperature = lv_label_create(s_shutdown_standby_view);
    s_standby_pressure = lv_label_create(s_shutdown_standby_view);
    create_pressure_icon(s_shutdown_standby_view, 165, 198, 28);
    configure_standby_layout();
    lv_label_set_text(s_standby_clock_hours, "--");
    lv_label_set_text(s_standby_clock_colon, ":");
    lv_label_set_text(s_standby_clock_minutes, "--");
    lv_label_set_text(s_standby_date, "DATA INDISPONÍVEL");
    lv_label_set_text(s_standby_year, "AGUARDANDO SNTP");
    lv_label_set_text(s_standby_temperature, "--,-C");
    lv_label_set_text(s_standby_pressure, "---hPa");
    s_standby_environment_initialized = false;
    set_mode_visibility(MAIN_UI_MODE_NORMAL);

    return ESP_OK;
}

static void diagnostic_task(void *context)
{
    (void)context;
    int64_t next_bitrate_refresh_us = 0;

    while (true) {
        static ui_diagnostic_state_t state;
        const int64_t now_us = esp_timer_get_time();
        const bool refresh_bitrate = now_us >= next_bitrate_refresh_us;
        const bool colon_visibility_changed =
            update_clock_colon_blink(now_us);
        main_ui_mode_t requested_mode;
        if (s_mode_queue != NULL &&
            xQueueReceive(s_mode_queue, &requested_mode, 0) == pdPASS) {
            if (requested_mode == MAIN_UI_MODE_SHUTDOWN_ANIMATION &&
                s_mode != MAIN_UI_MODE_SHUTDOWN_ANIMATION) {
                s_shutdown_started_us = now_us;
                s_shutdown_animation_notified = false;
            }
            s_mode = requested_mode;
            if (s_mode == MAIN_UI_MODE_NORMAL ||
                s_mode == MAIN_UI_MODE_STANDBY) {
                reset_clock_colon_blink(now_us);
                if (s_mode == MAIN_UI_MODE_NORMAL) {
                    s_clock_initialized = false;
                }
            }
            if (s_mode == MAIN_UI_MODE_STANDBY) {
                s_standby_presented_notified = false;
            }
            set_mode_visibility(s_mode);
            if (s_mode == MAIN_UI_MODE_SHUTDOWN_ANIMATION &&
                s_lifecycle_sink != NULL) {
                s_lifecycle_sink(
                    MAIN_UI_LIFECYCLE_PRESENTATION_STARTED,
                    s_lifecycle_context);
            }
            if (s_mode == MAIN_UI_MODE_STANDBY) {
                s_clock_initialized = false;
                s_standby_environment_initialized = false;
                configure_standby_layout();
            }
        }

        main_ui_clock_snapshot_t clock_snapshot = {
            .valid = false,
            .text = "--:--",
            .standby_text = "-- : --",
            .date_text = "DATA INDISPONÍVEL",
            .year_text = "AGUARDANDO SNTP",
        };
        bool refresh_clock = false;
        bool clock_snapshot_available = false;
        if (s_clock_provider != NULL) {
            if (s_clock_provider(
                    false,
                    &clock_snapshot,
                    s_clock_context) == ESP_OK) {
                clock_snapshot_available = true;
                refresh_clock =
                    !s_clock_initialized ||
                    clock_snapshot.generation != s_clock_generation ||
                    now_us >= s_clock_next_minute_monotonic_us ||
                    s_mode == MAIN_UI_MODE_STANDBY;
                if (refresh_clock) {
                    (void)s_clock_provider(
                        true,
                        &clock_snapshot,
                        s_clock_context);
                }
            }
        }
        if (s_diagnostic_provider(
                &state,
                s_diagnostic_provider_context) == ESP_OK) {
            if (s_discovery_provider != NULL &&
                s_screen == UI_SCREEN_DISCOVERY) {
                state.discovery.window_offset =
                    s_discovery_window_offset;
                (void)s_discovery_provider(
                    &state.discovery,
                    s_discovery_provider_context);
            }
            ui_command_t command = UI_COMMAND_NONE;
            if (lvgl_port_lock(100)) {
                if (clock_snapshot_available &&
                    s_clock != NULL &&
                    s_mode == MAIN_UI_MODE_NORMAL) {
                    if (refresh_clock) {
                        const char *normal_clock_text =
                            clock_snapshot.valid
                                ? clock_snapshot.text
                                : "--:--";
                        if (!s_clock_initialized ||
                            strcmp(s_clock_text, normal_clock_text) != 0) {
                            snprintf(
                                s_clock_text,
                                sizeof(s_clock_text),
                                "%s",
                                normal_clock_text);
                            update_split_clock_labels(
                                s_clock,
                                s_clock_minutes,
                                s_clock_text,
                                3U);
                        }
                        s_clock_initialized = true;
                        s_clock_generation = clock_snapshot.generation;
                        s_clock_next_minute_monotonic_us =
                            clock_snapshot.next_minute_monotonic_us;
                    }
                    if (refresh_clock || colon_visibility_changed) {
                        set_clock_colon_visibility(
                            s_clock_colon,
                            s_clock_colon_visible);
                    }
                }
                if (s_mode == MAIN_UI_MODE_SHUTDOWN_ANIMATION ||
                    s_mode == MAIN_UI_MODE_SHUTDOWN_ERROR) {
                    update_shutdown_visual(now_us);
                } else if (s_mode == MAIN_UI_MODE_STANDBY) {
                    update_standby_clock(
                        &clock_snapshot,
                        s_clock_colon_visible);
                    update_standby_environment(&state.environmental);
                } else {
                    discovery_set_visible(s_screen == UI_SCREEN_DISCOVERY);
                    update_environmental_header(&state.environmental);
                    command = update_diagnostic_data(&state, refresh_bitrate);
                }
                lvgl_port_unlock();
            }
            if (command != UI_COMMAND_NONE && s_command_sink != NULL) {
                (void)s_command_sink(
                    command,
                    s_command_context);
            }
            if (refresh_bitrate) {
                next_bitrate_refresh_us =
                    now_us + ((int64_t)MAIN_UI_BITRATE_UPDATE_PERIOD_MS * 1000);
            }
        }
        vTaskDelay(pdMS_TO_TICKS(MAIN_UI_DIAGNOSTIC_UPDATE_PERIOD_MS));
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
    return main_ui_start_with_provider_and_command(
        context,
        provider,
        provider_context,
        NULL,
        NULL);
}

esp_err_t main_ui_start_with_provider_and_command(
    void *context,
    main_ui_diagnostic_provider_t provider,
    void *provider_context,
    main_ui_command_sink_t command_sink,
    void *command_context)
{
    return main_ui_start_with_provider_and_command_and_clock(
        context,
        provider,
        provider_context,
        command_sink,
        command_context,
        NULL,
        NULL);
}

esp_err_t main_ui_start_with_provider_and_command_and_clock(
    void *context,
    main_ui_diagnostic_provider_t provider,
    void *provider_context,
    main_ui_command_sink_t command_sink,
    void *command_context,
    main_ui_clock_provider_t clock_provider,
    void *clock_context)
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
        .double_buffer = false,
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
    log_lvgl_buffer_capabilities(s_display);
    esp_err_t err = create_main_screen();
    lvgl_port_unlock();
    if (err == ESP_OK) {
        s_mode_queue = xQueueCreate(1U, sizeof(main_ui_mode_t));
        if (s_mode_queue == NULL) {
            ESP_LOGE(TAG, "main UI mode queue creation failed");
            return ESP_ERR_NO_MEM;
        }
        s_diagnostic_provider = provider;
        s_diagnostic_provider_context = provider_context;
        s_command_sink = command_sink;
        s_command_context = command_context;
        s_clock_provider = clock_provider;
        s_clock_context = clock_context;
        s_clock_initialized = false;
        s_clock_generation = 0;
        s_clock_next_minute_monotonic_us = 0;
        reset_clock_colon_blink(esp_timer_get_time());
        if (provider != NULL &&
            xTaskCreate(
                diagnostic_task,
                "ui_diagnostic",
                MAIN_UI_DIAGNOSTIC_TASK_STACK_SIZE,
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

esp_err_t main_ui_set_lifecycle_sink(
    main_ui_lifecycle_sink_t sink,
    void *context)
{
    if (s_display == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    s_lifecycle_sink = sink;
    s_lifecycle_context = context;
    return ESP_OK;
}

esp_err_t main_ui_set_discovery_provider(
    main_ui_discovery_provider_t provider,
    void *context)
{
    if (s_display == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    s_discovery_provider = provider;
    s_discovery_provider_context = context;
    return ESP_OK;
}

esp_err_t main_ui_set_discovery_command_sink(
    main_ui_discovery_command_sink_t sink,
    void *context)
{
    if (s_display == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    s_discovery_command_sink = sink;
    s_discovery_command_context = context;
    return ESP_OK;
}

bool main_ui_is_discovery_active(void)
{
    return s_screen == UI_SCREEN_DISCOVERY;
}

esp_err_t main_ui_request_mode(main_ui_mode_t mode)
{
    if (s_mode_queue == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    return xQueueOverwrite(s_mode_queue, &mode) == pdPASS
               ? ESP_OK
               : ESP_ERR_TIMEOUT;
}
