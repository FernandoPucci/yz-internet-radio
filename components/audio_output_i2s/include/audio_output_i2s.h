#pragma once

#include "driver/gpio.h"
#include "esp_err.h"
#include "freertos/FreeRTOS.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define AUDIO_OUTPUT_I2S_DEFAULT_SAMPLE_RATE_HZ 48000U
#define AUDIO_OUTPUT_I2S_DEFAULT_TONE_FREQUENCY_HZ 1000U
#define AUDIO_OUTPUT_I2S_DEFAULT_DATA_BIT_WIDTH 32U
#define AUDIO_OUTPUT_I2S_DEFAULT_SLOT_BIT_WIDTH 32U
#define AUDIO_OUTPUT_I2S_DEFAULT_DMA_DESC_NUM 4U
#define AUDIO_OUTPUT_I2S_DEFAULT_DMA_FRAME_NUM 256U
#define AUDIO_OUTPUT_I2S_DEFAULT_STAGE_DURATION_MS 2500U
#define AUDIO_OUTPUT_I2S_DEFAULT_FADE_SAMPLES 240U
#define AUDIO_OUTPUT_I2S_DEFAULT_WRITE_TIMEOUT_MS 100U
#define AUDIO_OUTPUT_I2S_DEFAULT_TASK_STACK_SIZE 4096U
/*
 * The external PCM task must be able to drain the stream promptly when the
 * AAC decoder is running a costly frame. A missed I2S block is audible even
 * when the decoder eventually catches up.
 */
#define AUDIO_OUTPUT_I2S_DEFAULT_TASK_PRIORITY 8U
#define AUDIO_OUTPUT_I2S_PCM_FRAME_BYTES 8U

typedef enum {
    AUDIO_OUTPUT_I2S_MODE_DIAGNOSTIC = 0,
    AUDIO_OUTPUT_I2S_MODE_EXTERNAL_PCM,
} audio_output_i2s_mode_t;

typedef enum {
    AUDIO_OUTPUT_I2S_PCM_FORMAT_S32_LE = 0,
} audio_output_i2s_pcm_format_t;

typedef struct audio_output_i2s audio_output_i2s_t;

typedef enum {
    AUDIO_OUTPUT_I2S_STATE_UNINITIALIZED = 0,
    AUDIO_OUTPUT_I2S_STATE_INITIALIZING,
    AUDIO_OUTPUT_I2S_STATE_READY,
    AUDIO_OUTPUT_I2S_STATE_RUNNING,
    AUDIO_OUTPUT_I2S_STATE_STOPPED,
    AUDIO_OUTPUT_I2S_STATE_ERROR,
} audio_output_i2s_state_t;

typedef enum {
    AUDIO_OUTPUT_I2S_PATTERN_SILENCE = 0,
    AUDIO_OUTPUT_I2S_PATTERN_LEFT_ONLY,
    AUDIO_OUTPUT_I2S_PATTERN_RIGHT_ONLY,
    AUDIO_OUTPUT_I2S_PATTERN_STEREO,
} audio_output_i2s_pattern_t;

typedef struct {
    audio_output_i2s_mode_t mode;
    gpio_num_t bclk_gpio;
    gpio_num_t ws_gpio;
    gpio_num_t dout_gpio;
    uint32_t sample_rate_hz;
    uint32_t tone_frequency_hz;
    uint32_t data_bit_width;
    uint32_t slot_bit_width;
    uint32_t dma_desc_num;
    uint32_t dma_frame_num;
    uint32_t stage_duration_ms;
    uint32_t fade_samples;
    uint32_t write_timeout_ms;
    uint32_t task_stack_size;
    UBaseType_t task_priority;
    size_t external_pcm_buffer_bytes;
} audio_output_i2s_config_t;

typedef struct {
    audio_output_i2s_state_t state;
    audio_output_i2s_mode_t mode;
    audio_output_i2s_pattern_t pattern;
    bool left_active;
    bool right_active;
    bool driver_clock_valid;
    bool driver_is_enabled;
    uint32_t sample_rate_hz;
    uint32_t driver_sample_rate_hz;
    uint32_t driver_bclk_hz;
    uint32_t driver_mclk_hz;
    uint32_t driver_sclk_hz;
    uint32_t driver_mclk_multiple;
    uint32_t driver_bclk_div;
    uint32_t driver_slot_bit_width;
    uint32_t driver_slot_mode;
    uint32_t tone_frequency_hz;
    uint32_t data_bit_width;
    uint32_t slot_bit_width;
    uint32_t dma_desc_num;
    uint32_t dma_frame_num;
    uint32_t stage_duration_ms;
    uint32_t runtime_ms;
    uint32_t cycle_count;
    uint64_t frames_sent;
    uint64_t write_calls;
    uint64_t write_failures;
    uint64_t write_timeouts;
    uint64_t pcm_bytes_produced;
    uint64_t pcm_bytes_written;
    uint64_t pcm_underflows;
    uint64_t pcm_write_blocks;
    uint64_t pcm_silence_blocks;
    uint64_t pcm_empty_reads;
    uint64_t pcm_partial_blocks;
    uint64_t pcm_max_gap_us;
    uint64_t pcm_last_received_at_us;
    uint64_t pcm_last_write_at_us;
    uint64_t pcm_max_write_interval_us;
    size_t pcm_buffer_bytes;
    size_t pcm_buffer_used_bytes;
    size_t pcm_buffer_min_used_bytes;
    size_t pcm_buffer_max_used_bytes;
    size_t pcm_buffer_average_used_bytes;
    uint64_t pcm_buffer_level_samples;
    uint8_t volume_percent;
    esp_err_t last_error;
} audio_output_i2s_snapshot_t;

typedef struct {
    uint32_t sample_rate_hz;
    uint8_t channels;
    audio_output_i2s_pcm_format_t sample_format;
    uint8_t bits_per_sample;
    uint8_t slot_bit_width;
} audio_output_i2s_pcm_format_config_t;

void audio_output_i2s_config_default(audio_output_i2s_config_t *config);

esp_err_t audio_output_i2s_create(
    audio_output_i2s_t **output,
    const audio_output_i2s_config_t *config);

esp_err_t audio_output_i2s_initialize(audio_output_i2s_t *output);
esp_err_t audio_output_i2s_start(audio_output_i2s_t *output);
esp_err_t audio_output_i2s_stop(audio_output_i2s_t *output);
esp_err_t audio_output_i2s_set_format(
    audio_output_i2s_t *output,
    const audio_output_i2s_pcm_format_config_t *format);
esp_err_t audio_output_i2s_write_pcm(
    audio_output_i2s_t *output,
    const void *data,
    size_t bytes,
    TickType_t timeout_ticks);
esp_err_t audio_output_i2s_flush(audio_output_i2s_t *output);
esp_err_t audio_output_i2s_set_volume(
    audio_output_i2s_t *output,
    uint8_t volume_percent);
esp_err_t audio_output_i2s_toggle(audio_output_i2s_t *output);
esp_err_t audio_output_i2s_get_snapshot(
    audio_output_i2s_t *output,
    audio_output_i2s_snapshot_t *snapshot);
esp_err_t audio_output_i2s_destroy(audio_output_i2s_t *output);
