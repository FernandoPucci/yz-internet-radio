#include "stream_transport/stream_transport_icy.h"

#include <assert.h>
#include <string.h>

typedef struct {
    uint8_t audio[128];
    size_t audio_bytes;
    char metadata[128];
    size_t metadata_bytes;
    size_t metadata_blocks;
} test_sink_t;

static esp_err_t audio_sink(
    const uint8_t *data,
    size_t bytes,
    void *context)
{
    test_sink_t *sink = (test_sink_t *)context;
    assert(sink->audio_bytes + bytes <= sizeof(sink->audio));
    memcpy(sink->audio + sink->audio_bytes, data, bytes);
    sink->audio_bytes += bytes;
    return ESP_OK;
}

static void metadata_sink(
    const char *metadata,
    size_t bytes,
    void *context)
{
    test_sink_t *sink = (test_sink_t *)context;
    assert(bytes < sizeof(sink->metadata));
    memcpy(sink->metadata, metadata, bytes);
    sink->metadata[bytes] = '\0';
    sink->metadata_bytes = bytes;
    ++sink->metadata_blocks;
}

static void test_stream_without_icy(void)
{
    stream_transport_icy_parser_t parser;
    test_sink_t sink = {0};
    const uint8_t body[] = "AAC payload without metadata";

    stream_transport_icy_parser_initialize(&parser, 0U);
    assert(stream_transport_icy_parser_process(
               &parser,
               body,
               sizeof(body) - 1U,
               audio_sink,
               metadata_sink,
               &sink) == ESP_OK);
    assert(sink.audio_bytes == sizeof(body) - 1U);
    assert(memcmp(sink.audio, body, sink.audio_bytes) == 0);
    assert(sink.metadata_blocks == 0U);
}

static void test_fragmented_audio_and_metadata(void)
{
    stream_transport_icy_parser_t parser;
    test_sink_t sink = {0};
    const uint8_t body[] = {
        'A', 'B', 'C', 'D',
        1U,
        'S', 't', 'r', 'e', 'a', 'm', 'T', 'i',
        't', 'l', 'e', '=', '\'', 'X', '\'', ';',
        'E', 'F', 'G', 'H',
        0U,
    };

    stream_transport_icy_parser_initialize(&parser, 4U);
    for (size_t index = 0U; index < sizeof(body); ++index) {
        assert(stream_transport_icy_parser_process(
                   &parser,
                   body + index,
                   1U,
                   audio_sink,
                   metadata_sink,
                   &sink) == ESP_OK);
    }

    assert(sink.audio_bytes == 8U);
    assert(memcmp(sink.audio, "ABCDEFGH", 8U) == 0);
    assert(sink.metadata_blocks == 1U);
    assert(sink.metadata_bytes == 16U);
    assert(strcmp(sink.metadata, "StreamTitle='X';") == 0);
}

int main(void)
{
    test_stream_without_icy();
    test_fragmented_audio_and_metadata();
    return 0;
}
