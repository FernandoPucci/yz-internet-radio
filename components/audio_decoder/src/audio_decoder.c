#include "audio_decoder/audio_decoder.h"

#include "decoder/esp_audio_dec_default.h"
#include "impl/esp_aac_dec.h"
#include "simple_dec/esp_audio_simple_dec.h"
#include "simple_dec/esp_audio_simple_dec_default.h"
#include "esp_check.h"
#include "esp_log.h"
#include "esp_timer.h"

#include <inttypes.h>
#include <stdlib.h>
#include <stdatomic.h>
#include <string.h>

static const char *TAG = "audio_decoder";

#define AUDIO_DECODER_DEFAULT_INPUT_BUFFER_BYTES 16384U
#define AUDIO_DECODER_DEFAULT_OUTPUT_BUFFER_BYTES 8192U
#define AUDIO_DECODER_MAX_INPUT_BUFFER_BYTES 65536U
#define AUDIO_DECODER_MAX_PROCESS_INPUT_BYTES 8192U
#define AUDIO_DECODER_MAX_FRAMES_PER_PROCESS 8U
#define AUDIO_DECODER_MAX_FRAME_DECODE_TIME_US 250000LL

struct audio_decoder {
    audio_decoder_config_t config;
    uint8_t *input_buffer;
    size_t input_size;
    size_t input_capacity;
    uint8_t *output_buffer;
    size_t output_capacity;
    esp_audio_simple_dec_handle_t simple_decoder;
    audio_decoder_format_t format;
    bool initialized;
    bool format_valid;
    atomic_uint_fast64_t input_size_observed;
    atomic_uint_fast64_t input_capacity_observed;
    atomic_uint_fast64_t last_received_bytes;
    atomic_uint_fast64_t last_accepted_bytes;
    atomic_uint_fast64_t last_candidate_offset;
    atomic_uint_fast64_t last_frame_length;
    atomic_bool last_adts_header_valid;
    atomic_bool last_frame_length_valid;
    atomic_uint_fast64_t last_process_bytes;
    atomic_uint_fast64_t last_adts_header;
    atomic_uint_fast64_t last_raw_consumed;
    atomic_uint_fast64_t last_decoded_size;
    atomic_uint_fast64_t last_needed_size;
    atomic_bool last_library_result_valid;
    atomic_int last_library_error;
    atomic_uint_fast32_t last_adts_reject_reason;
    atomic_uint_fast32_t last_invalid_size_reason;
    atomic_uint_fast64_t process_calls;
    atomic_uint_fast64_t adts_candidate_count;
    atomic_uint_fast64_t adts_rejected_count;
    atomic_uint_fast64_t data_lack_count;
    atomic_uint_fast64_t data_lack_streak;
    atomic_uint_fast64_t no_progress_count;
    atomic_uint_fast64_t invalid_size_resync_failure_count;
    atomic_uint_fast64_t invalid_size_resync_no_reduction_count;
    atomic_uint_fast64_t invalid_size_input_overflow_count;
    atomic_uint_fast64_t invalid_size_growth_count;
    atomic_uint_fast64_t invalid_size_capacity_count;
    atomic_uint_fast64_t invalid_size_needed_size_zero_count;
    atomic_uint_fast64_t largest_input_size;
    atomic_uint_fast64_t largest_process_time_us;
    atomic_uint_fast64_t data_lack_first_at_us;
};

static bool s_default_decoders_registered;

static const char *decoder_error_name(esp_audio_err_t error)
{
    switch (error) {
    case ESP_AUDIO_ERR_CONTINUE:
        return "ESP_AUDIO_ERR_CONTINUE";
    case ESP_AUDIO_ERR_OK:
        return "ESP_AUDIO_ERR_OK";
    case ESP_AUDIO_ERR_FAIL:
        return "ESP_AUDIO_ERR_FAIL";
    case ESP_AUDIO_ERR_MEM_LACK:
        return "ESP_AUDIO_ERR_MEM_LACK";
    case ESP_AUDIO_ERR_DATA_LACK:
        return "ESP_AUDIO_ERR_DATA_LACK";
    case ESP_AUDIO_ERR_HEADER_PARSE:
        return "ESP_AUDIO_ERR_HEADER_PARSE";
    case ESP_AUDIO_ERR_INVALID_PARAMETER:
        return "ESP_AUDIO_ERR_INVALID_PARAMETER";
    case ESP_AUDIO_ERR_ALREADY_EXIST:
        return "ESP_AUDIO_ERR_ALREADY_EXIST";
    case ESP_AUDIO_ERR_NOT_SUPPORT:
        return "ESP_AUDIO_ERR_NOT_SUPPORT";
    case ESP_AUDIO_ERR_BUFF_NOT_ENOUGH:
        return "ESP_AUDIO_ERR_BUFF_NOT_ENOUGH";
    case ESP_AUDIO_ERR_NOT_FOUND:
        return "ESP_AUDIO_ERR_NOT_FOUND";
    default:
        return "ESP_AUDIO_ERR_UNKNOWN";
    }
}

static const char *decoder_error_class(esp_audio_err_t error)
{
    switch (error) {
    case ESP_AUDIO_ERR_MEM_LACK:
        return "allocation";
    case ESP_AUDIO_ERR_INVALID_PARAMETER:
        return "configuration";
    case ESP_AUDIO_ERR_NOT_SUPPORT:
    case ESP_AUDIO_ERR_NOT_FOUND:
    case ESP_AUDIO_ERR_ALREADY_EXIST:
        return "registration";
    case ESP_AUDIO_ERR_DATA_LACK:
    case ESP_AUDIO_ERR_BUFF_NOT_ENOUGH:
        return "buffer_or_input";
    case ESP_AUDIO_ERR_OK:
        return "success";
    default:
        return "codec";
    }
}

static esp_err_t map_decoder_error(esp_audio_err_t error)
{
    switch (error) {
    case ESP_AUDIO_ERR_MEM_LACK:
        return ESP_ERR_NO_MEM;
    case ESP_AUDIO_ERR_INVALID_PARAMETER:
        return ESP_ERR_INVALID_ARG;
    case ESP_AUDIO_ERR_DATA_LACK:
        return ESP_ERR_INVALID_SIZE;
    case ESP_AUDIO_ERR_NOT_SUPPORT:
        return ESP_ERR_NOT_SUPPORTED;
    case ESP_AUDIO_ERR_BUFF_NOT_ENOUGH:
        return ESP_ERR_INVALID_SIZE;
    case ESP_AUDIO_ERR_OK:
        return ESP_OK;
    case ESP_AUDIO_ERR_FAIL:
    case ESP_AUDIO_ERR_HEADER_PARSE:
    default:
        return ESP_FAIL;
    }
}

static void initialize_decoder_diagnostics(audio_decoder_t *decoder)
{
    atomic_init(&decoder->input_size_observed, 0U);
    atomic_init(&decoder->input_capacity_observed, 0U);
    atomic_init(&decoder->last_received_bytes, 0U);
    atomic_init(&decoder->last_accepted_bytes, 0U);
    atomic_init(&decoder->last_candidate_offset, 0U);
    atomic_init(&decoder->last_frame_length, 0U);
    atomic_init(&decoder->last_adts_header_valid, false);
    atomic_init(&decoder->last_frame_length_valid, false);
    atomic_init(&decoder->last_process_bytes, 0U);
    atomic_init(&decoder->last_adts_header, 0U);
    atomic_init(&decoder->last_raw_consumed, 0U);
    atomic_init(&decoder->last_decoded_size, 0U);
    atomic_init(&decoder->last_needed_size, 0U);
    atomic_init(&decoder->last_library_result_valid, false);
    atomic_init(&decoder->last_library_error, 0);
    atomic_init(
        &decoder->last_adts_reject_reason,
        AUDIO_DECODER_ADTS_REJECT_NONE);
    atomic_init(
        &decoder->last_invalid_size_reason,
        AUDIO_DECODER_INVALID_SIZE_REASON_NONE);
    atomic_init(&decoder->process_calls, 0U);
    atomic_init(&decoder->adts_candidate_count, 0U);
    atomic_init(&decoder->adts_rejected_count, 0U);
    atomic_init(&decoder->data_lack_count, 0U);
    atomic_init(&decoder->data_lack_streak, 0U);
    atomic_init(&decoder->no_progress_count, 0U);
    atomic_init(&decoder->invalid_size_resync_failure_count, 0U);
    atomic_init(&decoder->invalid_size_resync_no_reduction_count, 0U);
    atomic_init(&decoder->invalid_size_input_overflow_count, 0U);
    atomic_init(&decoder->invalid_size_growth_count, 0U);
    atomic_init(&decoder->invalid_size_capacity_count, 0U);
    atomic_init(&decoder->invalid_size_needed_size_zero_count, 0U);
    atomic_init(&decoder->largest_input_size, 0U);
    atomic_init(&decoder->largest_process_time_us, 0U);
    atomic_init(&decoder->data_lack_first_at_us, 0U);
}

static void record_largest(
    atomic_uint_fast64_t *target,
    uint64_t value)
{
    if (value > atomic_load_explicit(target, memory_order_relaxed)) {
        atomic_store_explicit(target, value, memory_order_relaxed);
    }
}

static uint64_t pack_adts_header(
    const uint8_t *data,
    size_t bytes)
{
    uint64_t packed = 0U;
    const size_t copy_bytes = bytes < 7U ? bytes : 7U;
    for (size_t index = 0U; index < copy_bytes; ++index) {
        packed |= (uint64_t)data[index] << (index * 8U);
    }
    return packed;
}

static void record_input_state(audio_decoder_t *decoder)
{
    atomic_store_explicit(
        &decoder->input_size_observed,
        decoder->input_size,
        memory_order_relaxed);
    atomic_store_explicit(
        &decoder->input_capacity_observed,
        decoder->input_capacity,
        memory_order_relaxed);
    record_largest(
        &decoder->largest_input_size,
        decoder->input_size);
}

static void record_adts_candidate(
    audio_decoder_t *decoder,
    size_t offset)
{
    atomic_fetch_add_explicit(
        &decoder->adts_candidate_count,
        1U,
        memory_order_relaxed);
    atomic_store_explicit(
        &decoder->last_candidate_offset,
        offset,
        memory_order_relaxed);
    atomic_store_explicit(
        &decoder->last_adts_header_valid,
        true,
        memory_order_relaxed);
    atomic_store_explicit(
        &decoder->last_adts_reject_reason,
        AUDIO_DECODER_ADTS_REJECT_NONE,
        memory_order_relaxed);
    atomic_store_explicit(
        &decoder->last_frame_length,
        0U,
        memory_order_relaxed);
    atomic_store_explicit(
        &decoder->last_frame_length_valid,
        false,
        memory_order_relaxed);
    atomic_store_explicit(
        &decoder->last_adts_header,
        pack_adts_header(
            decoder->input_buffer + offset,
            decoder->input_size - offset),
        memory_order_relaxed);
}

static void record_invalid_size(
    audio_decoder_t *decoder,
    audio_decoder_invalid_size_reason_t reason)
{
    atomic_store_explicit(
        &decoder->last_invalid_size_reason,
        reason,
        memory_order_relaxed);
    switch (reason) {
    case AUDIO_DECODER_INVALID_SIZE_REASON_RESYNC_FAILURE:
        atomic_fetch_add_explicit(
            &decoder->invalid_size_resync_failure_count,
            1U,
            memory_order_relaxed);
        break;
    case AUDIO_DECODER_INVALID_SIZE_REASON_RESYNC_NO_REDUCTION:
        atomic_fetch_add_explicit(
            &decoder->invalid_size_resync_no_reduction_count,
            1U,
            memory_order_relaxed);
        break;
    case AUDIO_DECODER_INVALID_SIZE_REASON_INPUT_OVERFLOW:
        atomic_fetch_add_explicit(
            &decoder->invalid_size_input_overflow_count,
            1U,
            memory_order_relaxed);
        break;
    case AUDIO_DECODER_INVALID_SIZE_REASON_GROWTH_UINT32:
        atomic_fetch_add_explicit(
            &decoder->invalid_size_growth_count,
            1U,
            memory_order_relaxed);
        break;
    case AUDIO_DECODER_INVALID_SIZE_REASON_GROWTH_CAPACITY:
        atomic_fetch_add_explicit(
            &decoder->invalid_size_capacity_count,
            1U,
            memory_order_relaxed);
        break;
    case AUDIO_DECODER_INVALID_SIZE_REASON_NEEDED_SIZE_ZERO:
        atomic_fetch_add_explicit(
            &decoder->invalid_size_needed_size_zero_count,
            1U,
            memory_order_relaxed);
        break;
    default:
        break;
    }
}

static void log_invalid_size(
    audio_decoder_t *decoder,
    const char *reason)
{
    ESP_LOGW(
        TAG,
        "AAC invalid size: reason=%s input_size=%zu capacity=%zu "
        "received=%zu accepted=%zu candidate_offset=%zu frame_length=%zu "
        "process_bytes=%zu raw_consumed=%" PRIu64
        " needed_size=%" PRIu64 " codec_error=%d "
        "adts_reject_reason=%" PRIu32 " header=%016" PRIx64,
        reason,
        decoder->input_size,
        decoder->input_capacity,
        (size_t)atomic_load_explicit(
            &decoder->last_received_bytes,
            memory_order_relaxed),
        (size_t)atomic_load_explicit(
            &decoder->last_accepted_bytes,
            memory_order_relaxed),
        (size_t)atomic_load_explicit(
            &decoder->last_candidate_offset,
            memory_order_relaxed),
        (size_t)atomic_load_explicit(
            &decoder->last_frame_length,
            memory_order_relaxed),
        (size_t)atomic_load_explicit(
            &decoder->last_process_bytes,
            memory_order_relaxed),
        atomic_load_explicit(
            &decoder->last_raw_consumed,
            memory_order_relaxed),
        atomic_load_explicit(
            &decoder->last_needed_size,
            memory_order_relaxed),
        atomic_load_explicit(
            &decoder->last_library_error,
            memory_order_relaxed),
        atomic_load_explicit(
            &decoder->last_adts_reject_reason,
            memory_order_relaxed),
        atomic_load_explicit(
            &decoder->last_adts_header,
            memory_order_relaxed));
}

static esp_err_t register_default_decoders(void)
{
    if (s_default_decoders_registered) {
        return ESP_OK;
    }

    esp_audio_err_t err = esp_audio_dec_register_default();
    if (err != ESP_AUDIO_ERR_OK && err != ESP_AUDIO_ERR_ALREADY_EXIST) {
        const esp_err_t mapped_error = map_decoder_error(err);
        ESP_LOGE(
            TAG,
            "default decoder registration failed: codec_error=%s(%d) "
            "class=%s mapped_error=%s(%d)",
            decoder_error_name(err),
            (int)err,
            decoder_error_class(err),
            esp_err_to_name(mapped_error),
            (int)mapped_error);
        return mapped_error;
    }
    err = esp_audio_simple_dec_register_default();
    if (err != ESP_AUDIO_ERR_OK && err != ESP_AUDIO_ERR_ALREADY_EXIST) {
        const esp_err_t mapped_error = map_decoder_error(err);
        ESP_LOGE(
            TAG,
            "default simple decoder registration failed: codec_error=%s(%d) "
            "class=%s mapped_error=%s(%d)",
            decoder_error_name(err),
            (int)err,
            decoder_error_class(err),
            esp_err_to_name(mapped_error),
            (int)mapped_error);
        return mapped_error;
    }
    s_default_decoders_registered = true;
    return ESP_OK;
}

void audio_decoder_config_default(audio_decoder_config_t *config)
{
    if (config == NULL) {
        return;
    }
    *config = (audio_decoder_config_t) {
        .codec = AUDIO_DECODER_CODEC_AAC,
        .enable_aac_plus = true,
        .input_buffer_bytes = AUDIO_DECODER_DEFAULT_INPUT_BUFFER_BYTES,
        .output_buffer_bytes = AUDIO_DECODER_DEFAULT_OUTPUT_BUFFER_BYTES,
    };
}

esp_err_t audio_decoder_create(
    audio_decoder_t **decoder,
    const audio_decoder_config_t *config)
{
    ESP_RETURN_ON_FALSE(
        decoder != NULL && config != NULL,
        ESP_ERR_INVALID_ARG,
        TAG,
        "decoder or config is null");
    ESP_RETURN_ON_FALSE(
        config->codec == AUDIO_DECODER_CODEC_AAC &&
            config->input_buffer_bytes > 0U &&
            config->input_buffer_bytes <= UINT32_MAX &&
            config->output_buffer_bytes > 0U &&
            config->output_buffer_bytes <= UINT32_MAX,
        ESP_ERR_INVALID_ARG,
        TAG,
        "invalid decoder configuration");

    audio_decoder_t *created = calloc(1, sizeof(*created));
    ESP_RETURN_ON_FALSE(
        created != NULL,
        ESP_ERR_NO_MEM,
        TAG,
        "decoder allocation failed");

    initialize_decoder_diagnostics(created);
    created->config = *config;
    created->input_capacity = config->input_buffer_bytes;
    created->output_capacity = config->output_buffer_bytes;
    record_input_state(created);
    created->input_buffer = malloc(created->input_capacity);
    created->output_buffer = malloc(created->output_capacity);
    if (created->input_buffer == NULL) {
        ESP_LOGE(
            TAG,
            "decoder input allocation failed: requested=%zu bytes",
            created->input_capacity);
    }
    if (created->output_buffer == NULL) {
        ESP_LOGE(
            TAG,
            "decoder output allocation failed: requested=%zu bytes",
            created->output_capacity);
    }
    if (created->input_buffer == NULL || created->output_buffer == NULL) {
        free(created->input_buffer);
        free(created->output_buffer);
        free(created);
        return ESP_ERR_NO_MEM;
    }

    *decoder = created;
    return ESP_OK;
}

esp_err_t audio_decoder_initialize(audio_decoder_t *decoder)
{
    ESP_RETURN_ON_FALSE(
        decoder != NULL,
        ESP_ERR_INVALID_ARG,
        TAG,
        "decoder is null");
    ESP_RETURN_ON_FALSE(
        !decoder->initialized,
        ESP_ERR_INVALID_STATE,
        TAG,
        "decoder is already initialized");

    esp_err_t err = register_default_decoders();
    if (err != ESP_OK) {
        return err;
    }

    esp_aac_dec_cfg_t aac_config = {
        .sample_rate = 0,
        .channel = 0,
        .bits_per_sample = 16,
        .no_adts_header = false,
        .aac_plus_enable = decoder->config.enable_aac_plus,
    };
    ESP_LOGI(
        TAG,
        "opening AAC ADTS decoder: aac_plus=%s cfg_size=%zu",
        aac_config.aac_plus_enable ? "true" : "false",
        sizeof(aac_config));
    esp_audio_simple_dec_cfg_t simple_config = {
        .dec_type = ESP_AUDIO_SIMPLE_DEC_TYPE_AAC,
        .dec_cfg = &aac_config,
        .cfg_size = sizeof(aac_config),
    };
    const esp_audio_err_t open_err = esp_audio_simple_dec_open(
        &simple_config,
        &decoder->simple_decoder);
    if (open_err != ESP_AUDIO_ERR_OK) {
        const esp_err_t mapped_error = map_decoder_error(open_err);
        ESP_LOGE(
            TAG,
        "AAC simple decoder open failed: codec_error=%s(%d) "
            "class=%s mapped_error=%s(%d)",
            decoder_error_name(open_err),
            (int)open_err,
            decoder_error_class(open_err),
            esp_err_to_name(mapped_error),
            (int)mapped_error);
        return mapped_error;
    }

    decoder->initialized = true;
    decoder->input_size = 0U;
    decoder->format_valid = false;
    return ESP_OK;
}

static esp_err_t grow_output_buffer(
    audio_decoder_t *decoder,
    size_t required_bytes)
{
    if (required_bytes <= decoder->output_capacity) {
        return ESP_OK;
    }
    uint8_t *grown = realloc(decoder->output_buffer, required_bytes);
    if (grown == NULL) {
        return ESP_ERR_NO_MEM;
    }
    decoder->output_buffer = grown;
    decoder->output_capacity = required_bytes;
    return ESP_OK;
}

static esp_err_t grow_input_buffer(
    audio_decoder_t *decoder,
    size_t required_bytes)
{
    if (required_bytes <= decoder->input_capacity) {
        return ESP_OK;
    }
    if (required_bytes > UINT32_MAX ||
        required_bytes > AUDIO_DECODER_MAX_INPUT_BUFFER_BYTES) {
        return ESP_ERR_INVALID_SIZE;
    }
    size_t new_capacity = decoder->input_capacity;
    while (new_capacity < required_bytes) {
        if (new_capacity > (SIZE_MAX / 2U)) {
            new_capacity = required_bytes;
            break;
        }
        new_capacity *= 2U;
    }
    uint8_t *grown = realloc(decoder->input_buffer, new_capacity);
    if (grown == NULL) {
        return ESP_ERR_NO_MEM;
    }
    decoder->input_buffer = grown;
    decoder->input_capacity = new_capacity;
    return ESP_OK;
}

static esp_err_t update_format(audio_decoder_t *decoder)
{
    esp_audio_simple_dec_info_t info = {0};
    const esp_audio_err_t err = esp_audio_simple_dec_get_info(
        decoder->simple_decoder,
        &info);
    if (err != ESP_AUDIO_ERR_OK) {
        return map_decoder_error(err);
    }
    if (info.channel != 2U || info.bits_per_sample != 16U ||
        info.sample_rate == 0U) {
        ESP_LOGE(
            TAG,
            "unsupported decoded format rate=%u channels=%u bits=%u",
            (unsigned)info.sample_rate,
            (unsigned)info.channel,
            (unsigned)info.bits_per_sample);
        return ESP_ERR_NOT_SUPPORTED;
    }
    decoder->format = (audio_decoder_format_t) {
        .codec = decoder->config.codec,
        .sample_rate_hz = info.sample_rate,
        .channels = info.channel,
        .bits_per_sample = info.bits_per_sample,
        .sample_format = AUDIO_DECODER_SAMPLE_FORMAT_S16_LE,
        .bitrate_bps = info.bitrate,
    };
    decoder->format_valid = true;
    return ESP_OK;
}

static bool is_adts_sync(const uint8_t *data, size_t bytes, size_t offset)
{
    return offset + 1U < bytes &&
           data[offset] == 0xFFU &&
           (data[offset + 1U] & 0xF6U) == 0xF0U;
}

static bool adts_frame_length(
    const uint8_t *data,
    size_t bytes,
    size_t *frame_bytes,
    audio_decoder_adts_reject_reason_t *reject_reason)
{
    if (reject_reason != NULL) {
        *reject_reason = AUDIO_DECODER_ADTS_REJECT_NONE;
    }
    if (bytes < 7U || !is_adts_sync(data, bytes, 0U)) {
        if (reject_reason != NULL) {
            *reject_reason = bytes < 7U
                ? AUDIO_DECODER_ADTS_REJECT_HEADER_INCOMPLETE
                : AUDIO_DECODER_ADTS_REJECT_NONE;
        }
        return false;
    }
    const uint8_t sampling_frequency_index =
        (uint8_t)((data[2] >> 2U) & 0x0FU);
    if (sampling_frequency_index == 0x0FU) {
        if (reject_reason != NULL) {
            *reject_reason = AUDIO_DECODER_ADTS_REJECT_SAMPLING_FREQUENCY;
        }
        return false;
    }
    const size_t header_bytes =
        (data[1] & 0x01U) != 0U ? 7U : 9U;
    if (bytes < header_bytes) {
        if (reject_reason != NULL) {
            *reject_reason = AUDIO_DECODER_ADTS_REJECT_HEADER_LENGTH;
        }
        return false;
    }
    const size_t length =
        (((size_t)data[3] & 0x03U) << 11U) |
        ((size_t)data[4] << 3U) |
        ((size_t)data[5] >> 5U);
    if (length < header_bytes) {
        if (reject_reason != NULL) {
            *reject_reason = AUDIO_DECODER_ADTS_REJECT_FRAME_LENGTH;
        }
        return false;
    }
    *frame_bytes = length;
    return true;
}

static void discard_input_prefix(
    audio_decoder_t *decoder,
    size_t bytes)
{
    if (bytes >= decoder->input_size) {
        decoder->input_size = 0U;
        record_input_state(decoder);
        return;
    }
    decoder->input_size -= bytes;
    memmove(
        decoder->input_buffer,
        decoder->input_buffer + bytes,
        decoder->input_size);
    record_input_state(decoder);
}

static bool resync_adts_input(audio_decoder_t *decoder)
{
    for (size_t offset = 0U; offset + 1U < decoder->input_size; ++offset) {
        if (is_adts_sync(
                decoder->input_buffer,
                decoder->input_size,
                offset)) {
            record_adts_candidate(decoder, offset);
            if (offset > 0U) {
                discard_input_prefix(decoder, offset);
            }
            return true;
        }
    }
    if (decoder->input_size > 1U) {
        const uint8_t last = decoder->input_buffer[decoder->input_size - 1U];
        decoder->input_size = last == 0xFFU ? 1U : 0U;
        if (decoder->input_size == 1U) {
            decoder->input_buffer[0] = last;
        }
        record_input_state(decoder);
        return false;
    }
    return false;
}

esp_err_t audio_decoder_process(
    audio_decoder_t *decoder,
    const uint8_t *data,
    size_t bytes,
    audio_decoder_pcm_sink_t sink,
    void *context,
    size_t *accepted_bytes)
{
    ESP_RETURN_ON_FALSE(
        decoder != NULL && sink != NULL && accepted_bytes != NULL,
        ESP_ERR_INVALID_ARG,
        TAG,
        "invalid decoder process arguments");
    ESP_RETURN_ON_FALSE(
        decoder->initialized && decoder->simple_decoder != NULL,
        ESP_ERR_INVALID_STATE,
        TAG,
        "decoder is not initialized");
    ESP_RETURN_ON_FALSE(
        data != NULL || bytes == 0U,
        ESP_ERR_INVALID_ARG,
        TAG,
        "input data is null");

    atomic_fetch_add_explicit(
        &decoder->process_calls,
        1U,
        memory_order_relaxed);
    atomic_store_explicit(
        &decoder->last_received_bytes,
        bytes,
        memory_order_relaxed);
    atomic_store_explicit(
        &decoder->last_accepted_bytes,
        0U,
        memory_order_relaxed);
    atomic_store_explicit(
        &decoder->last_process_bytes,
        0U,
        memory_order_relaxed);
    atomic_store_explicit(
        &decoder->last_candidate_offset,
        0U,
        memory_order_relaxed);
    atomic_store_explicit(
        &decoder->last_frame_length,
        0U,
        memory_order_relaxed);
    atomic_store_explicit(
        &decoder->last_adts_header,
        0U,
        memory_order_relaxed);
    atomic_store_explicit(
        &decoder->last_adts_header_valid,
        false,
        memory_order_relaxed);
    atomic_store_explicit(
        &decoder->last_frame_length_valid,
        false,
        memory_order_relaxed);
    atomic_store_explicit(
        &decoder->last_adts_reject_reason,
        AUDIO_DECODER_ADTS_REJECT_NONE,
        memory_order_relaxed);
    atomic_store_explicit(
        &decoder->last_invalid_size_reason,
        AUDIO_DECODER_INVALID_SIZE_REASON_NONE,
        memory_order_relaxed);
    atomic_store_explicit(
        &decoder->last_raw_consumed,
        0U,
        memory_order_relaxed);
    atomic_store_explicit(
        &decoder->last_decoded_size,
        0U,
        memory_order_relaxed);
    atomic_store_explicit(
        &decoder->last_needed_size,
        0U,
        memory_order_relaxed);
    atomic_store_explicit(
        &decoder->last_library_result_valid,
        false,
        memory_order_relaxed);
    atomic_store_explicit(
        &decoder->last_library_error,
        0,
        memory_order_relaxed);
    record_input_state(decoder);

    while (decoder->input_size <= AUDIO_DECODER_MAX_INPUT_BUFFER_BYTES &&
           bytes > AUDIO_DECODER_MAX_INPUT_BUFFER_BYTES -
               decoder->input_size) {
        const size_t previous_input_size = decoder->input_size;
        (void)resync_adts_input(decoder);
        if (decoder->input_size >= previous_input_size) {
            /*
             * A candidate at offset zero is already aligned and cannot
             * reduce the buffer. Keep it intact and accept only the bytes
             * that fit below the bounded input limit. The decoder loop below
             * can consume complete frames before the caller retries the
             * unaccepted tail.
            */
            break;
        }
    }
    if (bytes > SIZE_MAX - decoder->input_size) {
        record_invalid_size(
            decoder,
            AUDIO_DECODER_INVALID_SIZE_REASON_INPUT_OVERFLOW);
        log_invalid_size(decoder, "input_overflow");
        return ESP_ERR_INVALID_SIZE;
    }
    const size_t available_input_bytes =
        decoder->input_size < AUDIO_DECODER_MAX_INPUT_BUFFER_BYTES
            ? AUDIO_DECODER_MAX_INPUT_BUFFER_BYTES - decoder->input_size
            : 0U;
    const size_t accepted =
        bytes < available_input_bytes ? bytes : available_input_bytes;
    const size_t required_input_bytes = decoder->input_size + accepted;
    const esp_err_t input_growth_err =
        grow_input_buffer(decoder, required_input_bytes);
    if (input_growth_err != ESP_OK) {
        if (input_growth_err == ESP_ERR_INVALID_SIZE) {
            const audio_decoder_invalid_size_reason_t reason =
                required_input_bytes > UINT32_MAX
                    ? AUDIO_DECODER_INVALID_SIZE_REASON_GROWTH_UINT32
                    : AUDIO_DECODER_INVALID_SIZE_REASON_GROWTH_CAPACITY;
            record_invalid_size(decoder, reason);
            log_invalid_size(
                decoder,
                reason == AUDIO_DECODER_INVALID_SIZE_REASON_GROWTH_UINT32
                    ? "growth_uint32"
                    : "growth_capacity");
        }
        ESP_RETURN_ON_ERROR(
            input_growth_err,
            TAG,
            "input buffer growth failed");
    }
    if (accepted > 0U) {
        memcpy(decoder->input_buffer + decoder->input_size, data, accepted);
        decoder->input_size += accepted;
    }
    if (accepted < bytes) {
        ESP_LOGD(
            TAG,
            "AAC input capacity bounded: received=%zu accepted=%zu "
            "pending_input=%zu capacity=%zu",
            bytes,
            accepted,
            decoder->input_size,
            decoder->input_capacity);
    }
    *accepted_bytes = accepted;
    atomic_store_explicit(
        &decoder->last_accepted_bytes,
        accepted,
        memory_order_relaxed);
    record_input_state(decoder);

    size_t decoded_frames = 0U;
    while (decoder->input_size > 0U) {
        if (!resync_adts_input(decoder)) {
            break;
        }
        size_t first_frame_bytes = 0U;
        audio_decoder_adts_reject_reason_t reject_reason =
            AUDIO_DECODER_ADTS_REJECT_NONE;
        if (!adts_frame_length(
                decoder->input_buffer,
                decoder->input_size,
                &first_frame_bytes,
                &reject_reason)) {
            atomic_store_explicit(
                &decoder->last_adts_reject_reason,
                reject_reason,
                memory_order_relaxed);
            if (reject_reason != AUDIO_DECODER_ADTS_REJECT_NONE) {
                atomic_fetch_add_explicit(
                    &decoder->adts_rejected_count,
                    1U,
                    memory_order_relaxed);
            }
            break;
        }
        atomic_store_explicit(
            &decoder->last_frame_length,
            first_frame_bytes,
            memory_order_relaxed);
        atomic_store_explicit(
            &decoder->last_frame_length_valid,
            true,
            memory_order_relaxed);
        if (first_frame_bytes > AUDIO_DECODER_MAX_PROCESS_INPUT_BYTES) {
            /*
             * A sync-looking payload can contain an arbitrary ADTS length.
             * Skip only this candidate and continue searching for a real
             * frame instead of turning the whole session into NOT_SUPPORTED.
             */
            discard_input_prefix(decoder, 1U);
            continue;
        }
        if (decoder->input_size < first_frame_bytes) {
            /*
             * Keep a complete ADTS frame together. The AAC codec can report
             * a hard parse failure when a frame header is valid but its
             * payload is still split across transport reads.
             */
            break;
        }
        /*
         * Decode exactly one complete ADTS frame. The loop still handles a
         * bounded batch of frames, but never lets the codec interpret later
         * frames or a malformed backlog as part of the current frame.
        */
        const size_t process_bytes = first_frame_bytes;
        atomic_store_explicit(
            &decoder->last_process_bytes,
            process_bytes,
            memory_order_relaxed);
        esp_audio_simple_dec_raw_t raw = {
            .buffer = decoder->input_buffer,
            .len = (uint32_t)process_bytes,
            .eos = false,
            .consumed = 0U,
        };
        esp_audio_simple_dec_out_t frame = {
            .buffer = decoder->output_buffer,
            .len = (uint32_t)decoder->output_capacity,
            .needed_size = 0U,
            .decoded_size = 0U,
        };

        const int64_t decode_started_us = esp_timer_get_time();
        const esp_audio_err_t decode_err =
            esp_audio_simple_dec_process(
                decoder->simple_decoder,
                &raw,
                &frame);
        const int64_t decode_elapsed_us =
            esp_timer_get_time() - decode_started_us;
        atomic_store_explicit(
            &decoder->last_library_error,
            decode_err,
            memory_order_relaxed);
        atomic_store_explicit(
            &decoder->last_library_result_valid,
            true,
            memory_order_relaxed);
        atomic_store_explicit(
            &decoder->last_raw_consumed,
            raw.consumed,
            memory_order_relaxed);
        atomic_store_explicit(
            &decoder->last_decoded_size,
            frame.decoded_size,
            memory_order_relaxed);
        atomic_store_explicit(
            &decoder->last_needed_size,
            frame.needed_size,
            memory_order_relaxed);
        record_largest(
            &decoder->largest_process_time_us,
            (uint64_t)decode_elapsed_us);
        if (decode_elapsed_us > AUDIO_DECODER_MAX_FRAME_DECODE_TIME_US) {
            ESP_LOGW(
                TAG,
                "AAC frame decode too slow: elapsed_ms=%" PRId64
                " limit_ms=%" PRId64,
                decode_elapsed_us / 1000LL,
                AUDIO_DECODER_MAX_FRAME_DECODE_TIME_US / 1000LL);
            return ESP_ERR_NOT_SUPPORTED;
        }
        if (decode_err == ESP_AUDIO_ERR_BUFF_NOT_ENOUGH) {
            if (frame.needed_size == 0U) {
                record_invalid_size(
                    decoder,
                    AUDIO_DECODER_INVALID_SIZE_REASON_NEEDED_SIZE_ZERO);
                log_invalid_size(decoder, "needed_size_zero");
                return ESP_ERR_INVALID_SIZE;
            }
            esp_err_t grow_err = grow_output_buffer(
                decoder,
                frame.needed_size);
            if (grow_err != ESP_OK) {
                return grow_err;
            }
            continue;
        }
        if (decode_err == ESP_AUDIO_ERR_DATA_LACK) {
            const uint64_t now_us = (uint64_t)esp_timer_get_time();
            atomic_fetch_add_explicit(
                &decoder->data_lack_count,
                1U,
                memory_order_relaxed);
            if (raw.consumed == 0U) {
                const uint64_t previous_streak =
                    atomic_fetch_add_explicit(
                        &decoder->data_lack_streak,
                        1U,
                        memory_order_relaxed);
                atomic_fetch_add_explicit(
                    &decoder->no_progress_count,
                    1U,
                    memory_order_relaxed);
                if (previous_streak == 0U) {
                    atomic_store_explicit(
                        &decoder->data_lack_first_at_us,
                        now_us,
                        memory_order_relaxed);
                }
            } else {
                atomic_store_explicit(
                    &decoder->data_lack_streak,
                    0U,
                    memory_order_relaxed);
                atomic_store_explicit(
                    &decoder->data_lack_first_at_us,
                    0U,
                    memory_order_relaxed);
            }
            break;
        }
        atomic_store_explicit(
            &decoder->data_lack_streak,
            0U,
            memory_order_relaxed);
        atomic_store_explicit(
            &decoder->data_lack_first_at_us,
            0U,
            memory_order_relaxed);
        if (decode_err != ESP_AUDIO_ERR_OK) {
            ESP_LOGW(
                TAG,
                "AAC frame rejected: error=%s(%d) frame_bytes=%zu "
                "buffered=%zu raw_consumed=%" PRIu32
                " decoded=%" PRIu32 " needed=%" PRIu32
                " elapsed_us=%" PRId64
                " header=%02x%02x%02x%02x%02x%02x%02x",
                decoder_error_name(decode_err),
                (int)decode_err,
                process_bytes,
                decoder->input_size,
                raw.consumed,
                frame.decoded_size,
                frame.needed_size,
                decode_elapsed_us,
                decoder->input_buffer[0],
                decoder->input_buffer[1],
                decoder->input_buffer[2],
                decoder->input_buffer[3],
                decoder->input_buffer[4],
                decoder->input_buffer[5],
                decoder->input_buffer[6]);
            return map_decoder_error(decode_err);
        }
        if (raw.consumed > decoder->input_size) {
            return ESP_ERR_INVALID_RESPONSE;
        }

        if (raw.consumed > 0U) {
            decoder->input_size -= raw.consumed;
            if (decoder->input_size > 0U) {
                memmove(
                    decoder->input_buffer,
                    decoder->input_buffer + raw.consumed,
                    decoder->input_size);
            }
            record_input_state(decoder);
        }

        if (frame.decoded_size > 0U) {
            esp_err_t format_err = update_format(decoder);
            if (format_err != ESP_OK) {
                return format_err;
            }
            esp_err_t sink_err = sink(
                frame.buffer,
                frame.decoded_size,
                &decoder->format,
                context);
            if (sink_err != ESP_OK) {
                return sink_err;
            }
            ++decoded_frames;
        }
        /*
         * HE-AAC/SBR can consume substantially more CPU than plain AAC.
         * Return a cooperative timeout after a small batch so the engine can
         * yield and the task watchdog/other system tasks can run.
         */
        if (decoded_frames >= AUDIO_DECODER_MAX_FRAMES_PER_PROCESS &&
            decoder->input_size > 0U) {
            return ESP_ERR_TIMEOUT;
        }
        if (raw.consumed == 0U) {
            atomic_fetch_add_explicit(
                &decoder->no_progress_count,
                1U,
                memory_order_relaxed);
            break;
        }
    }

    return accepted == bytes ? ESP_OK : ESP_ERR_TIMEOUT;
}

esp_err_t audio_decoder_get_format(
    audio_decoder_t *decoder,
    audio_decoder_format_t *format)
{
    ESP_RETURN_ON_FALSE(
        decoder != NULL && format != NULL,
        ESP_ERR_INVALID_ARG,
        TAG,
        "invalid format arguments");
    ESP_RETURN_ON_FALSE(
        decoder->format_valid,
        ESP_ERR_INVALID_STATE,
        TAG,
        "decoded format is not available");
    *format = decoder->format;
    return ESP_OK;
}

esp_err_t audio_decoder_get_diagnostics(
    audio_decoder_t *decoder,
    audio_decoder_diagnostics_t *diagnostics)
{
    ESP_RETURN_ON_FALSE(
        decoder != NULL && diagnostics != NULL,
        ESP_ERR_INVALID_ARG,
        TAG,
        "invalid decoder diagnostics arguments");

    memset(diagnostics, 0, sizeof(*diagnostics));
    diagnostics->captured = true;
    diagnostics->input_size = (size_t)atomic_load_explicit(
        &decoder->input_size_observed,
        memory_order_relaxed);
    diagnostics->input_capacity = (size_t)atomic_load_explicit(
        &decoder->input_capacity_observed,
        memory_order_relaxed);
    diagnostics->last_received_bytes = (size_t)atomic_load_explicit(
        &decoder->last_received_bytes,
        memory_order_relaxed);
    diagnostics->last_accepted_bytes = (size_t)atomic_load_explicit(
        &decoder->last_accepted_bytes,
        memory_order_relaxed);
    diagnostics->last_candidate_offset = (size_t)atomic_load_explicit(
        &decoder->last_candidate_offset,
        memory_order_relaxed);
    diagnostics->last_frame_length = (size_t)atomic_load_explicit(
        &decoder->last_frame_length,
        memory_order_relaxed);
    diagnostics->last_adts_header_valid = atomic_load_explicit(
        &decoder->last_adts_header_valid,
        memory_order_relaxed);
    diagnostics->last_frame_length_valid = atomic_load_explicit(
        &decoder->last_frame_length_valid,
        memory_order_relaxed);
    diagnostics->last_process_bytes = (size_t)atomic_load_explicit(
        &decoder->last_process_bytes,
        memory_order_relaxed);
    const uint64_t packed_header = atomic_load_explicit(
        &decoder->last_adts_header,
        memory_order_relaxed);
    for (size_t index = 0U; index < sizeof(diagnostics->last_adts_header);
         ++index) {
        diagnostics->last_adts_header[index] =
            (uint8_t)(packed_header >> (index * 8U));
    }
    diagnostics->last_raw_consumed = (uint32_t)atomic_load_explicit(
        &decoder->last_raw_consumed,
        memory_order_relaxed);
    diagnostics->last_decoded_size = (uint32_t)atomic_load_explicit(
        &decoder->last_decoded_size,
        memory_order_relaxed);
    diagnostics->last_needed_size = (uint32_t)atomic_load_explicit(
        &decoder->last_needed_size,
        memory_order_relaxed);
    diagnostics->last_library_error = atomic_load_explicit(
        &decoder->last_library_error,
        memory_order_relaxed);
    diagnostics->last_library_result_valid = atomic_load_explicit(
        &decoder->last_library_result_valid,
        memory_order_relaxed);
    diagnostics->last_adts_rejection_reason =
        (audio_decoder_adts_reject_reason_t)atomic_load_explicit(
            &decoder->last_adts_reject_reason,
            memory_order_relaxed);
    diagnostics->last_invalid_size_reason =
        (audio_decoder_invalid_size_reason_t)atomic_load_explicit(
            &decoder->last_invalid_size_reason,
            memory_order_relaxed);
    diagnostics->process_calls = atomic_load_explicit(
        &decoder->process_calls,
        memory_order_relaxed);
    diagnostics->adts_candidate_count = atomic_load_explicit(
        &decoder->adts_candidate_count,
        memory_order_relaxed);
    diagnostics->adts_rejected_count = atomic_load_explicit(
        &decoder->adts_rejected_count,
        memory_order_relaxed);
    diagnostics->data_lack_count = atomic_load_explicit(
        &decoder->data_lack_count,
        memory_order_relaxed);
    diagnostics->data_lack_streak = atomic_load_explicit(
        &decoder->data_lack_streak,
        memory_order_relaxed);
    diagnostics->no_progress_count = atomic_load_explicit(
        &decoder->no_progress_count,
        memory_order_relaxed);
    diagnostics->invalid_size_resync_failure_count = atomic_load_explicit(
        &decoder->invalid_size_resync_failure_count,
        memory_order_relaxed);
    diagnostics->invalid_size_resync_no_reduction_count =
        atomic_load_explicit(
            &decoder->invalid_size_resync_no_reduction_count,
            memory_order_relaxed);
    diagnostics->invalid_size_input_overflow_count = atomic_load_explicit(
        &decoder->invalid_size_input_overflow_count,
        memory_order_relaxed);
    diagnostics->invalid_size_growth_count = atomic_load_explicit(
        &decoder->invalid_size_growth_count,
        memory_order_relaxed);
    diagnostics->invalid_size_capacity_count = atomic_load_explicit(
        &decoder->invalid_size_capacity_count,
        memory_order_relaxed);
    diagnostics->invalid_size_needed_size_zero_count =
        atomic_load_explicit(
            &decoder->invalid_size_needed_size_zero_count,
            memory_order_relaxed);
    diagnostics->max_input_size = atomic_load_explicit(
        &decoder->largest_input_size,
        memory_order_relaxed);
    diagnostics->largest_process_time_us = atomic_load_explicit(
        &decoder->largest_process_time_us,
        memory_order_relaxed);
    diagnostics->data_lack_first_at_us = atomic_load_explicit(
        &decoder->data_lack_first_at_us,
        memory_order_relaxed);
    if (diagnostics->data_lack_first_at_us > 0U) {
        const uint64_t now_us = (uint64_t)esp_timer_get_time();
        diagnostics->data_lack_streak_duration_us =
            now_us > diagnostics->data_lack_first_at_us
                ? now_us - diagnostics->data_lack_first_at_us
                : 0U;
    }
    return ESP_OK;
}

esp_err_t audio_decoder_flush(audio_decoder_t *decoder)
{
    ESP_RETURN_ON_FALSE(
        decoder != NULL && decoder->initialized,
        ESP_ERR_INVALID_STATE,
        TAG,
        "decoder is not initialized");
    decoder->input_size = 0U;
    record_input_state(decoder);
    return ESP_OK;
}

esp_err_t audio_decoder_destroy(audio_decoder_t *decoder)
{
    ESP_RETURN_ON_FALSE(
        decoder != NULL,
        ESP_ERR_INVALID_ARG,
        TAG,
        "decoder is null");
    if (decoder->simple_decoder != NULL) {
        esp_audio_simple_dec_close(decoder->simple_decoder);
    }
    free(decoder->input_buffer);
    free(decoder->output_buffer);
    free(decoder);
    return ESP_OK;
}
