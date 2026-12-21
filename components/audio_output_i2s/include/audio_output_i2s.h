#pragma once

#include "driver/gpio.h"
#include "esp_err.h"
#include "freertos/FreeRTOS.h"

#include <stdbool.h>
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
#define AUDIO_OUTPUT_I2S_DEFAULT_TASK_PRIORITY 6U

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
} audio_output_i2s_config_t;

typedef struct {
    audio_output_i2s_state_t state;
    audio_output_i2s_pattern_t pattern;
    bool left_active;
    bool right_active;
    uint32_t sample_rate_hz;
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
    esp_err_t last_error;
} audio_output_i2s_snapshot_t;

void audio_output_i2s_config_default(audio_output_i2s_config_t *config);

esp_err_t audio_output_i2s_create(
    audio_output_i2s_t **output,
    const audio_output_i2s_config_t *config);

esp_err_t audio_output_i2s_initialize(audio_output_i2s_t *output);
esp_err_t audio_output_i2s_start(audio_output_i2s_t *output);
esp_err_t audio_output_i2s_stop(audio_output_i2s_t *output);
esp_err_t audio_output_i2s_toggle(audio_output_i2s_t *output);
esp_err_t audio_output_i2s_get_snapshot(
    audio_output_i2s_t *output,
    audio_output_i2s_snapshot_t *snapshot);
esp_err_t audio_output_i2s_destroy(audio_output_i2s_t *output);
