#include "audio_output_i2s.h"

#include "driver/i2s_common.h"
#include "driver/i2s_std.h"
#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include <inttypes.h>
#include <stdlib.h>

static const char *TAG = "audio_i2s";

#define AUDIO_OUTPUT_I2S_TONE_AMPLITUDE 0x20000000

static const int16_t s_sine_quarter[65] = {
    0,     804,   1608,  2410,  3212,  4011,  4808,  5602,
    6393,  7179,  7962,  8739,  9512,  10278, 11039, 11793,
    12539, 13279, 14010, 14732, 15446, 16151, 16846, 17530,
    18204, 18868, 19519, 20159, 20787, 21403, 22005, 22594,
    23170, 23731, 24279, 24811, 25329, 25832, 26319, 26790,
    27245, 27683, 28105, 28510, 28898, 29268, 29621, 29956,
    30273, 30571, 30852, 31113, 31356, 31580, 31785, 31971,
    32137, 32285, 32412, 32521, 32609, 32678, 32728, 32757,
    32767,
};

struct audio_output_i2s {
    audio_output_i2s_config_t config;
    SemaphoreHandle_t state_mutex;
    SemaphoreHandle_t stopped;
    TaskHandle_t task;
    i2s_chan_handle_t tx_channel;
    int32_t *pcm_buffer;
    size_t pcm_buffer_bytes;
    volatile bool running;
    bool task_started;
    bool channel_enabled;
    audio_output_i2s_snapshot_t snapshot;
    uint32_t phase;
    uint32_t phase_increment;
    uint64_t started_at_us;
};

static const char *pattern_name(audio_output_i2s_pattern_t pattern)
{
    switch (pattern) {
    case AUDIO_OUTPUT_I2S_PATTERN_LEFT_ONLY:
        return "LEFT ONLY";
    case AUDIO_OUTPUT_I2S_PATTERN_RIGHT_ONLY:
        return "RIGHT ONLY";
    case AUDIO_OUTPUT_I2S_PATTERN_STEREO:
        return "STEREO";
    case AUDIO_OUTPUT_I2S_PATTERN_SILENCE:
    default:
        return "SILENCE";
    }
}

static void set_error(audio_output_i2s_t *output, esp_err_t error)
{
    if (xSemaphoreTake(output->state_mutex, pdMS_TO_TICKS(100)) != pdTRUE) {
        return;
    }
    output->snapshot.last_error = error;
    output->snapshot.state = AUDIO_OUTPUT_I2S_STATE_ERROR;
    xSemaphoreGive(output->state_mutex);
}

static void update_runtime_locked(audio_output_i2s_t *output)
{
    if (output->started_at_us == 0U) {
        output->snapshot.runtime_ms = 0U;
        return;
    }

    const uint64_t now_us = (uint64_t)esp_timer_get_time();
    output->snapshot.runtime_ms =
        (uint32_t)((now_us - output->started_at_us) / 1000U);
}

static void record_write_result(
    audio_output_i2s_t *output,
    esp_err_t error,
    size_t bytes_written,
    size_t expected_bytes,
    bool count_failure)
{
    if (xSemaphoreTake(output->state_mutex, pdMS_TO_TICKS(100)) != pdTRUE) {
        return;
    }

    ++output->snapshot.write_calls;
    output->snapshot.frames_sent +=
        bytes_written / (2U * sizeof(output->pcm_buffer[0]));
    if (count_failure && (error != ESP_OK || bytes_written != expected_bytes)) {
        ++output->snapshot.write_failures;
        if (error == ESP_ERR_TIMEOUT) {
            ++output->snapshot.write_timeouts;
        }
        output->snapshot.last_error =
            error != ESP_OK ? error : ESP_ERR_INVALID_SIZE;
    }
    xSemaphoreGive(output->state_mutex);
}

static void set_pattern(
    audio_output_i2s_t *output,
    audio_output_i2s_pattern_t pattern,
    bool log_at_info)
{
    bool left_active =
        pattern == AUDIO_OUTPUT_I2S_PATTERN_LEFT_ONLY ||
        pattern == AUDIO_OUTPUT_I2S_PATTERN_STEREO;
    bool right_active =
        pattern == AUDIO_OUTPUT_I2S_PATTERN_RIGHT_ONLY ||
        pattern == AUDIO_OUTPUT_I2S_PATTERN_STEREO;

    if (xSemaphoreTake(output->state_mutex, pdMS_TO_TICKS(100)) != pdTRUE) {
        return;
    }
    output->snapshot.pattern = pattern;
    output->snapshot.left_active = left_active;
    output->snapshot.right_active = right_active;
    xSemaphoreGive(output->state_mutex);

    if (log_at_info) {
        ESP_LOGI(
            TAG,
            "pattern=%s left=%s right=%s",
            pattern_name(pattern),
            left_active ? "on" : "off",
            right_active ? "on" : "off");
    } else {
        ESP_LOGD(
            TAG,
            "pattern=%s left=%s right=%s",
            pattern_name(pattern),
            left_active ? "on" : "off",
            right_active ? "on" : "off");
    }
}

static int32_t sine_sample(uint32_t phase)
{
    const uint32_t quadrant = phase >> 30;
    const uint32_t position = (phase >> 24) & 0x3FU;

    switch (quadrant) {
    case 0:
        return s_sine_quarter[position];
    case 1:
        return s_sine_quarter[64U - position];
    case 2:
        return -s_sine_quarter[position];
    case 3:
    default:
        return -s_sine_quarter[64U - position];
    }
}

static int32_t faded_sample(
    const audio_output_i2s_t *output,
    uint64_t stage_sample,
    uint64_t stage_total)
{
    int64_t amplitude = AUDIO_OUTPUT_I2S_TONE_AMPLITUDE;
    const uint32_t fade_samples = output->config.fade_samples;

    if (fade_samples > 0U) {
        if (stage_sample < fade_samples) {
            amplitude = amplitude * (int64_t)stage_sample / fade_samples;
        } else if (stage_total - stage_sample <= fade_samples) {
            amplitude =
                amplitude * (int64_t)(stage_total - stage_sample) /
                fade_samples;
        }
    }

    return (int32_t)(
        (int64_t)sine_sample(output->phase) * amplitude / 32767);
}

static void fill_pcm(
    audio_output_i2s_t *output,
    audio_output_i2s_pattern_t pattern,
    uint64_t stage_sample,
    uint64_t stage_total,
    size_t frame_offset,
    size_t frames)
{
    const bool left_active =
        pattern == AUDIO_OUTPUT_I2S_PATTERN_LEFT_ONLY ||
        pattern == AUDIO_OUTPUT_I2S_PATTERN_STEREO;
    const bool right_active =
        pattern == AUDIO_OUTPUT_I2S_PATTERN_RIGHT_ONLY ||
        pattern == AUDIO_OUTPUT_I2S_PATTERN_STEREO;

    for (size_t frame = 0; frame < frames; ++frame) {
        int32_t sample = 0;
        if (pattern != AUDIO_OUTPUT_I2S_PATTERN_SILENCE) {
            sample = faded_sample(output, stage_sample + frame, stage_total);
            output->phase += output->phase_increment;
        }
        const size_t buffer_frame = frame_offset + frame;
        output->pcm_buffer[buffer_frame * 2U] = left_active ? sample : 0;
        output->pcm_buffer[buffer_frame * 2U + 1U] =
            right_active ? sample : 0;
    }
}

static audio_output_i2s_pattern_t next_pattern(uint32_t *index)
{
    static const audio_output_i2s_pattern_t sequence[] = {
        AUDIO_OUTPUT_I2S_PATTERN_SILENCE,
        AUDIO_OUTPUT_I2S_PATTERN_LEFT_ONLY,
        AUDIO_OUTPUT_I2S_PATTERN_SILENCE,
        AUDIO_OUTPUT_I2S_PATTERN_RIGHT_ONLY,
        AUDIO_OUTPUT_I2S_PATTERN_STEREO,
    };
    const size_t length = sizeof(sequence) / sizeof(sequence[0]);
    const audio_output_i2s_pattern_t pattern = sequence[*index];
    *index = (uint32_t)((*index + 1U) % length);
    return pattern;
}

static void audio_task(void *context)
{
    audio_output_i2s_t *output = (audio_output_i2s_t *)context;
    const uint64_t stage_total =
        ((uint64_t)output->config.sample_rate_hz *
         output->config.stage_duration_ms) /
        1000U;
    uint32_t sequence_index = 0U;
    audio_output_i2s_pattern_t pattern = next_pattern(&sequence_index);
    uint64_t stage_sample = 0U;
    bool first_sequence = true;
    bool operational_failure = false;

    set_pattern(output, pattern, true);
    ESP_LOGI(TAG, "audio task started; stage_samples=%" PRIu64, stage_total);

    while (output->running) {
        size_t frames_remaining = output->config.dma_frame_num;
        size_t frame_offset = 0U;

        while (frames_remaining > 0U && output->running) {
            if (stage_sample >= stage_total) {
                stage_sample = 0U;
                pattern = next_pattern(&sequence_index);
                if (sequence_index == 1U) {
                    if (xSemaphoreTake(
                            output->state_mutex,
                            pdMS_TO_TICKS(100)) == pdTRUE) {
                        ++output->snapshot.cycle_count;
                        xSemaphoreGive(output->state_mutex);
                    }
                }
                set_pattern(output, pattern, first_sequence);
                if (first_sequence &&
                    pattern == AUDIO_OUTPUT_I2S_PATTERN_STEREO) {
                    first_sequence = false;
                }
            }

            const uint64_t samples_until_transition =
                stage_total - stage_sample;
            size_t frames = frames_remaining;
            if ((uint64_t)frames > samples_until_transition) {
                frames = (size_t)samples_until_transition;
            }

            fill_pcm(
                output,
                pattern,
                stage_sample,
                stage_total,
                frame_offset,
                frames);
            stage_sample += frames;
            frames_remaining -= frames;
            frame_offset += frames;

            if (frames == 0U) {
                break;
            }
        }

        if (!output->running || frame_offset == 0U) {
            continue;
        }

        const size_t bytes =
            frame_offset * 2U * sizeof(output->pcm_buffer[0]);
        size_t bytes_written = 0U;
        const esp_err_t err = i2s_channel_write(
            output->tx_channel,
            output->pcm_buffer,
            bytes,
            &bytes_written,
            output->config.write_timeout_ms);
        const bool stop_requested = !output->running;
        record_write_result(
            output,
            err,
            bytes_written,
            bytes,
            !stop_requested);
        if (err != ESP_OK || bytes_written != bytes) {
            if (stop_requested) {
                break;
            }
            ESP_LOGE(
                TAG,
                "I2S write failed: err=%s written=%u expected=%u",
                esp_err_to_name(err),
                (unsigned)bytes_written,
                (unsigned)bytes);
            set_error(output, err != ESP_OK ? err : ESP_ERR_INVALID_SIZE);
            operational_failure = true;
            output->running = false;
        }
    }

    if (operational_failure && output->channel_enabled) {
        const esp_err_t disable_err =
            i2s_channel_disable(output->tx_channel);
        if (disable_err != ESP_OK &&
            disable_err != ESP_ERR_INVALID_STATE) {
            set_error(output, disable_err);
        }
        output->channel_enabled = false;
    }
    if (xSemaphoreTake(output->state_mutex, pdMS_TO_TICKS(100)) == pdTRUE) {
        update_runtime_locked(output);
        xSemaphoreGive(output->state_mutex);
    }
    output->task = NULL;
    xSemaphoreGive(output->stopped);
    vTaskDelete(NULL);
}

void audio_output_i2s_config_default(audio_output_i2s_config_t *config)
{
    if (config == NULL) {
        return;
    }

    *config = (audio_output_i2s_config_t) {
        .bclk_gpio = GPIO_NUM_NC,
        .ws_gpio = GPIO_NUM_NC,
        .dout_gpio = GPIO_NUM_NC,
        .sample_rate_hz = AUDIO_OUTPUT_I2S_DEFAULT_SAMPLE_RATE_HZ,
        .tone_frequency_hz = AUDIO_OUTPUT_I2S_DEFAULT_TONE_FREQUENCY_HZ,
        .data_bit_width = AUDIO_OUTPUT_I2S_DEFAULT_DATA_BIT_WIDTH,
        .slot_bit_width = AUDIO_OUTPUT_I2S_DEFAULT_SLOT_BIT_WIDTH,
        .dma_desc_num = AUDIO_OUTPUT_I2S_DEFAULT_DMA_DESC_NUM,
        .dma_frame_num = AUDIO_OUTPUT_I2S_DEFAULT_DMA_FRAME_NUM,
        .stage_duration_ms = AUDIO_OUTPUT_I2S_DEFAULT_STAGE_DURATION_MS,
        .fade_samples = AUDIO_OUTPUT_I2S_DEFAULT_FADE_SAMPLES,
        .write_timeout_ms = AUDIO_OUTPUT_I2S_DEFAULT_WRITE_TIMEOUT_MS,
        .task_stack_size = AUDIO_OUTPUT_I2S_DEFAULT_TASK_STACK_SIZE,
        .task_priority = AUDIO_OUTPUT_I2S_DEFAULT_TASK_PRIORITY,
    };
}

esp_err_t audio_output_i2s_create(
    audio_output_i2s_t **output,
    const audio_output_i2s_config_t *config)
{
    ESP_RETURN_ON_FALSE(
        output != NULL && config != NULL,
        ESP_ERR_INVALID_ARG,
        TAG,
        "output or config is null");
    ESP_RETURN_ON_FALSE(
        config->bclk_gpio >= 0 &&
            config->ws_gpio >= 0 &&
            config->dout_gpio >= 0 &&
            config->sample_rate_hz > 0U &&
            config->tone_frequency_hz > 0U &&
            config->data_bit_width == 32U &&
            config->slot_bit_width == 32U &&
            config->dma_desc_num > 0U &&
            config->dma_frame_num > 0U &&
            config->stage_duration_ms > 0U &&
            ((uint64_t)config->sample_rate_hz *
             config->stage_duration_ms) >= 1000U &&
            config->write_timeout_ms > 0U &&
            config->task_stack_size > 0U,
        ESP_ERR_INVALID_ARG,
        TAG,
        "invalid I2S configuration");

    audio_output_i2s_t *created = calloc(1, sizeof(*created));
    ESP_RETURN_ON_FALSE(
        created != NULL,
        ESP_ERR_NO_MEM,
        TAG,
        "output allocation failed");

    created->config = *config;
    created->state_mutex = xSemaphoreCreateMutex();
    created->stopped = xSemaphoreCreateBinary();
    created->pcm_buffer_bytes =
        config->dma_frame_num * 2U * sizeof(created->pcm_buffer[0]);
    created->pcm_buffer = heap_caps_malloc(
        created->pcm_buffer_bytes,
        MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA);
    if (created->state_mutex == NULL ||
        created->stopped == NULL ||
        created->pcm_buffer == NULL) {
        if (created->state_mutex != NULL) {
            vSemaphoreDelete(created->state_mutex);
        }
        if (created->stopped != NULL) {
            vSemaphoreDelete(created->stopped);
        }
        if (created->pcm_buffer != NULL) {
            heap_caps_free(created->pcm_buffer);
        }
        free(created);
        return ESP_ERR_NO_MEM;
    }

    created->snapshot = (audio_output_i2s_snapshot_t) {
        .state = AUDIO_OUTPUT_I2S_STATE_UNINITIALIZED,
        .pattern = AUDIO_OUTPUT_I2S_PATTERN_SILENCE,
        .sample_rate_hz = config->sample_rate_hz,
        .tone_frequency_hz = config->tone_frequency_hz,
        .data_bit_width = config->data_bit_width,
        .slot_bit_width = config->slot_bit_width,
        .dma_desc_num = config->dma_desc_num,
        .dma_frame_num = config->dma_frame_num,
        .stage_duration_ms = config->stage_duration_ms,
        .last_error = ESP_OK,
    };
    *output = created;
    return ESP_OK;
}

esp_err_t audio_output_i2s_initialize(audio_output_i2s_t *output)
{
    ESP_RETURN_ON_FALSE(
        output != NULL,
        ESP_ERR_INVALID_ARG,
        TAG,
        "output is null");

    if (xSemaphoreTake(output->state_mutex, pdMS_TO_TICKS(100)) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }
    if (output->tx_channel != NULL ||
        output->snapshot.state != AUDIO_OUTPUT_I2S_STATE_UNINITIALIZED) {
        xSemaphoreGive(output->state_mutex);
        return ESP_ERR_INVALID_STATE;
    }
    output->snapshot.state = AUDIO_OUTPUT_I2S_STATE_INITIALIZING;
    xSemaphoreGive(output->state_mutex);

    i2s_chan_config_t channel_config =
        I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_AUTO, I2S_ROLE_MASTER);
    channel_config.dma_desc_num = output->config.dma_desc_num;
    channel_config.dma_frame_num = output->config.dma_frame_num;
    channel_config.auto_clear_after_cb = true;

    esp_err_t err = i2s_new_channel(
        &channel_config,
        &output->tx_channel,
        NULL);
    if (err != ESP_OK) {
        set_error(output, err);
        return err;
    }

    i2s_std_config_t std_config = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(
            AUDIO_OUTPUT_I2S_DEFAULT_SAMPLE_RATE_HZ),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(
            I2S_DATA_BIT_WIDTH_32BIT,
            I2S_SLOT_MODE_STEREO),
        .gpio_cfg = {
            .mclk = I2S_GPIO_UNUSED,
            .bclk = output->config.bclk_gpio,
            .ws = output->config.ws_gpio,
            .dout = output->config.dout_gpio,
            .din = I2S_GPIO_UNUSED,
            .invert_flags = {
                .mclk_inv = false,
                .bclk_inv = false,
                .ws_inv = false,
            },
        },
    };
    std_config.clk_cfg.sample_rate_hz = output->config.sample_rate_hz;
    std_config.slot_cfg.data_bit_width =
        (i2s_data_bit_width_t)output->config.data_bit_width;
    std_config.slot_cfg.slot_bit_width =
        (i2s_slot_bit_width_t)output->config.slot_bit_width;

    err = i2s_channel_init_std_mode(output->tx_channel, &std_config);
    if (err != ESP_OK) {
        (void)i2s_del_channel(output->tx_channel);
        output->tx_channel = NULL;
        set_error(output, err);
        return err;
    }

    output->phase_increment = (uint32_t)(
        ((uint64_t)output->config.tone_frequency_hz << 32) /
        output->config.sample_rate_hz);
    if (xSemaphoreTake(output->state_mutex, pdMS_TO_TICKS(100)) != pdTRUE) {
        (void)i2s_del_channel(output->tx_channel);
        output->tx_channel = NULL;
        set_error(output, ESP_ERR_TIMEOUT);
        return ESP_ERR_TIMEOUT;
    }
    output->snapshot.state = AUDIO_OUTPUT_I2S_STATE_READY;
    output->snapshot.last_error = ESP_OK;
    xSemaphoreGive(output->state_mutex);

    ESP_LOGI(
        TAG,
        "initialized BCLK=%d WS=%d DOUT=%d sample_rate=%" PRIu32
        " data_bits=%" PRIu32 " slot_bits=%" PRIu32
        " dma_desc=%" PRIu32 " dma_frames=%" PRIu32 " MCLK=unused",
        output->config.bclk_gpio,
        output->config.ws_gpio,
        output->config.dout_gpio,
        output->config.sample_rate_hz,
        output->config.data_bit_width,
        output->config.slot_bit_width,
        output->config.dma_desc_num,
        output->config.dma_frame_num);
    return ESP_OK;
}

esp_err_t audio_output_i2s_start(audio_output_i2s_t *output)
{
    ESP_RETURN_ON_FALSE(
        output != NULL && output->tx_channel != NULL,
        ESP_ERR_INVALID_STATE,
        TAG,
        "output is not initialized");
    if (xSemaphoreTake(output->state_mutex, pdMS_TO_TICKS(100)) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }
    const bool can_start =
        !output->task_started &&
        !output->running &&
        (output->snapshot.state == AUDIO_OUTPUT_I2S_STATE_READY ||
         output->snapshot.state == AUDIO_OUTPUT_I2S_STATE_STOPPED);
    xSemaphoreGive(output->state_mutex);
    ESP_RETURN_ON_FALSE(
        can_start,
        ESP_ERR_INVALID_STATE,
        TAG,
        "output is not ready to start");

    xSemaphoreTake(output->stopped, 0);
    esp_err_t err = i2s_channel_enable(output->tx_channel);
    if (err != ESP_OK) {
        set_error(output, err);
        return err;
    }
    output->channel_enabled = true;
    output->phase = 0U;
    output->started_at_us = (uint64_t)esp_timer_get_time();
    output->running = true;
    if (xSemaphoreTake(output->state_mutex, pdMS_TO_TICKS(100)) != pdTRUE) {
        output->running = false;
        (void)i2s_channel_disable(output->tx_channel);
        output->channel_enabled = false;
        set_error(output, ESP_ERR_TIMEOUT);
        return ESP_ERR_TIMEOUT;
    }
    output->snapshot.state = AUDIO_OUTPUT_I2S_STATE_RUNNING;
    output->snapshot.last_error = ESP_OK;
    output->snapshot.runtime_ms = 0U;
    xSemaphoreGive(output->state_mutex);
    output->task_started = true;
    if (xTaskCreate(
            audio_task,
            "audio_i2s",
            output->config.task_stack_size,
            output,
            output->config.task_priority,
            &output->task) != pdPASS) {
        output->running = false;
        output->task_started = false;
        (void)i2s_channel_disable(output->tx_channel);
        output->channel_enabled = false;
        set_error(output, ESP_ERR_NO_MEM);
        return ESP_ERR_NO_MEM;
    }
    ESP_LOGI(TAG, "diagnostic playback started");
    return ESP_OK;
}

esp_err_t audio_output_i2s_stop(audio_output_i2s_t *output)
{
    ESP_RETURN_ON_FALSE(
        output != NULL,
        ESP_ERR_INVALID_ARG,
        TAG,
        "output is null");

    if (!output->task_started) {
        return ESP_OK;
    }
    output->running = false;
    if (output->task != NULL) {
        xTaskAbortDelay(output->task);
    }
    if (xSemaphoreTake(output->stopped, pdMS_TO_TICKS(500)) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }
    output->task_started = false;
    if (output->channel_enabled) {
        const esp_err_t disable_err =
            i2s_channel_disable(output->tx_channel);
        if (disable_err != ESP_OK &&
            disable_err != ESP_ERR_INVALID_STATE) {
            set_error(output, disable_err);
            return disable_err;
        }
        output->channel_enabled = false;
    }
    if (xSemaphoreTake(output->state_mutex, pdMS_TO_TICKS(100)) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }
    update_runtime_locked(output);
    if (output->snapshot.state != AUDIO_OUTPUT_I2S_STATE_ERROR) {
        output->snapshot.state = AUDIO_OUTPUT_I2S_STATE_STOPPED;
    }
    xSemaphoreGive(output->state_mutex);
    ESP_LOGI(TAG, "diagnostic playback stopped");
    return ESP_OK;
}

esp_err_t audio_output_i2s_toggle(audio_output_i2s_t *output)
{
    ESP_RETURN_ON_FALSE(
        output != NULL,
        ESP_ERR_INVALID_ARG,
        TAG,
        "output is null");

    audio_output_i2s_snapshot_t snapshot;
    ESP_RETURN_ON_ERROR(
        audio_output_i2s_get_snapshot(output, &snapshot),
        TAG,
        "snapshot failed");
    if (snapshot.state == AUDIO_OUTPUT_I2S_STATE_RUNNING) {
        return audio_output_i2s_stop(output);
    }
    if (snapshot.state == AUDIO_OUTPUT_I2S_STATE_READY ||
        snapshot.state == AUDIO_OUTPUT_I2S_STATE_STOPPED) {
        return audio_output_i2s_start(output);
    }
    return ESP_ERR_INVALID_STATE;
}

esp_err_t audio_output_i2s_get_snapshot(
    audio_output_i2s_t *output,
    audio_output_i2s_snapshot_t *snapshot)
{
    ESP_RETURN_ON_FALSE(
        output != NULL && snapshot != NULL,
        ESP_ERR_INVALID_ARG,
        TAG,
        "invalid snapshot arguments");

    if (xSemaphoreTake(output->state_mutex, pdMS_TO_TICKS(100)) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }
    *snapshot = output->snapshot;
    if (snapshot->state == AUDIO_OUTPUT_I2S_STATE_RUNNING) {
        update_runtime_locked(output);
        *snapshot = output->snapshot;
    }
    xSemaphoreGive(output->state_mutex);
    return ESP_OK;
}

esp_err_t audio_output_i2s_destroy(audio_output_i2s_t *output)
{
    ESP_RETURN_ON_FALSE(
        output != NULL,
        ESP_ERR_INVALID_ARG,
        TAG,
        "output is null");

    esp_err_t err = audio_output_i2s_stop(output);
    if (err != ESP_OK) {
        return err;
    }
    if (output->tx_channel != NULL) {
        err = i2s_del_channel(output->tx_channel);
        if (err != ESP_OK) {
            return err;
        }
        output->tx_channel = NULL;
    }
    vSemaphoreDelete(output->state_mutex);
    vSemaphoreDelete(output->stopped);
    heap_caps_free(output->pcm_buffer);
    free(output);
    return ESP_OK;
}
