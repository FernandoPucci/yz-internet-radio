#include "radio_browser/radio_browser.h"
#include "radio_browser_codec.h"
#include "../src/radio_browser_internal.h"

#include <assert.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>

static void test_search_url(void)
{
    const radio_browser_search_request_t request = {
        .name = "São Paulo",
        .country_code = "BR",
        .tag = "rock & pop",
        .offset = 40U,
        .limit = 2U,
        .hide_broken = true,
    };
    char url[512];
    assert(radio_browser_codec_build_search_url(
               "https://de1.api.radio-browser.info/",
               &request,
               url,
               sizeof(url)) == ESP_OK);
    assert(strcmp(
               url,
               "https://de1.api.radio-browser.info/json/stations/search?"
               "name=S%C3%A3o%20Paulo&countrycode=BR&tag=rock%20%26%20pop"
               "&offset=40&limit=3&hidebroken=true&order=name&reverse=false") ==
           0);
}

static void test_server_discovery_codec(void)
{
    const char *document =
        "["
        "{\"name\":\"de1.api.radio-browser.info\","
        "\"url\":\"https://de1.api.radio-browser.info/\"},"
        "{\"name\":\"at1.api.radio-browser.info\","
        "\"url\":null},"
        "{\"name\":\"de1.api.radio-browser.info\","
        "\"url\":\"https://de1.api.radio-browser.info\"},"
        "{\"name\":null, \"url\":\"ftp://bad.example\"}"
        "]";
    radio_browser_mirror_t mirrors[RADIO_BROWSER_MAX_MIRRORS] = {0};
    size_t count = 0U;
    assert(radio_browser_codec_parse_servers(
               document,
               strlen(document),
               mirrors,
               RADIO_BROWSER_MAX_MIRRORS,
               &count) == ESP_OK);
    assert(count == 2U);
    assert(strcmp(
               mirrors[0].url,
               "https://de1.api.radio-browser.info") == 0);
    assert(strcmp(
               mirrors[1].url,
               "https://at1.api.radio-browser.info") == 0);
}

static void test_station_conversion(void)
{
    const char *document =
        "["
        "{"
        "\"stationuuid\":\"984551df-e095-4ace-aa81-d86580f12749\","
        "\"name\":\"Radio Browser Test\","
        "\"url\":\"http://old.example/stream\","
        "\"url_resolved\":\"https://stream.example/live?token=a%2Fb\","
        "\"homepage\":\"https://radio.example\","
        "\"countrycode\":\"BR\","
        "\"country\":\"Brazil\","
        "\"language\":\"Portuguese\","
        "\"tags\":\"rock, pop, brazilian\","
        "\"codec\":\"MP3\","
        "\"bitrate\":128,"
        "\"hls\":false"
        "},"
        "{"
        "\"stationuuid\":\"invalid\","
        "\"name\":\"Invalid\","
        "\"url\":\"not-a-url\""
        "}"
        "]";
    radio_browser_search_response_t response = {
        .offset = 20U,
        .limit = 20U,
    };
    assert(radio_browser_codec_parse_stations(
               document,
               strlen(document),
               &response) == ESP_OK);
    assert(response.count == 1U);
    const station_t *station = &response.results[0].station;
    assert(strcmp(
               station->provider_id,
               "984551df-e095-4ace-aa81-d86580f12749") == 0);
    assert(strcmp(
               station->stream_url,
               "https://stream.example/live?token=a%2Fb") == 0);
    assert(strcmp(station->source_url, "https://radio.example") == 0);
    assert(strcmp(station->country_code, "BR") == 0);
    assert(strcmp(station->tags[0], "rock") == 0);
    assert(strcmp(station->tags[1], "pop") == 0);
    assert(strcmp(station->tags[2], "brazilian") == 0);
    assert(station->bitrate_bps == 128000U);
    assert(station->delivery == STATION_DELIVERY_DIRECT_STREAM);
    assert(station->source == STATION_SOURCE_RADIO_BROWSER);
    assert(!station->favorite);
    assert(!response.has_more);
}

static void test_invalid_documents(void)
{
    radio_browser_search_response_t response = {0};
    radio_browser_mirror_t mirrors[1] = {0};
    size_t count = 0U;
    assert(radio_browser_codec_parse_stations(
               "{\"not\":\"an array\"}",
               strlen("{\"not\":\"an array\"}"),
               &response) == ESP_ERR_INVALID_RESPONSE);
    assert(radio_browser_codec_parse_stations(
               "[] trailing",
               strlen("[] trailing"),
               &response) == ESP_ERR_INVALID_RESPONSE);
    assert(radio_browser_codec_parse_servers(
               "[]",
               2U,
               mirrors,
               1U,
               &count) == ESP_ERR_NOT_FOUND);
    assert(radio_browser_codec_parse_stations(
               "[{\"stationuuid\":\"bad\",\"name\":\"\",\"url\":\"not-url\"}]",
               strlen(
                   "[{\"stationuuid\":\"bad\",\"name\":\"\",\"url\":\"not-url\"}]"),
               &response) == ESP_ERR_INVALID_RESPONSE);
}

static void test_pagination_and_overflow_validation(void)
{
    const char *document =
        "["
        "{\"stationuuid\":\"one\",\"name\":\"One\",\"url\":\"https://one.example\"},"
        "{\"stationuuid\":\"two\",\"name\":\"Two\",\"url\":\"https://two.example\"},"
        "{\"stationuuid\":\"three\",\"name\":\"Three\",\"url\":\"https://three.example\"}"
        "]";
    radio_browser_search_response_t response = {
        .limit = 2U,
    };
    assert(radio_browser_codec_parse_stations(
               document,
               strlen(document),
               &response) == ESP_OK);
    assert(response.count == 2U);
    assert(response.has_more);
    assert(strcmp(response.results[1].station.name, "Two") == 0);

    const char *overflow =
        "[{\"stationuuid\":\"bad-bitrate\",\"name\":\"Bad\","
        "\"url\":\"https://bad.example\",\"bitrate\":4294968}]";
    response = (radio_browser_search_response_t){0};
    assert(radio_browser_codec_parse_stations(
               overflow,
               strlen(overflow),
               &response) == ESP_ERR_INVALID_RESPONSE);
}

static void test_temporary_selection_and_promotion(void)
{
    station_manager_t *manager = NULL;
    radio_browser_t *browser = NULL;
    radio_browser_config_t config;
    radio_browser_config_default(&config);
    assert(station_manager_create(&manager) == ESP_OK);
    assert(station_manager_initialize(manager) == ESP_OK);
    assert(radio_browser_create(&browser, &config) == ESP_OK);
    assert(radio_browser_initialize(browser) == ESP_OK);
    assert(radio_browser_cancel(browser) == ESP_ERR_NOT_FOUND);

    radio_browser_result_t result = {0};
    snprintf(
        result.station.name,
        sizeof(result.station.name),
        "Remote temporary");
    snprintf(
        result.station.stream_url,
        sizeof(result.station.stream_url),
        "https://remote.example/live");
    snprintf(
        result.station.provider_id,
        sizeof(result.station.provider_id),
        "remote-uuid");
    result.station.source = STATION_SOURCE_RADIO_BROWSER;
    result.station.delivery = STATION_DELIVERY_DIRECT_STREAM;
    assert(radio_browser_select_temporary(manager, &result) == ESP_OK);

    station_t selected;
    assert(station_manager_get_selected(manager, &selected) == ESP_OK);
    const station_id_t temporary_id = selected.id;
    assert((temporary_id & 0x8000000000000000ULL) != 0U);
    station_id_t promoted_id = 0U;
    assert(radio_browser_promote_selected(
               manager,
               &promoted_id) == ESP_OK);
    assert(promoted_id == temporary_id);
    assert(station_manager_get(manager, promoted_id, &selected) == ESP_OK);
    assert(selected.favorite);
    assert(selected.source == STATION_SOURCE_RADIO_BROWSER);

    assert(radio_browser_deinitialize(browser) == ESP_OK);
    assert(radio_browser_destroy(browser) == ESP_OK);
    assert(station_manager_destroy(manager) == ESP_OK);
}

static void test_timing_configuration_limits(void)
{
    radio_browser_config_t config;
    radio_browser_config_default(&config);
    assert(
        config.connection_timeout_ms ==
        RADIO_BROWSER_DEFAULT_CONNECTION_TIMEOUT_MS);
    assert(
        config.operation_timeout_ms ==
        RADIO_BROWSER_DEFAULT_OPERATION_TIMEOUT_MS);

    config.operation_timeout_ms =
        RADIO_BROWSER_MAX_OPERATION_TIMEOUT_MS + 1U;
    radio_browser_t *browser = NULL;
    assert(radio_browser_create(&browser, &config) == ESP_ERR_INVALID_ARG);
    assert(browser == NULL);

    radio_browser_config_default(&config);
    config.connection_timeout_ms =
        RADIO_BROWSER_MAX_CONNECTION_TIMEOUT_MS + 1U;
    assert(radio_browser_create(&browser, &config) == ESP_ERR_INVALID_ARG);
    assert(browser == NULL);
}

typedef struct {
    radio_browser_t *browser;
    radio_browser_search_response_t response;
    uint64_t request_id;
} search_thread_context_t;

static void *search_thread(void *context)
{
    search_thread_context_t *thread = context;
    const radio_browser_search_request_t request = {
        .limit = 1U,
        .hide_broken = true,
    };
    if (thread->request_id == 0U) {
        (void)radio_browser_search(
            thread->browser,
            &request,
            &thread->response);
    } else {
        (void)radio_browser_search_until_request(
            thread->browser,
            thread->request_id,
            &request,
            &thread->response,
            UINT64_MAX);
    }
    return NULL;
}

static void test_cooperative_cancellation(void)
{
    radio_browser_t *browser = NULL;
    radio_browser_config_t config;
    radio_browser_config_default(&config);
    assert(radio_browser_create(&browser, &config) == ESP_OK);
    assert(radio_browser_initialize(browser) == ESP_OK);

    radio_browser_host_test_block_http(true);
    search_thread_context_t context = {
        .browser = browser,
    };
    pthread_t thread;
    context.request_id = 42U;
    assert(pthread_create(&thread, NULL, search_thread, &context) == 0);
    radio_browser_host_test_wait_http_entered();
    assert(radio_browser_cancel_request(browser, 41U) == ESP_ERR_NOT_FOUND);
    assert(radio_browser_cancel_request(browser, 42U) == ESP_OK);
    radio_browser_host_test_block_http(false);
    assert(pthread_join(thread, NULL) == 0);
    assert(context.response.last_error == RADIO_BROWSER_ERR_CANCELLED);

    assert(radio_browser_destroy(browser) == ESP_OK);
}

static void test_global_deadline(void)
{
    radio_browser_t *browser = NULL;
    radio_browser_config_t config;
    radio_browser_config_default(&config);
    config.operation_timeout_ms = 10U;
    assert(radio_browser_create(&browser, &config) == ESP_OK);
    assert(radio_browser_initialize(browser) == ESP_OK);

    radio_browser_host_test_block_http(true);
    search_thread_context_t context = {
        .browser = browser,
    };
    pthread_t thread;
    assert(pthread_create(&thread, NULL, search_thread, &context) == 0);
    radio_browser_host_test_wait_http_entered();
    const struct timespec delay = {
        .tv_sec = 0,
        .tv_nsec = 20 * 1000 * 1000,
    };
    (void)nanosleep(&delay, NULL);
    radio_browser_host_test_block_http(false);
    assert(pthread_join(thread, NULL) == 0);
    assert(context.response.last_error == RADIO_BROWSER_ERR_DEADLINE);

    assert(radio_browser_destroy(browser) == ESP_OK);
}

int main(void)
{
    test_search_url();
    test_server_discovery_codec();
    test_station_conversion();
    test_invalid_documents();
    test_pagination_and_overflow_validation();
    test_temporary_selection_and_promotion();
    test_timing_configuration_limits();
    test_cooperative_cancellation();
    test_global_deadline();
    puts("radio_browser host tests: ok");
    return 0;
}
