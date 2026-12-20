#include "application_controller.h"
#include "board_config.h"
#include "boot_splash.h"
#include "config_manager/config_manager.h"
#include "display_platform.h"
#include "encoder_driver.h"
#include "firmware_version.h"
#include "input_service.h"
#include "esp_check.h"
#include "esp_idf_version.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "main_ui.h"

#include <stdbool.h>

static const char *TAG = "yz_firmware";

typedef struct {
    display_platform_t display;
    boot_splash_t splash;
    encoder_driver_t encoder;
    application_controller_t *application;
    input_service_t *input;
    bool display_initialized;
    bool encoder_initialized;
    bool ui_transition_attempted;
    bool ui_ready;
} firmware_context_t;

static firmware_context_t s_context;

static esp_err_t ui_diagnostic_provider(
    ui_diagnostic_state_t *ui_state,
    void *context)
{
    application_controller_t *application =
        (application_controller_t *)context;
    application_state_t application_state;

    if (ui_state == NULL || application == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    esp_err_t err = application_controller_get_state(
        application,
        &application_state);
    if (err != ESP_OK) {
        return err;
    }

    ui_state->rotate_cw_count = application_state.rotate_cw_count;
    ui_state->rotate_ccw_count = application_state.rotate_ccw_count;
    ui_state->button_press_count = application_state.button_press_count;
    ui_state->button_release_count = application_state.button_release_count;
    ui_state->button_click_count = application_state.button_click_count;
    ui_state->central_queue_overflow_count =
        application_state.central_queue_overflow_count;
    ui_state->button_pressed = application_state.button_pressed;

    switch (application_state.last_event) {
    case APPLICATION_EVENT_INPUT_ROTATE_CW:
        ui_state->last_event = UI_LAST_INPUT_EVENT_ROTATE_CW;
        break;
    case APPLICATION_EVENT_INPUT_ROTATE_CCW:
        ui_state->last_event = UI_LAST_INPUT_EVENT_ROTATE_CCW;
        break;
    case APPLICATION_EVENT_INPUT_BUTTON_PRESSED:
        ui_state->last_event = UI_LAST_INPUT_EVENT_BUTTON_PRESSED;
        break;
    case APPLICATION_EVENT_INPUT_BUTTON_RELEASED:
        ui_state->last_event = UI_LAST_INPUT_EVENT_BUTTON_RELEASED;
        break;
    case APPLICATION_EVENT_INPUT_BUTTON_CLICK:
        ui_state->last_event = UI_LAST_INPUT_EVENT_BUTTON_CLICK;
        break;
    case APPLICATION_EVENT_NONE:
    default:
        ui_state->last_event = UI_LAST_INPUT_EVENT_NONE;
        break;
    }

    return ESP_OK;
}

static esp_err_t transition_to_main_ui(void *context)
{
    firmware_context_t *firmware = (firmware_context_t *)context;
    if (firmware == NULL || firmware->application == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (firmware->ui_transition_attempted || firmware->ui_ready) {
        ESP_LOGE(TAG, "main UI transition requested more than once");
        return ESP_ERR_INVALID_STATE;
    }

    firmware->ui_transition_attempted = true;
    esp_err_t err = main_ui_start_with_provider(
        &firmware->display,
        ui_diagnostic_provider,
        firmware->application);
    if (err != ESP_OK) {
        ESP_LOGE(
            TAG,
            "main UI initialization failed: %s",
            esp_err_to_name(err));
        return err;
    }

    firmware->ui_ready = true;
    ESP_LOGI(TAG, "main UI readiness confirmed");
    return ESP_OK;
}

static esp_err_t stop_application_stack(firmware_context_t *firmware)
{
    if (firmware->input != NULL) {
        esp_err_t err = input_service_destroy(firmware->input);
        if (err != ESP_OK) {
            return err;
        }
        firmware->input = NULL;
    }
    if (firmware->encoder_initialized) {
        esp_err_t err = encoder_driver_deinit(&firmware->encoder);
        if (err != ESP_OK) {
            return err;
        }
        firmware->encoder_initialized = false;
    }
    if (firmware->application != NULL) {
        esp_err_t err = application_controller_destroy(firmware->application);
        if (err != ESP_OK) {
            return err;
        }
        firmware->application = NULL;
    }

    return ESP_OK;
}

static esp_err_t start_application_stack(firmware_context_t *firmware)
{
    application_controller_config_t application_config;
    application_controller_config_default(&application_config);
    ESP_RETURN_ON_ERROR(
        application_controller_create(
            &firmware->application,
            &application_config),
        TAG,
        "application controller creation failed");
    ESP_RETURN_ON_ERROR(
        application_controller_start(firmware->application),
        TAG,
        "application controller start failed");

    encoder_driver_config_t encoder_config;
    encoder_driver_config_default(&encoder_config);
    encoder_config.clk_gpio = YZ_BOARD_ENCODER1_CLK_GPIO;
    encoder_config.dt_gpio = YZ_BOARD_ENCODER1_DT_GPIO;
    encoder_config.sw_gpio = YZ_BOARD_ENCODER1_SW_GPIO;
    encoder_config.invert_direction = true;
    ESP_RETURN_ON_ERROR(
        encoder_driver_init(&firmware->encoder, &encoder_config),
        TAG,
        "encoder initialization failed");
    firmware->encoder_initialized = true;
    ESP_RETURN_ON_ERROR(
        encoder_driver_start(&firmware->encoder),
        TAG,
        "encoder start failed");

    input_service_config_t input_config;
    input_service_config_default(&input_config);
    ESP_RETURN_ON_ERROR(
        input_service_create(
            &firmware->input,
            &firmware->encoder,
            firmware->application,
            &input_config),
        TAG,
        "input service creation failed");
    ESP_RETURN_ON_ERROR(
        input_service_start(firmware->input),
        TAG,
        "input service start failed");

    ESP_LOGI(TAG, "application, encoder and input service ready");
    return ESP_OK;
}

void app_main(void)
{
    ESP_LOGI(TAG, "YZ INTERNET RÁDIO integrated firmware boot");
    ESP_LOGI(TAG, "ESP-IDF %s, target=%s", esp_get_idf_version(), CONFIG_IDF_TARGET);
    ESP_LOGI(
        TAG,
        "firmware version=%s mode=%s official=%s source_commit=%s build_utc=%s",
        firmware_version_get(),
        firmware_version_build_mode_get(),
        firmware_version_is_official() ? "true" : "false",
        firmware_version_source_commit_get(),
        firmware_version_build_utc_get());

    esp_err_t err;
    err = config_manager_init();
    if (err != ESP_OK) {
        /*
         * Configuration persistence is intentionally non-fatal for the local
         * display/input foundation. The ConfigManager retains its diagnostic
         * status and does not erase the dedicated partition automatically.
         */
        ESP_LOGW(
            TAG,
            "config manager unavailable; continuing without persistence: %s",
            esp_err_to_name(err));
    }

    err = display_platform_init(&s_context.display);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "display initialization failed: %s", esp_err_to_name(err));
        return;
    }
    s_context.display_initialized = true;

    err = display_platform_set_landscape(&s_context.display);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "display landscape configuration failed: %s", esp_err_to_name(err));
        return;
    }

    err = start_application_stack(&s_context);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "application stack initialization failed: %s", esp_err_to_name(err));
        esp_err_t cleanup_err = stop_application_stack(&s_context);
        if (cleanup_err != ESP_OK) {
            ESP_LOGE(TAG, "application stack cleanup failed: %s", esp_err_to_name(cleanup_err));
        }
        return;
    }

    err = boot_splash_start(
        &s_context.splash,
        &s_context.display,
        transition_to_main_ui,
        &s_context);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "boot splash initialization failed: %s", esp_err_to_name(err));
        esp_err_t cleanup_err = stop_application_stack(&s_context);
        if (cleanup_err != ESP_OK) {
            ESP_LOGE(TAG, "application stack cleanup failed: %s", esp_err_to_name(cleanup_err));
        }
        return;
    }

    ESP_LOGI(TAG, "integrated firmware startup complete; waiting for UI readiness");
}

