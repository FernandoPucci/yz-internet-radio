#include "audio_output_i2s.h"

#include "driver/i2s_common.h"
#include "driver/i2s_std.h"
#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/semphr.h"
#include "freertos/stream_buffer.h"
#include "freertos/task.h"

#include <inttypes.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>

static const char *TAG = "audio_i2s";

#define AUDIO_OUTPUT_I2S_TONE_AMPLITUDE 0x20000000
#define AUDIO_OUTPUT_I2S_STREAM_CONTROL_CAPS \
    (MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)
#define AUDIO_OUTPUT_I2S_STREAM_STORAGE_CAPS \
    (MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)
#define AUDIO_OUTPUT_I2S_STREAM_STORAGE_OVERHEAD_BYTES 1U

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
    audio_output_i2s_pcm_format_config_t pcm_format;
    SemaphoreHandle_t state_mutex;
    SemaphoreHandle_t stopped;
    StreamBufferHandle_t pcm_stream;
    StaticStreamBuffer_t *pcm_stream_control;
    uint8_t *pcm_stream_storage;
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
    volatile uint32_t volume_q15;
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

static int32_t scale_sample(int32_t sample, uint32_t volume_q15)
{
    const int64_t scaled = ((int64_t)sample * volume_q15) / 32768LL;
    if (scaled > INT32_MAX) {
        return INT32_MAX;
    }
    if (scaled < INT32_MIN) {
        return INT32_MIN;
    }
    return (int32_t)scaled;
}

static void apply_volume(
    audio_output_i2s_t *output,
    int32_t *samples,
    size_t sample_count)
{
    const uint32_t volume_q15 = output->volume_q15;
    if (volume_q15 == 32768U) {
        return;
    }

    for (size_t index = 0; index < sample_count; ++index) {
        samples[index] = scale_sample(samples[index], volume_q15);
    }
}

static void record_external_write(
    audio_output_i2s_t *output,
    esp_err_t error,
    size_t bytes_written,
    size_t expected_bytes,
    bool underflow)
{
    if (xSemaphoreTake(output->state_mutex, pdMS_TO_TICKS(100)) != pdTRUE) {
        return;
    }

    bool log_underflow = false;
    uint64_t underflow_count = 0U;
    size_t buffer_used_bytes = 0U;
    size_t buffer_capacity_bytes = 0U;
    uint64_t bytes_produced = 0U;
    uint64_t total_bytes_written = 0U;
    uint64_t max_gap_us = 0U;
    uint64_t max_write_interval_us = 0U;
    const uint64_t now_us = (uint64_t)esp_timer_get_time();
    ++output->snapshot.write_calls;
    output->snapshot.frames_sent +=
        bytes_written / AUDIO_OUTPUT_I2S_PCM_FRAME_BYTES;
    output->snapshot.pcm_bytes_written += bytes_written;
    ++output->snapshot.pcm_write_blocks;
    if (output->snapshot.pcm_last_write_at_us > 0U &&
        now_us > output->snapshot.pcm_last_write_at_us) {
        const uint64_t interval_us =
            now_us - output->snapshot.pcm_last_write_at_us;
        if (interval_us > output->snapshot.pcm_max_write_interval_us) {
            output->snapshot.pcm_max_write_interval_us = interval_us;
        }
    }
    output->snapshot.pcm_last_write_at_us = now_us;
    if (underflow) {
        ++output->snapshot.pcm_underflows;
        ++output->snapshot.pcm_silence_blocks;
        ++output->snapshot.pcm_empty_reads;
        underflow_count = output->snapshot.pcm_underflows;
        log_underflow =
            underflow_count == 1U || underflow_count % 100U == 0U;
        if (output->snapshot.pcm_last_received_at_us > 0U &&
            now_us > output->snapshot.pcm_last_received_at_us) {
            const uint64_t gap_us =
                now_us - output->snapshot.pcm_last_received_at_us;
            if (gap_us > output->snapshot.pcm_max_gap_us) {
                output->snapshot.pcm_max_gap_us = gap_us;
            }
        }
    }
    if (error != ESP_OK || bytes_written != expected_bytes) {
        ++output->snapshot.write_failures;
        if (error == ESP_ERR_TIMEOUT) {
            ++output->snapshot.write_timeouts;
        }
        output->snapshot.last_error =
            error != ESP_OK ? error : ESP_ERR_INVALID_SIZE;
    }
    if (output->pcm_stream != NULL) {
        output->snapshot.pcm_buffer_used_bytes =
            xStreamBufferBytesAvailable(output->pcm_stream);
        const size_t used_bytes = output->snapshot.pcm_buffer_used_bytes;
        buffer_used_bytes = used_bytes;
        if (output->snapshot.pcm_buffer_level_samples == 0U ||
            used_bytes < output->snapshot.pcm_buffer_min_used_bytes) {
            output->snapshot.pcm_buffer_min_used_bytes = used_bytes;
        }
        if (used_bytes > output->snapshot.pcm_buffer_max_used_bytes) {
            output->snapshot.pcm_buffer_max_used_bytes = used_bytes;
        }
        ++output->snapshot.pcm_buffer_level_samples;
        output->snapshot.pcm_buffer_average_used_bytes =
            (output->snapshot.pcm_buffer_average_used_bytes *
                 (output->snapshot.pcm_buffer_level_samples - 1U) +
             used_bytes) /
            output->snapshot.pcm_buffer_level_samples;
    }
    if (log_underflow) {
        buffer_capacity_bytes = output->snapshot.pcm_buffer_bytes;
        bytes_produced = output->snapshot.pcm_bytes_produced;
        total_bytes_written = output->snapshot.pcm_bytes_written;
        max_gap_us = output->snapshot.pcm_max_gap_us;
        max_write_interval_us =
            output->snapshot.pcm_max_write_interval_us;
    }
    xSemaphoreGive(output->state_mutex);

    if (log_underflow) {
        ESP_LOGW(
            TAG,
            "PCM_UNDERFLOW count=%" PRIu64
            " buffer_used=%zu/%zu produced=%" PRIu64
            " written=%" PRIu64 " max_gap_us=%" PRIu64
            " max_write_interval_us=%" PRIu64,
            underflow_count,
            buffer_used_bytes,
            buffer_capacity_bytes,
            bytes_produced,
            total_bytes_written,
            max_gap_us,
            max_write_interval_us);
    }
}

static void record_external_buffer_level(audio_output_i2s_t *output)
{
    if (output->pcm_stream == NULL ||
        xSemaphoreTake(output->state_mutex, pdMS_TO_TICKS(100)) != pdTRUE) {
        return;
    }
    output->snapshot.pcm_buffer_used_bytes =
        xStreamBufferBytesAvailable(output->pcm_stream);
    const size_t used_bytes = output->snapshot.pcm_buffer_used_bytes;
    if (output->snapshot.pcm_buffer_level_samples == 0U ||
        used_bytes < output->snapshot.pcm_buffer_min_used_bytes) {
        output->snapshot.pcm_buffer_min_used_bytes = used_bytes;
    }
    if (used_bytes > output->snapshot.pcm_buffer_max_used_bytes) {
        output->snapshot.pcm_buffer_max_used_bytes = used_bytes;
    }
    ++output->snapshot.pcm_buffer_level_samples;
    output->snapshot.pcm_buffer_average_used_bytes =
        (output->snapshot.pcm_buffer_average_used_bytes *
             (output->snapshot.pcm_buffer_level_samples - 1U) +
         used_bytes) /
        output->snapshot.pcm_buffer_level_samples;
    xSemaphoreGive(output->state_mutex);
}

static void record_external_partial_block(audio_output_i2s_t *output)
{
    if (xSemaphoreTake(output->state_mutex, pdMS_TO_TICKS(100)) != pdTRUE) {
        return;
    }
    ++output->snapshot.pcm_partial_blocks;
    xSemaphoreGive(output->state_mutex);
}

static void external_audio_task(void *context)
{
    audio_output_i2s_t *output = (audio_output_i2s_t *)context;
    uint8_t pending[AUDIO_OUTPUT_I2S_PCM_FRAME_BYTES] = {0};
    size_t pending_bytes = 0U;

    ESP_LOGI(TAG, "external PCM audio task started");

    while (output->running) {
        size_t bytes = pending_bytes;
        if (pending_bytes > 0U) {
            memcpy(output->pcm_buffer, pending, pending_bytes);
            pending_bytes = 0U;
        }

        if (bytes < output->pcm_buffer_bytes) {
            const size_t received = xStreamBufferReceive(
                output->pcm_stream,
                ((uint8_t *)output->pcm_buffer) + bytes,
                output->pcm_buffer_bytes - bytes,
                pdMS_TO_TICKS(output->config.write_timeout_ms));
            bytes += received;
        }

        if (!output->running) {
            break;
        }
        if (bytes == 0U) {
            memset(output->pcm_buffer, 0, output->pcm_buffer_bytes);
            bytes = output->pcm_buffer_bytes;
            apply_volume(
                output,
                output->pcm_buffer,
                bytes / sizeof(output->pcm_buffer[0]));

            size_t bytes_written = 0U;
            const esp_err_t err = i2s_channel_write(
                output->tx_channel,
                output->pcm_buffer,
                bytes,
                &bytes_written,
                output->config.write_timeout_ms);
            record_external_write(
                output,
                err,
                bytes_written,
                bytes,
                true);
            if (err != ESP_OK || bytes_written != bytes) {
                if (!output->running) {
                    break;
                }
                set_error(output, err != ESP_OK ? err : ESP_ERR_INVALID_SIZE);
                output->running = false;
                break;
            }
            continue;
        }

        const size_t complete_bytes =
            bytes - (bytes % AUDIO_OUTPUT_I2S_PCM_FRAME_BYTES);
        const size_t incomplete_bytes = bytes - complete_bytes;
        if (incomplete_bytes > 0U) {
            memcpy(
                pending,
                ((uint8_t *)output->pcm_buffer) + complete_bytes,
                incomplete_bytes);
            pending_bytes = incomplete_bytes;
            record_external_partial_block(output);
        }

        if (complete_bytes == 0U) {
            continue;
        }

        apply_volume(
            output,
            output->pcm_buffer,
            complete_bytes / sizeof(output->pcm_buffer[0]));

        size_t bytes_written = 0U;
        const esp_err_t err = i2s_channel_write(
            output->tx_channel,
            output->pcm_buffer,
            complete_bytes,
            &bytes_written,
            output->config.write_timeout_ms);
        record_external_write(
            output,
            err,
            bytes_written,
            complete_bytes,
            false);
        record_external_buffer_level(output);
        if (err != ESP_OK || bytes_written != complete_bytes) {
            if (!output->running) {
                break;
            }
            set_error(output, err != ESP_OK ? err : ESP_ERR_INVALID_SIZE);
            output->running = false;
            break;
        }
    }

    if (xSemaphoreTake(output->state_mutex, pdMS_TO_TICKS(100)) == pdTRUE) {
        update_runtime_locked(output);
        xSemaphoreGive(output->state_mutex);
    }
    output->task = NULL;
    xSemaphoreGive(output->stopped);
    vTaskDelete(NULL);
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
        .mode = AUDIO_OUTPUT_I2S_MODE_DIAGNOSTIC,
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
        .external_pcm_buffer_bytes = 0U,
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
        (config->mode == AUDIO_OUTPUT_I2S_MODE_DIAGNOSTIC ||
         config->mode == AUDIO_OUTPUT_I2S_MODE_EXTERNAL_PCM) &&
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
            config->task_stack_size > 0U &&
            (config->mode == AUDIO_OUTPUT_I2S_MODE_DIAGNOSTIC ||
             (config->external_pcm_buffer_bytes >=
                   AUDIO_OUTPUT_I2S_PCM_FRAME_BYTES &&
               config->external_pcm_buffer_bytes %
                       AUDIO_OUTPUT_I2S_PCM_FRAME_BYTES ==
                   0U &&
               config->external_pcm_buffer_bytes < SIZE_MAX)),
        ESP_ERR_INVALID_ARG,
        TAG,
        "invalid I2S configuration");

    const size_t pcm_buffer_bytes =
        config->dma_frame_num * 2U * sizeof(int32_t);
    ESP_LOGI(
        TAG,
        "PCM DMA allocation: requested=%zu free=%zu largest=%zu",
        pcm_buffer_bytes,
        heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA),
        heap_caps_get_largest_free_block(
            MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA));
    /*
     * This must be the first session allocation. The internal heap is also
     * used by mutexes, stream-buffer control blocks and the I2S driver. If
     * those objects are allocated first, they can fragment the last
     * DMA-capable block even when the aggregate free heap is sufficient.
     */
    int32_t *pcm_buffer = heap_caps_malloc(
        pcm_buffer_bytes,
        MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA);
    if (pcm_buffer == NULL) {
        ESP_LOGE(
            TAG,
            "create allocation failed: PCM work buffer requested=%zu bytes "
            "caps=INTERNAL|DMA",
            pcm_buffer_bytes);
        return ESP_ERR_NO_MEM;
    }

    audio_output_i2s_t *created = calloc(1, sizeof(*created));
    if (created == NULL) {
        ESP_LOGE(
            TAG,
            "create allocation failed: output structure requested=%zu bytes",
            sizeof(*created));
        heap_caps_free(pcm_buffer);
        return ESP_ERR_NO_MEM;
    }

    created->config = *config;
    created->pcm_buffer = pcm_buffer;
    created->pcm_buffer_bytes = pcm_buffer_bytes;
    created->pcm_format = (audio_output_i2s_pcm_format_config_t) {
        .sample_rate_hz = config->sample_rate_hz,
        .channels = 2U,
        .sample_format = AUDIO_OUTPUT_I2S_PCM_FORMAT_S32_LE,
        .bits_per_sample = config->data_bit_width,
        .slot_bit_width = config->slot_bit_width,
    };
    created->state_mutex = xSemaphoreCreateMutex();
    created->stopped = xSemaphoreCreateBinary();
    if (config->mode == AUDIO_OUTPUT_I2S_MODE_EXTERNAL_PCM) {
        const size_t stream_storage_bytes =
            config->external_pcm_buffer_bytes +
            AUDIO_OUTPUT_I2S_STREAM_STORAGE_OVERHEAD_BYTES;
        created->pcm_stream_control = heap_caps_calloc(
            1U,
            sizeof(*created->pcm_stream_control),
            AUDIO_OUTPUT_I2S_STREAM_CONTROL_CAPS);
        created->pcm_stream_storage = heap_caps_malloc(
            stream_storage_bytes,
            AUDIO_OUTPUT_I2S_STREAM_STORAGE_CAPS);
        if (created->pcm_stream_control == NULL) {
            ESP_LOGE(
                TAG,
                "create allocation failed: PCM stream control requested=%zu "
                "bytes caps=INTERNAL|8BIT",
                sizeof(*created->pcm_stream_control));
        }
        if (created->pcm_stream_storage == NULL) {
            ESP_LOGE(
                TAG,
                "create allocation failed: PCM stream storage requested=%zu "
                "bytes caps=SPIRAM|8BIT",
                stream_storage_bytes);
        }
        if (created->pcm_stream_control != NULL &&
            created->pcm_stream_storage != NULL) {
            created->pcm_stream = xStreamBufferCreateStatic(
                stream_storage_bytes,
                AUDIO_OUTPUT_I2S_PCM_FRAME_BYTES,
                created->pcm_stream_storage,
                created->pcm_stream_control);
            if (created->pcm_stream == NULL) {
                ESP_LOGE(
                    TAG,
                    "create failed: xStreamBufferCreateStatic returned NULL "
                    "capacity=%zu storage=%zu",
                    config->external_pcm_buffer_bytes,
                    stream_storage_bytes);
            }
        }
    }
    const bool state_mutex_failed = created->state_mutex == NULL;
    const bool stopped_failed = created->stopped == NULL;
    const bool pcm_buffer_failed = created->pcm_buffer == NULL;
    const bool pcm_stream_failed =
        config->mode == AUDIO_OUTPUT_I2S_MODE_EXTERNAL_PCM &&
        created->pcm_stream == NULL;
    if (state_mutex_failed) {
        ESP_LOGE(
            TAG,
            "create allocation failed: state mutex");
    }
    if (stopped_failed) {
        ESP_LOGE(
            TAG,
            "create allocation failed: stopped semaphore");
    }
    if (pcm_stream_failed) {
        ESP_LOGE(
            TAG,
            "create failed: PCM stream capacity=%zu storage=%zu "
            "trigger=%u control_caps=INTERNAL|8BIT storage_caps=SPIRAM|8BIT",
            config->external_pcm_buffer_bytes,
            config->external_pcm_buffer_bytes +
                AUDIO_OUTPUT_I2S_STREAM_STORAGE_OVERHEAD_BYTES,
            (unsigned)AUDIO_OUTPUT_I2S_PCM_FRAME_BYTES);
    }
    if (pcm_buffer_failed) {
        ESP_LOGE(
            TAG,
            "create allocation failed: PCM work buffer requested=%zu bytes "
            "caps=INTERNAL|DMA",
            created->pcm_buffer_bytes);
    }
    if (state_mutex_failed ||
        stopped_failed ||
        pcm_buffer_failed ||
        pcm_stream_failed) {
        if (created->state_mutex != NULL) {
            vSemaphoreDelete(created->state_mutex);
        }
        if (created->stopped != NULL) {
            vSemaphoreDelete(created->stopped);
        }
        if (created->pcm_buffer != NULL) {
            heap_caps_free(created->pcm_buffer);
        }
        if (created->pcm_stream != NULL) {
            vStreamBufferDelete(created->pcm_stream);
        }
        heap_caps_free(created->pcm_stream_control);
        heap_caps_free(created->pcm_stream_storage);
        free(created);
        return ESP_ERR_NO_MEM;
    }

    created->snapshot = (audio_output_i2s_snapshot_t) {
        .state = AUDIO_OUTPUT_I2S_STATE_UNINITIALIZED,
        .mode = config->mode,
        .pattern = AUDIO_OUTPUT_I2S_PATTERN_SILENCE,
        .sample_rate_hz = config->sample_rate_hz,
        .tone_frequency_hz = config->tone_frequency_hz,
        .data_bit_width = config->data_bit_width,
        .slot_bit_width = config->slot_bit_width,
        .dma_desc_num = config->dma_desc_num,
        .dma_frame_num = config->dma_frame_num,
        .stage_duration_ms = config->stage_duration_ms,
        .pcm_buffer_bytes = config->mode == AUDIO_OUTPUT_I2S_MODE_EXTERNAL_PCM
            ? config->external_pcm_buffer_bytes
            : created->pcm_buffer_bytes,
        .volume_percent = 100U,
        .last_error = ESP_OK,
    };
    created->volume_q15 = 32768U;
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
        ESP_LOGE(
            TAG,
            "initialize driver operation=i2s_new_channel failed: "
            "err=%s(%d) dma_desc=%" PRIu32 " dma_frames=%" PRIu32,
            esp_err_to_name(err),
            (int)err,
            output->config.dma_desc_num,
            output->config.dma_frame_num);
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
        ESP_LOGE(
            TAG,
            "initialize driver operation=i2s_channel_init_std_mode failed: "
            "err=%s(%d) dma_desc=%" PRIu32 " dma_frames=%" PRIu32,
            esp_err_to_name(err),
            (int)err,
            output->config.dma_desc_num,
            output->config.dma_frame_num);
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
    TaskFunction_t task_function =
        output->config.mode == AUDIO_OUTPUT_I2S_MODE_EXTERNAL_PCM
            ? external_audio_task
            : audio_task;
    const char *task_name =
        output->config.mode == AUDIO_OUTPUT_I2S_MODE_EXTERNAL_PCM
            ? "audio_pcm"
            : "audio_i2s";
    if (xTaskCreate(
            task_function,
            task_name,
            output->config.task_stack_size,
            output,
            output->config.task_priority,
            &output->task) != pdPASS) {
        output->running = false;
        output->task_started = false;
        const esp_err_t disable_err =
            i2s_channel_disable(output->tx_channel);
        if (disable_err == ESP_OK ||
            disable_err == ESP_ERR_INVALID_STATE) {
            output->channel_enabled = false;
        }
        set_error(output, ESP_ERR_NO_MEM);
        return ESP_ERR_NO_MEM;
    }
    ESP_LOGI(
        TAG,
        "%s playback started",
        output->config.mode == AUDIO_OUTPUT_I2S_MODE_EXTERNAL_PCM
            ? "external PCM"
            : "diagnostic");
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

static bool valid_pcm_format(
    const audio_output_i2s_pcm_format_config_t *format)
{
    return format != NULL &&
           format->sample_rate_hz > 0U &&
           format->channels == 2U &&
           format->sample_format == AUDIO_OUTPUT_I2S_PCM_FORMAT_S32_LE &&
           format->bits_per_sample == 32U &&
           format->slot_bit_width == 32U;
}

esp_err_t audio_output_i2s_set_format(
    audio_output_i2s_t *output,
    const audio_output_i2s_pcm_format_config_t *format)
{
    ESP_RETURN_ON_FALSE(
        output != NULL && valid_pcm_format(format),
        ESP_ERR_INVALID_ARG,
        TAG,
        "invalid PCM format");

    if (xSemaphoreTake(output->state_mutex, pdMS_TO_TICKS(100)) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }
    const bool running = output->running || output->task_started;
    const bool initialized = output->tx_channel != NULL;
    const audio_output_i2s_state_t state = output->snapshot.state;
    xSemaphoreGive(output->state_mutex);

    if (running ||
        (initialized &&
         state != AUDIO_OUTPUT_I2S_STATE_READY &&
         state != AUDIO_OUTPUT_I2S_STATE_STOPPED)) {
        return ESP_ERR_INVALID_STATE;
    }

    if (initialized) {
        i2s_std_clk_config_t clock_config =
            I2S_STD_CLK_DEFAULT_CONFIG(format->sample_rate_hz);
        if (xSemaphoreTake(output->state_mutex, pdMS_TO_TICKS(100)) !=
            pdTRUE) {
            return ESP_ERR_TIMEOUT;
        }
        /*
         * Keep the component state lock while the driver configuration is
         * changed. The snapshot path reads mode_cfg under the same lock, so
         * it cannot observe a partially updated standard-mode configuration.
         */
        if (output->running || output->task_started ||
            output->tx_channel == NULL ||
            (output->snapshot.state != AUDIO_OUTPUT_I2S_STATE_READY &&
             output->snapshot.state != AUDIO_OUTPUT_I2S_STATE_STOPPED)) {
            xSemaphoreGive(output->state_mutex);
            return ESP_ERR_INVALID_STATE;
        }
        const esp_err_t err = i2s_channel_reconfig_std_clock(
            output->tx_channel,
            &clock_config);
        if (err != ESP_OK) {
            output->snapshot.last_error = err;
            output->snapshot.state = AUDIO_OUTPUT_I2S_STATE_ERROR;
            xSemaphoreGive(output->state_mutex);
            return err;
        }
        output->snapshot.sample_rate_hz = format->sample_rate_hz;
        output->snapshot.last_error = ESP_OK;
        xSemaphoreGive(output->state_mutex);
    }

    output->config.sample_rate_hz = format->sample_rate_hz;
    output->pcm_format = *format;
    output->phase_increment = (uint32_t)(
        ((uint64_t)output->config.tone_frequency_hz << 32) /
        output->config.sample_rate_hz);
    if (xSemaphoreTake(output->state_mutex, pdMS_TO_TICKS(100)) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }
    output->snapshot.sample_rate_hz = format->sample_rate_hz;
    output->snapshot.last_error = ESP_OK;
    xSemaphoreGive(output->state_mutex);
    return ESP_OK;
}

esp_err_t audio_output_i2s_write_pcm(
    audio_output_i2s_t *output,
    const void *data,
    size_t bytes,
    TickType_t timeout_ticks)
{
    ESP_RETURN_ON_FALSE(
        output != NULL && data != NULL && bytes > 0U,
        ESP_ERR_INVALID_ARG,
        TAG,
        "invalid PCM write arguments");
    ESP_RETURN_ON_FALSE(
        output->config.mode == AUDIO_OUTPUT_I2S_MODE_EXTERNAL_PCM &&
            output->pcm_stream != NULL &&
            bytes % AUDIO_OUTPUT_I2S_PCM_FRAME_BYTES == 0U,
        ESP_ERR_INVALID_ARG,
        TAG,
        "PCM write requires external stereo S32 mode");

    const size_t sent = xStreamBufferSend(
        output->pcm_stream,
        data,
        bytes,
        timeout_ticks);
    if (sent != bytes) {
        return ESP_ERR_TIMEOUT;
    }
    if (xSemaphoreTake(output->state_mutex, pdMS_TO_TICKS(100)) ==
        pdTRUE) {
        const uint64_t now_us = (uint64_t)esp_timer_get_time();
        if (output->snapshot.pcm_last_received_at_us > 0U &&
            now_us > output->snapshot.pcm_last_received_at_us) {
            const uint64_t gap_us =
                now_us - output->snapshot.pcm_last_received_at_us;
            if (gap_us > output->snapshot.pcm_max_gap_us) {
                output->snapshot.pcm_max_gap_us = gap_us;
            }
        }
        output->snapshot.pcm_bytes_produced += bytes;
        output->snapshot.pcm_last_received_at_us = now_us;
        output->snapshot.pcm_buffer_used_bytes =
            xStreamBufferBytesAvailable(output->pcm_stream);
        const size_t used_bytes = output->snapshot.pcm_buffer_used_bytes;
        if (output->snapshot.pcm_buffer_level_samples == 0U ||
            used_bytes < output->snapshot.pcm_buffer_min_used_bytes) {
            output->snapshot.pcm_buffer_min_used_bytes = used_bytes;
        }
        if (used_bytes > output->snapshot.pcm_buffer_max_used_bytes) {
            output->snapshot.pcm_buffer_max_used_bytes = used_bytes;
        }
        ++output->snapshot.pcm_buffer_level_samples;
        output->snapshot.pcm_buffer_average_used_bytes =
            (output->snapshot.pcm_buffer_average_used_bytes *
                 (output->snapshot.pcm_buffer_level_samples - 1U) +
             used_bytes) /
            output->snapshot.pcm_buffer_level_samples;
        xSemaphoreGive(output->state_mutex);
    }
    return ESP_OK;
}

esp_err_t audio_output_i2s_flush(audio_output_i2s_t *output)
{
    ESP_RETURN_ON_FALSE(
        output != NULL && output->pcm_stream != NULL,
        ESP_ERR_INVALID_ARG,
        TAG,
        "PCM stream is unavailable");
    if (output->running || output->task_started) {
        return ESP_ERR_INVALID_STATE;
    }
    if (xStreamBufferReset(output->pcm_stream) != pdPASS) {
        return ESP_ERR_INVALID_STATE;
    }
    if (xSemaphoreTake(output->state_mutex, pdMS_TO_TICKS(100)) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }
    output->snapshot.pcm_buffer_used_bytes = 0U;
    xSemaphoreGive(output->state_mutex);
    return ESP_OK;
}

esp_err_t audio_output_i2s_set_volume(
    audio_output_i2s_t *output,
    uint8_t volume_percent)
{
    ESP_RETURN_ON_FALSE(
        output != NULL && volume_percent <= 100U,
        ESP_ERR_INVALID_ARG,
        TAG,
        "invalid volume");
    output->volume_q15 = (uint32_t)volume_percent * 32768U / 100U;
    if (xSemaphoreTake(output->state_mutex, pdMS_TO_TICKS(100)) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }
    output->snapshot.volume_percent = volume_percent;
    xSemaphoreGive(output->state_mutex);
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

static void capture_driver_info_locked(
    audio_output_i2s_t *output,
    audio_output_i2s_snapshot_t *snapshot)
{
    snapshot->driver_clock_valid = false;
    snapshot->driver_is_enabled = false;
    snapshot->driver_sample_rate_hz = 0U;
    snapshot->driver_bclk_hz = 0U;
    snapshot->driver_mclk_hz = 0U;
    snapshot->driver_sclk_hz = 0U;
    snapshot->driver_mclk_multiple = 0U;
    snapshot->driver_bclk_div = 0U;
    snapshot->driver_slot_bit_width = 0U;
    snapshot->driver_slot_mode = 0U;

    if (output->tx_channel == NULL) {
        return;
    }

    i2s_chan_info_t channel_info = {0};
    if (i2s_channel_get_info(output->tx_channel, &channel_info) != ESP_OK) {
        return;
    }

    snapshot->driver_is_enabled = channel_info.is_enabled;
    if (channel_info.mode != I2S_COMM_MODE_STD ||
        channel_info.mode_cfg == NULL) {
        return;
    }

    const i2s_std_config_t *std_config =
        (const i2s_std_config_t *)channel_info.mode_cfg;
    snapshot->driver_clock_valid = true;
    snapshot->driver_sample_rate_hz = std_config->clk_cfg.sample_rate_hz;
    snapshot->driver_bclk_hz = channel_info.bclk_hz;
    snapshot->driver_mclk_hz = channel_info.mclk_hz;
    snapshot->driver_sclk_hz = channel_info.sclk_hz;
    snapshot->driver_mclk_multiple =
        (uint32_t)std_config->clk_cfg.mclk_multiple;
    snapshot->driver_bclk_div = std_config->clk_cfg.bclk_div;
    snapshot->driver_slot_bit_width =
        (uint32_t)std_config->slot_cfg.slot_bit_width;
    snapshot->driver_slot_mode = (uint32_t)std_config->slot_cfg.slot_mode;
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
    capture_driver_info_locked(output, &output->snapshot);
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
    if (output->pcm_stream != NULL) {
        vStreamBufferDelete(output->pcm_stream);
    }
    heap_caps_free(output->pcm_stream_control);
    heap_caps_free(output->pcm_stream_storage);
    heap_caps_free(output->pcm_buffer);
    free(output);
    return ESP_OK;
}
