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

typedef enum {
    AUDIO_DECODER_ADTS_REJECT_NONE = 0,
    AUDIO_DECODER_ADTS_REJECT_HEADER_INCOMPLETE,
    AUDIO_DECODER_ADTS_REJECT_SAMPLING_FREQUENCY,
    AUDIO_DECODER_ADTS_REJECT_HEADER_LENGTH,
    AUDIO_DECODER_ADTS_REJECT_FRAME_LENGTH,
} audio_decoder_adts_reject_reason_t;

typedef enum {
    AUDIO_DECODER_INVALID_SIZE_REASON_NONE = 0,
    AUDIO_DECODER_INVALID_SIZE_REASON_RESYNC_FAILURE,
    AUDIO_DECODER_INVALID_SIZE_REASON_RESYNC_NO_REDUCTION,
    AUDIO_DECODER_INVALID_SIZE_REASON_INPUT_OVERFLOW,
    AUDIO_DECODER_INVALID_SIZE_REASON_GROWTH_UINT32,
    AUDIO_DECODER_INVALID_SIZE_REASON_GROWTH_CAPACITY,
    AUDIO_DECODER_INVALID_SIZE_REASON_NEEDED_SIZE_ZERO,
} audio_decoder_invalid_size_reason_t;

typedef struct {
    bool captured;
    size_t input_size;
    size_t input_capacity;
    size_t last_received_bytes;
    size_t last_accepted_bytes;
    size_t last_candidate_offset;
    size_t last_frame_length;
    bool last_adts_header_valid;
    bool last_frame_length_valid;
    size_t last_process_bytes;
    uint8_t last_adts_header[7];
    uint32_t last_raw_consumed;
    uint32_t last_decoded_size;
    uint32_t last_needed_size;
    bool last_library_result_valid;
    int32_t last_library_error;
    audio_decoder_adts_reject_reason_t last_adts_rejection_reason;
    audio_decoder_invalid_size_reason_t last_invalid_size_reason;
    uint64_t process_calls;
    uint64_t adts_candidate_count;
    uint64_t adts_rejected_count;
    uint64_t data_lack_count;
    uint64_t data_lack_streak;
    uint64_t no_progress_count;
    uint64_t invalid_size_resync_failure_count;
    uint64_t invalid_size_resync_no_reduction_count;
    uint64_t invalid_size_input_overflow_count;
    uint64_t invalid_size_growth_count;
    uint64_t invalid_size_capacity_count;
    uint64_t invalid_size_needed_size_zero_count;
    uint64_t max_input_size;
    uint64_t largest_process_time_us;
    uint64_t data_lack_first_at_us;
    uint64_t data_lack_streak_duration_us;
} audio_decoder_diagnostics_t;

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
esp_err_t audio_decoder_get_diagnostics(
    audio_decoder_t *decoder,
    audio_decoder_diagnostics_t *diagnostics);
esp_err_t audio_decoder_flush(audio_decoder_t *decoder);
esp_err_t audio_decoder_destroy(audio_decoder_t *decoder);
