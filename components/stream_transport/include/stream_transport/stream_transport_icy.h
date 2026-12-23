#pragma once

#include "esp_err.h"

#include <stddef.h>
#include <stdint.h>

#define STREAM_TRANSPORT_ICY_METADATA_MAX_LEN 4080U

typedef struct stream_transport_icy_parser stream_transport_icy_parser_t;

typedef esp_err_t (*stream_transport_icy_audio_sink_t)(
    const uint8_t *data,
    size_t bytes,
    void *context);

typedef void (*stream_transport_icy_metadata_sink_t)(
    const char *metadata,
    size_t bytes,
    void *context);

struct stream_transport_icy_parser {
    uint32_t metaint;
    uint32_t audio_remaining;
    uint32_t metadata_remaining;
    size_t metadata_size;
    uint8_t metadata_buffer[STREAM_TRANSPORT_ICY_METADATA_MAX_LEN + 1U];
};

void stream_transport_icy_parser_initialize(
    stream_transport_icy_parser_t *parser,
    uint32_t metaint);

esp_err_t stream_transport_icy_parser_process(
    stream_transport_icy_parser_t *parser,
    const uint8_t *data,
    size_t bytes,
    stream_transport_icy_audio_sink_t audio_sink,
    stream_transport_icy_metadata_sink_t metadata_sink,
    void *context);
