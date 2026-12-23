#pragma once

#include "esp_err.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct audio_decoder audio_decoder_t;

typedef enum {
    AUDIO_DECODER_CODEC_AAC = 0,
} audio_decoder_codec_t;

typedef enum {
    AUDIO_DECODER_SAMPLE_FORMAT_S16_LE = 0,
} audio_decoder_sample_format_t;

typedef struct {
    audio_decoder_codec_t codec;
    uint32_t sample_rate_hz;
    uint8_t channels;
    uint8_t bits_per_sample;
    audio_decoder_sample_format_t sample_format;
    uint32_t bitrate_bps;
} audio_decoder_format_t;

typedef struct {
    audio_decoder_codec_t codec;
    bool enable_aac_plus;
    size_t input_buffer_bytes;
    size_t output_buffer_bytes;
} audio_decoder_config_t;

typedef esp_err_t (*audio_decoder_pcm_sink_t)(
    const uint8_t *pcm,
    size_t bytes,
    const audio_decoder_format_t *format,
    void *context);

void audio_decoder_config_default(audio_decoder_config_t *config);

esp_err_t audio_decoder_create(
    audio_decoder_t **decoder,
    const audio_decoder_config_t *config);
esp_err_t audio_decoder_initialize(audio_decoder_t *decoder);
esp_err_t audio_decoder_process(
    audio_decoder_t *decoder,
    const uint8_t *data,
    size_t bytes,
    audio_decoder_pcm_sink_t sink,
    void *context,
    size_t *accepted_bytes);
esp_err_t audio_decoder_get_format(
    audio_decoder_t *decoder,
    audio_decoder_format_t *format);
esp_err_t audio_decoder_flush(audio_decoder_t *decoder);
esp_err_t audio_decoder_destroy(audio_decoder_t *decoder);
