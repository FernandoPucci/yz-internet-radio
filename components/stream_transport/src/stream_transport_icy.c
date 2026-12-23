#include "stream_transport/stream_transport_icy.h"

#include <string.h>

static esp_err_t deliver_metadata(
    stream_transport_icy_parser_t *parser,
    stream_transport_icy_metadata_sink_t metadata_sink,
    void *context)
{
    while (parser->metadata_size > 0U &&
           parser->metadata_buffer[parser->metadata_size - 1U] == '\0') {
        --parser->metadata_size;
    }
    if (metadata_sink != NULL && parser->metadata_size > 0U) {
        metadata_sink(
            (const char *)parser->metadata_buffer,
            parser->metadata_size,
            context);
    }
    parser->metadata_size = 0U;
    return ESP_OK;
}

void stream_transport_icy_parser_initialize(
    stream_transport_icy_parser_t *parser,
    uint32_t metaint)
{
    if (parser == NULL) {
        return;
    }
    memset(parser, 0, sizeof(*parser));
    parser->metaint = metaint;
    parser->audio_remaining = metaint;
}

esp_err_t stream_transport_icy_parser_process(
    stream_transport_icy_parser_t *parser,
    const uint8_t *data,
    size_t bytes,
    stream_transport_icy_audio_sink_t audio_sink,
    stream_transport_icy_metadata_sink_t metadata_sink,
    void *context)
{
    if (parser == NULL || (data == NULL && bytes > 0U) ||
        (audio_sink == NULL && bytes > 0U)) {
        return ESP_ERR_INVALID_ARG;
    }
    if (parser->metaint == 0U) {
        return bytes == 0U
                   ? ESP_OK
                   : audio_sink(data, bytes, context);
    }

    size_t offset = 0U;
    while (offset < bytes) {
        if (parser->metadata_remaining > 0U) {
            const size_t copy_size =
                (bytes - offset) < parser->metadata_remaining
                    ? bytes - offset
                    : parser->metadata_remaining;
            const size_t capacity =
                sizeof(parser->metadata_buffer) - 1U -
                parser->metadata_size;
            if (copy_size > capacity) {
                return ESP_ERR_INVALID_SIZE;
            }
            memcpy(
                parser->metadata_buffer + parser->metadata_size,
                data + offset,
                copy_size);
            parser->metadata_size += copy_size;
            parser->metadata_remaining -= copy_size;
            offset += copy_size;
            if (parser->metadata_remaining == 0U) {
                parser->metadata_buffer[parser->metadata_size] = '\0';
                const esp_err_t metadata_error = deliver_metadata(
                    parser,
                    metadata_sink,
                    context);
                if (metadata_error != ESP_OK) {
                    return metadata_error;
                }
                parser->audio_remaining = parser->metaint;
            }
            continue;
        }

        if (parser->audio_remaining == 0U) {
            const uint8_t metadata_length_units = data[offset++];
            parser->metadata_remaining =
                (uint32_t)metadata_length_units * 16U;
            parser->metadata_size = 0U;
            if (parser->metadata_remaining == 0U) {
                parser->audio_remaining = parser->metaint;
            }
            continue;
        }

        const size_t audio_size =
            (bytes - offset) < parser->audio_remaining
                ? bytes - offset
                : parser->audio_remaining;
        const esp_err_t audio_error = audio_sink(
            data + offset,
            audio_size,
            context);
        if (audio_error != ESP_OK) {
            return audio_error;
        }
        offset += audio_size;
        parser->audio_remaining -= audio_size;
    }
    return ESP_OK;
}
