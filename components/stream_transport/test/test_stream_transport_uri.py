#!/usr/bin/env python3
"""Compile and exercise the production URI resolver helpers as C.

The full StreamTransport translation unit depends on ESP32/FreeRTOS headers
and cannot be linked by the host runner. This test extracts the unchanged
private helper block from the production C file, compiles that exact block
with a host-side C assertion harness, and executes it.
"""

from pathlib import Path
import subprocess
import tempfile


ROOT = Path(__file__).resolve().parents[3]
SOURCE_PATH = ROOT / "components/stream_transport/src/stream_transport.c"


HARNESS = r"""
static void expect_resolution(
    const char *base,
    const char *location,
    const char *expected)
{
    char output[STREAM_TRANSPORT_URL_MAX_LEN];
    assert(resolve_redirect_uri(
               base,
               strlen(base),
               location,
               strlen(location),
               output,
               sizeof(output)) == ESP_OK);
    assert(strcmp(output, expected) == 0);
}

static void expect_invalid(
    const char *base,
    const char *location)
{
    char output[STREAM_TRANSPORT_URL_MAX_LEN] = "sentinel";
    assert(resolve_redirect_uri(
               base,
               strlen(base),
               location,
               strlen(location),
               output,
               sizeof(output)) != ESP_OK);
    assert(output[0] == '\0');
}

int main(void)
{
    const char *base = "http://a/b/c/d;p?q";
    expect_resolution(
        base,
        "https://other.example/stream",
        "https://other.example/stream");
    expect_resolution(base, "/stream", "http://a/stream");
    expect_resolution(base, "stream", "http://a/b/c/stream");
    expect_resolution(base, "g/", "http://a/b/c/g/");
    expect_resolution(base, "../stream", "http://a/b/stream");
    expect_resolution(base, "./stream", "http://a/b/c/stream");
    expect_resolution(base, ".", "http://a/b/c/");
    expect_resolution(base, "..", "http://a/b/");
    expect_resolution(base, "../..", "http://a/");
    expect_resolution(base, "../../g", "http://a/g");
    expect_resolution(base, "/./g", "http://a/g");
    expect_resolution(base, "/../g", "http://a/g");
    expect_resolution(base, "g/./h", "http://a/b/c/g/h");
    expect_resolution(base, "g/../h", "http://a/b/c/h");
    expect_resolution(
        base,
        "g;x=1/../y",
        "http://a/b/c/y");
    expect_resolution(
        base,
        "?station=2",
        "http://a/b/c/d;p?station=2");
    expect_resolution(base, "?", "http://a/b/c/d;p");
    expect_resolution(
        base,
        "#section",
        "http://a/b/c/d;p?q");
    expect_resolution(
        base,
        "",
        "http://a/b/c/d;p?q");
    expect_resolution(
        base,
        "//other.example/stream",
        "http://other.example/stream");
    expect_resolution(
        base,
        "../../../stream",
        "http://a/stream");
    expect_resolution(
        base,
        "/a//b/../c",
        "http://a/a//c");
    expect_resolution(
        base,
        "/a%7Bstream",
        "http://a/a%7Bstream");
    expect_resolution(
        base,
        "?x=",
        "http://a/b/c/d;p?x=");

    expect_invalid(base, "http://user:pass@host/stream");
    expect_invalid(base, "/invalid{path");
    expect_invalid(base, "/invalid\\path");
    expect_invalid(base, "?invalid|query");
    expect_invalid(base, "/invalid%ZZ");
    expect_invalid(base, "http://[2001:db8::1::2]/stream");
    expect_invalid(base, "http://[1:2:3:4:5:6:7:8:9]/stream");
    expect_invalid(base, "http://[fe80::1%25eth0]/stream");
    expect_invalid(base, "http://[2001:db8::1/stream");
    expect_invalid(base, "http://host%ZZ/stream");
    expect_invalid(base, "http://host|name/stream");
    assert(resolve_redirect_uri(
               "https://a/live",
               strlen("https://a/live"),
               "http://a/stream",
               strlen("http://a/stream"),
               (char[STREAM_TRANSPORT_URL_MAX_LEN]){0},
               STREAM_TRANSPORT_URL_MAX_LEN) ==
           ESP_ERR_HTTP_REDIRECT_DOWNGRADE);

    const struct {
        const char *url;
        const char *expected;
    } host_cases[] = {
        {"http://radio.example/stream", "radio.example"},
        {"https://radio.example/stream", "radio.example"},
        {"http://radio.example:8080/stream", "radio.example:8080"},
        {"https://radio.example:8443/stream", "radio.example:8443"},
        {"http://[2001:db8::1]/stream", "[2001:db8::1]"},
        {"http://[2001:db8::1]:8080/stream", "[2001:db8::1]:8080"},
    };
    for (size_t index = 0U;
         index < sizeof(host_cases) / sizeof(host_cases[0]);
         ++index) {
        char host[STREAM_TRANSPORT_URL_MAX_LEN];
        assert(build_host_header(
                   host_cases[index].url,
                   strlen(host_cases[index].url),
                   host,
                   sizeof(host)) == ESP_OK);
        assert(strcmp(host, host_cases[index].expected) == 0);
    }

    const int supported_statuses[] = {301, 302, 303, 307, 308};
    const int unsupported_statuses[] = {300, 304, 305, 306, 399};
    for (size_t index = 0U;
         index < sizeof(supported_statuses) / sizeof(supported_statuses[0]);
         ++index) {
        assert(supported_redirect_status(supported_statuses[index]));
    }
    for (size_t index = 0U;
         index < sizeof(unsupported_statuses) /
                 sizeof(unsupported_statuses[0]);
         ++index) {
        assert(!supported_redirect_status(unsupported_statuses[index]));
    }

    char output[8] = "filled";
    size_t output_length = 123U;
    assert(remove_dot_segments(
               "/stream",
               strlen("/stream"),
               NULL,
               sizeof(output),
               &output_length) == ESP_ERR_INVALID_SIZE);
    assert(remove_dot_segments(
               "/stream",
               strlen("/stream"),
               output,
               0U,
               &output_length) == ESP_ERR_INVALID_SIZE);
    assert(output_length == 0U);
    assert(remove_dot_segments(
               "/stream",
               strlen("/stream"),
               output,
               1U,
               &output_length) == ESP_ERR_INVALID_SIZE);
    assert(output[0] == '\0');
    assert(output_length == 0U);
    assert(remove_dot_segments(
               "",
               0U,
               output,
               sizeof(output),
               &output_length) == ESP_OK);
    assert(output[0] == '\0');
    assert(output_length == 0U);
    assert(build_host_header(
               "http://host/path",
               strlen("http://host/path"),
               output,
               0U) == ESP_ERR_INVALID_ARG);
    assert(resolve_redirect_uri(
               base,
               strlen(base),
               "/stream",
               strlen("/stream"),
               output,
               1U) == ESP_ERR_INVALID_RESPONSE);
    assert(output[0] == '\0');

    return 0;
}
"""


def main() -> None:
    source = SOURCE_PATH.read_text()
    types_start = source.index("typedef struct {\n    const char *scheme;")
    types_end = source.index("struct stream_transport {", types_start)
    helpers_start = source.index("static bool uri_scheme_character")
    helpers_end = source.index("static esp_err_t publish_event", helpers_start)
    helper_block = source[types_start:types_end] + source[helpers_start:helpers_end]

    translation_unit = r"""
#include <assert.h>
#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <netinet/in.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <arpa/inet.h>

#define STREAM_TRANSPORT_URL_MAX_LEN 512U
#define ESP_OK 0
#define ESP_ERR_INVALID_ARG 1
#define ESP_ERR_INVALID_SIZE 2
#define ESP_ERR_INVALID_RESPONSE 3
#define ESP_ERR_HTTP_REDIRECT_DOWNGRADE 4
typedef int esp_err_t;

""" + helper_block + HARNESS

    with tempfile.TemporaryDirectory(
        prefix="yz-stream-transport-uri-",
    ) as temporary:
        directory = Path(temporary)
        source_path = directory / "test_uri.c"
        executable = directory / "test_uri"
        source_path.write_text(translation_unit)
        subprocess.run(
            [
                "gcc",
                "-std=c17",
                "-Wall",
                "-Wextra",
                "-Werror",
                "-Wno-unused-function",
                str(source_path),
                "-o",
                str(executable),
            ],
            check=True,
        )
        subprocess.run([str(executable)], check=True)


if __name__ == "__main__":
    main()
