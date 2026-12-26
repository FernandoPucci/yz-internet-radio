#pragma once

#include "radio_browser/radio_browser.h"

#include <stddef.h>

esp_err_t radio_browser_codec_build_search_url(
    const char *mirror,
    const radio_browser_search_request_t *request,
    char *url,
    size_t capacity);

esp_err_t radio_browser_codec_parse_servers(
    const char *document,
    size_t length,
    radio_browser_mirror_t *mirrors,
    size_t capacity,
    size_t *count);

esp_err_t radio_browser_codec_parse_stations(
    const char *document,
    size_t length,
    radio_browser_search_response_t *response);
