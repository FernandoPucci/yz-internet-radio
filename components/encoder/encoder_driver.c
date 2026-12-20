#include "encoder_driver.h"

#include "esp_check.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/task.h"

#include <inttypes.h>
#include <string.h>

static const char *TAG = "encoder";

/*
 * The table accepts only one-bit-at-a-time changes. The positive sequence is:
 *
 *     00 -> 01 -> 11 -> 10 -> 00
 *
 * This is an electrical convention, not an assumption about the physical
 * clockwise direction. The latter must be confirmed with the real encoder.
 */
static const int8_t s_transition_table[16] = {
    0, +1, -1, 0,
    -1, 0, 0, +1,
    +1, 0, 0, -1,
    0, -1, +1, 0,
};

static const char *event_name(encoder_event_type_t type)
{
    switch (type) {
    case ENCODER_EVENT_ROTATE_CW:
        return "ROTATE_CW";
    case ENCODER_EVENT_ROTATE_CCW:
        return "ROTATE_CCW";
    case ENCODER_EVENT_BUTTON_PRESSED:
        return "BUTTON_PRESSED";
    case ENCODER_EVENT_BUTTON_RELEASED:
        return "BUTTON_RELEASED";
    case ENCODER_EVENT_BUTTON_CLICK:
        return "BUTTON_CLICK";
    default:
        return "UNKNOWN";
    }
}

static void send_event(
    encoder_driver_t *driver,
    encoder_event_type_t type,
    int64_t timestamp_us)
{
    const encoder_event_t event = {
        .type = type,
        .timestamp_us = timestamp_us,
    };

    if (xQueueSend(driver->event_queue, &event, 0) != pdPASS) {
        ESP_LOGW(TAG, "event queue full; dropping %s", event_name(type));
        return;
    }

    ESP_LOGI(TAG, "event=%s", event_name(type));
}

static uint8_t read_quadrature_state(const encoder_driver_t *driver)
{
    const uint8_t clk = (uint8_t)(gpio_get_level(driver->config.clk_gpio) & 1);
    const uint8_t dt = (uint8_t)(gpio_get_level(driver->config.dt_gpio) & 1);
    return (uint8_t)((clk << 1) | dt);
}

static bool read_button_pressed(const encoder_driver_t *driver)
{
    return gpio_get_level(driver->config.sw_gpio) ==
           driver->config.button_active_level;
}

static void encoder_task(void *context)
{
    encoder_driver_t *driver = (encoder_driver_t *)context;
    TickType_t sample_ticks =
        pdMS_TO_TICKS(driver->config.sample_period_ms);
    if (sample_ticks == 0) {
        sample_ticks = 1;
    }
    const int64_t button_debounce_us =
        (int64_t)driver->config.button_debounce_ms * 1000;

    uint8_t previous_state = read_quadrature_state(driver);
    int16_t transition_accumulator = 0;
    bool stable_button_pressed = read_button_pressed(driver);
    bool candidate_button_pressed = stable_button_pressed;
    int64_t candidate_button_since_us = esp_timer_get_time();
    TickType_t next_wake = xTaskGetTickCount();

    ESP_LOGI(
        TAG,
        "polling task started; sample_period_ms=%" PRIu32
        " button_debounce_ms=%" PRIu32
        " transitions_per_detent=%u invert_direction=%s",
        driver->config.sample_period_ms,
        driver->config.button_debounce_ms,
        driver->config.transitions_per_detent,
        driver->config.invert_direction ? "true" : "false");

    while (driver->running) {
        const int64_t now_us = esp_timer_get_time();
        const uint8_t current_state = read_quadrature_state(driver);

        if (current_state != previous_state) {
            const uint8_t transition_index =
                (uint8_t)((previous_state << 2) | current_state);
            int8_t transition = s_transition_table[transition_index];

            /*
             * There is deliberately no generic time debounce here. Valid
             * one-bit transitions are accumulated by the state machine;
             * invalid two-bit transitions are rejected. A bouncing contact
             * that produces a valid reverse transition cancels progress
             * naturally instead of creating a duplicate detent.
             */
            if (transition != 0) {
                if (driver->config.invert_direction) {
                    transition = (int8_t)-transition;
                }
                transition_accumulator += transition;

                if (transition_accumulator >=
                    driver->config.transitions_per_detent) {
                    send_event(driver, ENCODER_EVENT_ROTATE_CW, now_us);
                    transition_accumulator = 0;
                } else if (transition_accumulator <=
                           -(int8_t)driver->config.transitions_per_detent) {
                    send_event(driver, ENCODER_EVENT_ROTATE_CCW, now_us);
                    transition_accumulator = 0;
                }
            }
            previous_state = current_state;
        }

        const bool raw_button_pressed = read_button_pressed(driver);
        if (raw_button_pressed != candidate_button_pressed) {
            candidate_button_pressed = raw_button_pressed;
            candidate_button_since_us = now_us;
        } else if (candidate_button_pressed != stable_button_pressed &&
                   now_us - candidate_button_since_us >= button_debounce_us) {
            stable_button_pressed = candidate_button_pressed;
            if (stable_button_pressed) {
                send_event(driver, ENCODER_EVENT_BUTTON_PRESSED, now_us);
            } else {
                send_event(driver, ENCODER_EVENT_BUTTON_RELEASED, now_us);
                send_event(driver, ENCODER_EVENT_BUTTON_CLICK, now_us);
            }
        }

        vTaskDelayUntil(&next_wake, sample_ticks);
    }

    driver->task = NULL;
    xSemaphoreGive(driver->stopped);
    vTaskDelete(NULL);
}

void encoder_driver_config_default(encoder_driver_config_t *config)
{
    if (config == NULL) {
        return;
    }

    *config = (encoder_driver_config_t) {
        .clk_gpio = GPIO_NUM_NC,
        .dt_gpio = GPIO_NUM_NC,
        .sw_gpio = GPIO_NUM_NC,
        .sample_period_ms = ENCODER_DRIVER_DEFAULT_SAMPLE_PERIOD_MS,
        .button_debounce_ms = ENCODER_DRIVER_DEFAULT_BUTTON_DEBOUNCE_MS,
        .transitions_per_detent =
            ENCODER_DRIVER_DEFAULT_TRANSITIONS_PER_DETENT,
        .event_queue_length = ENCODER_DRIVER_DEFAULT_QUEUE_LENGTH,
        .task_stack_size = ENCODER_DRIVER_DEFAULT_TASK_STACK_SIZE,
        .task_priority = ENCODER_DRIVER_DEFAULT_TASK_PRIORITY,
        .button_active_level = 0,
        .button_pullup_enable = true,
        .invert_direction = false,
    };
}

static bool valid_gpio(gpio_num_t gpio)
{
    return gpio >= 0 && gpio < GPIO_NUM_MAX;
}

esp_err_t encoder_driver_init(
    encoder_driver_t *driver,
    const encoder_driver_config_t *config)
{
    ESP_RETURN_ON_FALSE(
        driver != NULL && config != NULL,
        ESP_ERR_INVALID_ARG,
        TAG,
        "driver or config is null");
    ESP_RETURN_ON_FALSE(
        valid_gpio(config->clk_gpio) &&
            valid_gpio(config->dt_gpio) &&
            valid_gpio(config->sw_gpio),
        ESP_ERR_INVALID_ARG,
        TAG,
        "invalid encoder GPIO");
    ESP_RETURN_ON_FALSE(
        config->clk_gpio != config->dt_gpio &&
            config->clk_gpio != config->sw_gpio &&
            config->dt_gpio != config->sw_gpio,
        ESP_ERR_INVALID_ARG,
        TAG,
        "encoder GPIOs must be distinct");
    ESP_RETURN_ON_FALSE(
        config->sample_period_ms > 0 &&
            config->button_debounce_ms > 0 &&
            config->transitions_per_detent > 0 &&
            config->event_queue_length > 0 &&
            config->task_stack_size > 0,
        ESP_ERR_INVALID_ARG,
        TAG,
        "invalid timing or queue configuration");
    ESP_RETURN_ON_FALSE(
        config->button_active_level == 0 ||
            config->button_active_level == 1,
        ESP_ERR_INVALID_ARG,
        TAG,
        "button active level must be 0 or 1");

    memset(driver, 0, sizeof(*driver));
    driver->config = *config;

    const gpio_config_t quadrature_gpio_config = {
        .pin_bit_mask =
            (1ULL << config->clk_gpio) |
            (1ULL << config->dt_gpio),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_RETURN_ON_ERROR(
        gpio_config(&quadrature_gpio_config),
        TAG,
        "quadrature GPIO configuration failed");

    const gpio_config_t button_gpio_config = {
        .pin_bit_mask = 1ULL << config->sw_gpio,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = config->button_pullup_enable
                          ? GPIO_PULLUP_ENABLE
                          : GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_RETURN_ON_ERROR(
        gpio_config(&button_gpio_config),
        TAG,
        "button GPIO configuration failed");

    driver->event_queue = xQueueCreate(
        config->event_queue_length,
        sizeof(encoder_event_t));
    ESP_RETURN_ON_FALSE(
        driver->event_queue != NULL,
        ESP_ERR_NO_MEM,
        TAG,
        "event queue allocation failed");
    driver->stopped = xSemaphoreCreateBinary();
    if (driver->stopped == NULL) {
        vQueueDelete(driver->event_queue);
        driver->event_queue = NULL;
        return ESP_ERR_NO_MEM;
    }

    ESP_LOGI(
        TAG,
        "configured CLK=%d DT=%d SW=%d active_level=%d pulls=disabled",
        config->clk_gpio,
        config->dt_gpio,
        config->sw_gpio,
        config->button_active_level);
    ESP_LOGI(
        TAG,
        "acquisition=polling; quadrature filter=valid-state table"
        " + detent accumulator; button debounce=%" PRIu32
        " ms; SW pull-up=%s",
        config->button_debounce_ms,
        config->button_pullup_enable ? "internal" : "disabled");
    ESP_LOGI(
        TAG,
        "initial levels CLK=%d DT=%d SW=%d",
        gpio_get_level(config->clk_gpio),
        gpio_get_level(config->dt_gpio),
        gpio_get_level(config->sw_gpio));
    return ESP_OK;
}

esp_err_t encoder_driver_start(encoder_driver_t *driver)
{
    ESP_RETURN_ON_FALSE(
        driver != NULL && driver->event_queue != NULL,
        ESP_ERR_INVALID_STATE,
        TAG,
        "driver is not initialized");
    ESP_RETURN_ON_FALSE(
        !driver->running && driver->task == NULL,
        ESP_ERR_INVALID_STATE,
        TAG,
        "driver already running");

    xSemaphoreTake(driver->stopped, 0);
    driver->running = true;
    if (xTaskCreate(
            encoder_task,
            "encoder_poll",
            driver->config.task_stack_size,
            driver,
            driver->config.task_priority,
            &driver->task) != pdPASS) {
        driver->running = false;
        ESP_LOGE(TAG, "failed to create encoder polling task");
        return ESP_ERR_NO_MEM;
    }
    driver->task_started = true;
    return ESP_OK;
}

esp_err_t encoder_driver_stop(encoder_driver_t *driver)
{
    ESP_RETURN_ON_FALSE(
        driver != NULL,
        ESP_ERR_INVALID_ARG,
        TAG,
        "driver is null");

    if (!driver->task_started) {
        return ESP_OK;
    }

    driver->running = false;
    if (driver->task != NULL) {
        xTaskAbortDelay(driver->task);
    }
    if (xSemaphoreTake(driver->stopped, pdMS_TO_TICKS(250)) != pdTRUE) {
        ESP_LOGE(TAG, "encoder task did not stop in time");
        return ESP_ERR_TIMEOUT;
    }
    driver->task_started = false;
    return ESP_OK;
}

esp_err_t encoder_driver_deinit(encoder_driver_t *driver)
{
    ESP_RETURN_ON_FALSE(
        driver != NULL,
        ESP_ERR_INVALID_ARG,
        TAG,
        "driver is null");

    ESP_RETURN_ON_ERROR(encoder_driver_stop(driver), TAG, "driver stop failed");
    if (driver->event_queue != NULL) {
        vQueueDelete(driver->event_queue);
        driver->event_queue = NULL;
    }
    if (driver->stopped != NULL) {
        vSemaphoreDelete(driver->stopped);
        driver->stopped = NULL;
    }
    return ESP_OK;
}

esp_err_t encoder_driver_get_event(
    encoder_driver_t *driver,
    encoder_event_t *event,
    TickType_t timeout_ticks)
{
    ESP_RETURN_ON_FALSE(
        driver != NULL && driver->event_queue != NULL && event != NULL,
        ESP_ERR_INVALID_ARG,
        TAG,
        "invalid event receive arguments");

    return xQueueReceive(driver->event_queue, event, timeout_ticks) == pdPASS
               ? ESP_OK
               : ESP_ERR_TIMEOUT;
}
