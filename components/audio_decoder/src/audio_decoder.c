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

    created->config = *config;
    created->input_capacity = config->input_buffer_bytes;
    created->output_capacity = config->output_buffer_bytes;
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
    size_t *frame_bytes)
{
    if (bytes < 7U || !is_adts_sync(data, bytes, 0U)) {
        return false;
    }
    const uint8_t sampling_frequency_index =
        (uint8_t)((data[2] >> 2U) & 0x0FU);
    if (sampling_frequency_index == 0x0FU) {
        return false;
    }
    const size_t header_bytes =
        (data[1] & 0x01U) != 0U ? 7U : 9U;
    if (bytes < header_bytes) {
        return false;
    }
    const size_t length =
        (((size_t)data[3] & 0x03U) << 11U) |
        ((size_t)data[4] << 3U) |
        ((size_t)data[5] >> 5U);
    if (length < header_bytes) {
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
        return;
    }
    decoder->input_size -= bytes;
    memmove(
        decoder->input_buffer,
        decoder->input_buffer + bytes,
        decoder->input_size);
}

static bool resync_adts_input(audio_decoder_t *decoder)
{
    for (size_t offset = 0U; offset + 1U < decoder->input_size; ++offset) {
        if (is_adts_sync(
                decoder->input_buffer,
                decoder->input_size,
                offset)) {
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

    while (decoder->input_size <= AUDIO_DECODER_MAX_INPUT_BUFFER_BYTES &&
           bytes > AUDIO_DECODER_MAX_INPUT_BUFFER_BYTES -
               decoder->input_size) {
        const size_t previous_input_size = decoder->input_size;
        if (!resync_adts_input(decoder)) {
            return ESP_ERR_INVALID_SIZE;
        }
        if (decoder->input_size >= previous_input_size) {
            return ESP_ERR_INVALID_SIZE;
        }
    }
    ESP_RETURN_ON_FALSE(
        bytes <= SIZE_MAX - decoder->input_size,
        ESP_ERR_INVALID_SIZE,
        TAG,
        "decoder input size overflow");
    ESP_RETURN_ON_ERROR(
        grow_input_buffer(decoder, decoder->input_size + bytes),
        TAG,
        "input buffer growth failed");
    const size_t accepted = bytes;
    if (accepted > 0U) {
        memcpy(decoder->input_buffer + decoder->input_size, data, accepted);
        decoder->input_size += accepted;
    }
    *accepted_bytes = accepted;

    size_t decoded_frames = 0U;
    while (decoder->input_size > 0U) {
        if (!resync_adts_input(decoder)) {
            break;
        }
        size_t first_frame_bytes = 0U;
        if (!adts_frame_length(
                decoder->input_buffer,
                decoder->input_size,
                &first_frame_bytes)) {
            break;
        }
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
            break;
        }
        if (decode_err != ESP_AUDIO_ERR_OK) {
            ESP_LOGW(
                TAG,
                "AAC frame rejected: error=%s(%d) frame_bytes=%zu "
                "buffered=%zu raw_consumed=%" PRIu32
                " header=%02x%02x%02x%02x%02x%02x%02x",
                decoder_error_name(decode_err),
                (int)decode_err,
                process_bytes,
                decoder->input_size,
                raw.consumed,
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

esp_err_t audio_decoder_flush(audio_decoder_t *decoder)
{
    ESP_RETURN_ON_FALSE(
        decoder != NULL && decoder->initialized,
        ESP_ERR_INVALID_STATE,
        TAG,
        "decoder is not initialized");
    decoder->input_size = 0U;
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
