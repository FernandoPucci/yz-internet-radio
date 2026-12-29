#define _GNU_SOURCE

#include "station_manager/station_manager.h"
#include "../src/station_manager_internal.h"

#include <assert.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static station_t make_station(
    const char *name,
    const char *url,
    station_source_t source)
{
    station_t station = {0};
    snprintf(station.name, sizeof(station.name), "%s", name);
    snprintf(station.stream_url, sizeof(station.stream_url), "%s", url);
    station.source = source;
    station.delivery = STATION_DELIVERY_UNKNOWN;
    station.codec[0] = '\0';
    return station;
}

static station_manager_t *new_manager(void)
{
    station_manager_t *manager = NULL;
    assert(station_manager_create(&manager) == ESP_OK);
    assert(station_manager_initialize(manager) == ESP_OK);
    return manager;
}

static void test_layout_and_factory(void)
{
    assert(sizeof(station_t) == 1608U);
    assert(sizeof(station_manager_t) == 82080U);

    station_manager_t *manager = new_manager();
    station_t station;
    assert(station_manager_get(
               manager,
               0x0000000000000001ULL,
               &station) == ESP_OK);
    assert(strcmp(station.name, "Rádio Boa Nova") == 0);
    assert(strcmp(
               station.stream_url,
               "https://8592.brasilstream.com.br/stream?rand=sPYg") == 0);
    assert(station.source == STATION_SOURCE_FACTORY);
    assert(station.favorite);

    size_t count = 0U;
    assert(station_manager_get_favorite_count(manager, &count) == ESP_OK);
    assert(count == 1U);
    assert(station_manager_destroy(manager) == ESP_OK);
}

static void test_add_update_and_duplicate_rules(void)
{
    station_manager_t *manager = new_manager();
    station_t station = make_station(
        "Manual",
        "https://radio.example/stream?rand=one",
        STATION_SOURCE_MANUAL);
    station_id_t id = 0U;
    assert(station_manager_add(manager, &station, &id) == ESP_OK);
    assert((id & 0x8000000000000000ULL) != 0U);

    station_t duplicate = station;
    station_id_t duplicate_id = 0U;
    assert(station_manager_add(
               manager,
               &duplicate,
               &duplicate_id) == STATION_MANAGER_ERR_DUPLICATE);

    duplicate = make_station(
        "Different name",
        "https://radio.example/other",
        STATION_SOURCE_MANUAL);
    snprintf(
        duplicate.provider_id,
        sizeof(duplicate.provider_id),
        "same-provider");
    assert(station_manager_add(manager, &duplicate, &duplicate_id) == ESP_OK);

    station_t same_provider = make_station(
        "Another name",
        "https://radio.example/another",
        STATION_SOURCE_MANUAL);
    snprintf(
        same_provider.provider_id,
        sizeof(same_provider.provider_id),
        "same-provider");
    assert(station_manager_add(
               manager,
               &same_provider,
               &duplicate_id) == STATION_MANAGER_ERR_DUPLICATE);

    station_t query_one = make_station(
        "Query one",
        "https://radio.example/query?x=1",
        STATION_SOURCE_MANUAL);
    assert(station_manager_add(
               manager,
               &query_one,
               &duplicate_id) == ESP_OK);
    station_t query_two = make_station(
        "Query two",
        "https://radio.example/query?x=2",
        STATION_SOURCE_MANUAL);
    assert(station_manager_add(
               manager,
               &query_two,
               &duplicate_id) == ESP_OK);

    station_t different_source = same_provider;
    different_source.source = STATION_SOURCE_RADIO_BROWSER;
    snprintf(
        different_source.stream_url,
        sizeof(different_source.stream_url),
        "https://radio.example/different-source");
    assert(station_manager_add(
               manager,
               &different_source,
               &duplicate_id) == ESP_OK);

    station_t updated = make_station(
        "Updated",
        "https://radio.example/updated",
        STATION_SOURCE_MANUAL);
    updated.delivery = STATION_DELIVERY_UNKNOWN;
    assert(station_manager_update(manager, id, &updated) == ESP_OK);
    assert(station_manager_get(manager, id, &updated) == ESP_OK);
    assert(updated.id == id);
    assert(strcmp(updated.name, "Updated") == 0);

    assert(station_manager_destroy(manager) == ESP_OK);
}

static void test_repeated_initialization_preserves_state(void)
{
    station_manager_t *manager = new_manager();
    station_t station = make_station(
        "Persistent in RAM",
        "https://radio.example/persistent",
        STATION_SOURCE_MANUAL);
    station_id_t first_id = 0U;
    assert(station_manager_add(manager, &station, &first_id) == ESP_OK);

    station_t temporary = make_station(
        "Temporary",
        "https://radio.example/temporary",
        STATION_SOURCE_RADIO_BROWSER);
    assert(station_manager_select_temporary(manager, &temporary) == ESP_OK);

    station_t selected_before;
    assert(station_manager_get_selected(
               manager,
               &selected_before) == ESP_OK);
    size_t count_before = 0U;
    assert(station_manager_get_favorite_count(
               manager,
               &count_before) == ESP_OK);

    assert(station_manager_initialize(manager) == ESP_ERR_INVALID_STATE);

    size_t count_after = 0U;
    station_t selected_after;
    station_t preserved;
    assert(station_manager_get_favorite_count(
               manager,
               &count_after) == ESP_OK);
    assert(count_after == count_before);
    assert(station_manager_get(manager, first_id, &preserved) == ESP_OK);
    assert(preserved.id == first_id);
    assert(station_manager_get_selected(
               manager,
               &selected_after) == ESP_OK);
    assert(selected_after.id == selected_before.id);
    assert(strcmp(
               selected_after.stream_url,
               selected_before.stream_url) == 0);

    station_t next = make_station(
        "After rejected initialize",
        "https://radio.example/after-init",
        STATION_SOURCE_MANUAL);
    station_id_t next_id = 0U;
    assert(station_manager_add(manager, &next, &next_id) == ESP_OK);
    assert(next_id != first_id);
    assert(next_id != selected_before.id);
    assert(next_id > selected_before.id);

    assert(station_manager_destroy(manager) == ESP_OK);
}

static void test_url_syntax_and_metadata_values(void)
{
    const char *valid_urls[] = {
        "https://radio.example/stream",
        "http://radio.example/live",
        "https://radio.example/live?rand=abc",
        "HTTPS://radio.example/live",
        "https://radio.example:8080/live",
        "http://192.0.2.1:8000/live",
        "https://[2001:db8::1]:443/live",
        "https://radio.example?",
        "https://radio.example/live#fragment",
        "https://user:password@radio.example/live",
    };
    const char *invalid_urls[] = {
        "https://radio example/live",
        "https://:8080/live",
        "https:///live",
        "ftp://radio.example/live",
        "https://radio.example/live\t",
        "https://radio.example/live\r\n",
    };

    station_manager_t *manager = new_manager();
    for (size_t index = 0U;
         index < sizeof(valid_urls) / sizeof(valid_urls[0]);
         ++index) {
        station_t station = make_station(
            "Valid URL",
            valid_urls[index],
            STATION_SOURCE_MANUAL);
        station_id_t id = 0U;
        assert(station_manager_add(manager, &station, &id) == ESP_OK);
        station_t stored;
        assert(station_manager_get(manager, id, &stored) == ESP_OK);
        assert(strcmp(stored.stream_url, valid_urls[index]) == 0);
    }

    station_t invalid = make_station(
        "Invalid URL",
        invalid_urls[0],
        STATION_SOURCE_MANUAL);
    station_id_t id = 0U;
    for (size_t index = 0U;
         index < sizeof(invalid_urls) / sizeof(invalid_urls[0]);
         ++index) {
        snprintf(
            invalid.stream_url,
            sizeof(invalid.stream_url),
            "%s",
            invalid_urls[index]);
        assert(station_manager_add(
                   manager,
                   &invalid,
                   &id) == STATION_MANAGER_ERR_INVALID_STATION);
    }

    char del_url[] = "https://radio.example/live";
    del_url[sizeof(del_url) - 2U] = (char)0x7F;
    snprintf(
        invalid.stream_url,
        sizeof(invalid.stream_url),
        "%s",
        del_url);
    assert(station_manager_add(
               manager,
               &invalid,
               &id) == STATION_MANAGER_ERR_INVALID_STATION);

    memset(invalid.stream_url, 'a', sizeof(invalid.stream_url));
    assert(station_manager_add(
               manager,
               &invalid,
               &id) == STATION_MANAGER_ERR_INVALID_STATION);

    station_t unknown_metadata = make_station(
        "Unknown metadata",
        "https://radio.example/unknown",
        STATION_SOURCE_MANUAL);
    unknown_metadata.delivery = STATION_DELIVERY_UNKNOWN;
    unknown_metadata.codec[0] = '\0';
    assert(station_manager_add(
               manager,
               &unknown_metadata,
               &id) == ESP_OK);

    assert(station_manager_destroy(manager) == ESP_OK);
}

static void test_enum_boundaries(void)
{
    station_manager_t *manager = new_manager();
    station_t station = make_station(
        "Enum test",
        "https://radio.example/enum",
        STATION_SOURCE_MANUAL);
    station_id_t id = 0U;

    station.delivery = STATION_DELIVERY_UNKNOWN;
    station.source = STATION_SOURCE_FACTORY;
    assert(station_manager_add(
               manager,
               &station,
               &id) == STATION_MANAGER_ERR_INVALID_STATION);

    station.source = STATION_SOURCE_MANUAL;
    station.delivery = STATION_DELIVERY_HLS;
    assert(station_manager_add(manager, &station, &id) == ESP_OK);

    station.stream_url[sizeof(station.stream_url) - 1U] = '\0';
    station.delivery = (station_delivery_t)-1;
    snprintf(
        station.stream_url,
        sizeof(station.stream_url),
        "https://radio.example/enum-negative-delivery");
    assert(station_manager_add(
               manager,
               &station,
               &id) == STATION_MANAGER_ERR_INVALID_STATION);

    station.delivery = (station_delivery_t)(STATION_DELIVERY_HLS + 1);
    snprintf(
        station.stream_url,
        sizeof(station.stream_url),
        "https://radio.example/enum-high-delivery");
    assert(station_manager_add(
               manager,
               &station,
               &id) == STATION_MANAGER_ERR_INVALID_STATION);

    station.delivery = STATION_DELIVERY_UNKNOWN;
    station.source = (station_source_t)-1;
    snprintf(
        station.stream_url,
        sizeof(station.stream_url),
        "https://radio.example/enum-negative-source");
    assert(station_manager_add(
               manager,
               &station,
               &id) == STATION_MANAGER_ERR_INVALID_STATION);

    station.source = (station_source_t)(STATION_SOURCE_RADIO_BROWSER + 1);
    snprintf(
        station.stream_url,
        sizeof(station.stream_url),
        "https://radio.example/enum-high-source");
    assert(station_manager_add(
               manager,
               &station,
               &id) == STATION_MANAGER_ERR_INVALID_STATION);

    assert(station_manager_destroy(manager) == ESP_OK);
}

static void test_source_is_immutable_on_update(void)
{
    station_manager_t *manager = new_manager();
    station_t manual = make_station(
        "Manual",
        "https://radio.example/manual",
        STATION_SOURCE_MANUAL);
    station_id_t manual_id = 0U;
    assert(station_manager_add(manager, &manual, &manual_id) == ESP_OK);

    station_t changed = manual;
    snprintf(changed.name, sizeof(changed.name), "Changed");
    changed.source = STATION_SOURCE_FACTORY;
    snprintf(
        changed.stream_url,
        sizeof(changed.stream_url),
        "https://radio.example/manual-updated");
    assert(station_manager_update(
               manager,
               manual_id,
               &changed) == STATION_MANAGER_ERR_SOURCE_IMMUTABLE);
    station_t stored;
    assert(station_manager_get(manager, manual_id, &stored) == ESP_OK);
    assert(stored.source == STATION_SOURCE_MANUAL);
    assert(strcmp(stored.name, "Manual") == 0);

    station_t remote = make_station(
        "Radio Browser",
        "https://radio.example/remote",
        STATION_SOURCE_RADIO_BROWSER);
    station_id_t remote_id = 0U;
    assert(station_manager_add(manager, &remote, &remote_id) == ESP_OK);
    remote.source = STATION_SOURCE_MANUAL;
    snprintf(
        remote.stream_url,
        sizeof(remote.stream_url),
        "https://radio.example/remote-updated");
    assert(station_manager_update(
               manager,
               remote_id,
               &remote) == STATION_MANAGER_ERR_SOURCE_IMMUTABLE);
    assert(station_manager_get(manager, remote_id, &stored) == ESP_OK);
    assert(stored.source == STATION_SOURCE_RADIO_BROWSER);

    remote.source = STATION_SOURCE_RADIO_BROWSER;
    assert(station_manager_update(manager, remote_id, &remote) == ESP_OK);
    assert(station_manager_destroy(manager) == ESP_OK);
}

static void test_temporary_favorite_semantics(void)
{
    station_manager_t *manager = new_manager();
    station_t temporary = make_station(
        "Temporary",
        "https://radio.example/temporary-favorite",
        STATION_SOURCE_RADIO_BROWSER);
    assert(station_manager_select_temporary(manager, &temporary) == ESP_OK);

    station_t selected;
    assert(station_manager_get_selected(manager, &selected) == ESP_OK);
    const station_id_t temporary_id = selected.id;
    assert(station_manager_set_favorite(
               manager,
               temporary_id,
               false) == ESP_OK);
    assert(station_manager_get_selected(manager, &selected) == ESP_OK);
    assert(selected.id == temporary_id);
    assert(!selected.favorite);

    station_t duplicate = temporary;
    station_id_t duplicate_id = 0U;
    assert(station_manager_add(
               manager,
               &duplicate,
               &duplicate_id) == STATION_MANAGER_ERR_DUPLICATE);
    assert(station_manager_get_selected(manager, &selected) == ESP_OK);
    assert(selected.id == temporary_id);
    assert(!selected.favorite);

    assert(station_manager_set_favorite(
               manager,
               temporary_id,
               true) == ESP_OK);
    assert(station_manager_get(manager, temporary_id, &selected) == ESP_OK);
    assert(selected.favorite);
    assert(station_manager_select(manager, temporary_id) == ESP_OK);
    assert(station_manager_remove(manager, temporary_id) == ESP_OK);
    assert(station_manager_get_selected(
               manager,
               &selected) == ESP_ERR_NOT_FOUND);
    assert(station_manager_clear_selection(manager) == ESP_OK);
    assert(station_manager_get_selected(
               manager,
               &selected) == ESP_ERR_NOT_FOUND);
    assert(station_manager_destroy(manager) == ESP_OK);
}

static void test_ids_are_not_reused(void)
{
    station_manager_t *manager = new_manager();
    station_t station = make_station(
        "ID one",
        "https://radio.example/id-one",
        STATION_SOURCE_MANUAL);
    station_id_t first_id = 0U;
    assert(station_manager_add(manager, &station, &first_id) == ESP_OK);
    assert((first_id & 0x8000000000000000ULL) != 0U);
    assert(station_manager_remove(manager, first_id) == ESP_OK);

    station = make_station(
        "ID two",
        "https://radio.example/id-two",
        STATION_SOURCE_MANUAL);
    station_id_t second_id = 0U;
    assert(station_manager_add(manager, &station, &second_id) == ESP_OK);
    assert(second_id != first_id);
    assert(second_id > first_id);

    assert(station_manager_destroy(manager) == ESP_OK);
}

static void test_temporary_id_promotion_and_url_validation(void)
{
    station_manager_t *manager = new_manager();
    station_t temporary = make_station(
        "Remote",
        "https://remote.example/live?rand=preserve",
        STATION_SOURCE_RADIO_BROWSER);
    snprintf(
        temporary.provider_id,
        sizeof(temporary.provider_id),
        "provider-1");

    assert(station_manager_select_temporary(manager, &temporary) == ESP_OK);
    station_t selected;
    assert(station_manager_get_selected(manager, &selected) == ESP_OK);
    assert(selected.favorite == false);
    const station_id_t temporary_id = selected.id;
    assert((temporary_id & 0x8000000000000000ULL) != 0U);
    assert(strcmp(
               selected.stream_url,
               "https://remote.example/live?rand=preserve") == 0);

    assert(station_manager_set_favorite(
               manager,
               temporary_id,
               true) == ESP_OK);
    assert(station_manager_get(manager, temporary_id, &selected) == ESP_OK);
    assert(selected.id == temporary_id);
    assert(selected.favorite);

    station_t invalid = make_station(
        "Invalid",
        "ftp://remote.example/live",
        STATION_SOURCE_MANUAL);
    station_id_t invalid_id = 0U;
    assert(station_manager_add(
               manager,
               &invalid,
               &invalid_id) == STATION_MANAGER_ERR_INVALID_STATION);

    assert(station_manager_destroy(manager) == ESP_OK);
}

static void test_capacity_and_selection_removal(void)
{
    station_manager_t *manager = new_manager();
    size_t count = 0U;

    for (size_t index = 0U; index < STATION_MANAGER_MAX_FAVORITES - 1U;
         ++index) {
        char url[STATION_URL_MAX_LEN + 1U];
        snprintf(
            url,
            sizeof(url),
            "https://radio.example/%u",
            (unsigned)index);
        station_t station = make_station(
            "Capacity station",
            url,
            STATION_SOURCE_MANUAL);
        station_id_t id = 0U;
        assert(station_manager_add(manager, &station, &id) == ESP_OK);
    }

    assert(station_manager_get_favorite_count(manager, &count) == ESP_OK);
    assert(count == STATION_MANAGER_MAX_FAVORITES);

    station_t extra = make_station(
        "Overflow",
        "https://radio.example/overflow",
        STATION_SOURCE_MANUAL);
    station_id_t extra_id = 0U;
    assert(station_manager_add(
               manager,
               &extra,
               &extra_id) == STATION_MANAGER_ERR_FAVORITE_LIMIT);
    assert(station_manager_get_favorite_count(manager, &count) == ESP_OK);
    assert(count == STATION_MANAGER_MAX_FAVORITES);

    station_t remote = make_station(
        "Remote at capacity",
        "https://radio.example/remote",
        STATION_SOURCE_RADIO_BROWSER);
    assert(station_manager_select_temporary(manager, &remote) == ESP_OK);
    assert(station_manager_get_selected(manager, &remote) == ESP_OK);
    assert(station_manager_set_favorite(
               manager,
               remote.id,
               true) == STATION_MANAGER_ERR_FAVORITE_LIMIT);
    assert(station_manager_get_favorite_count(manager, &count) == ESP_OK);
    assert(count == STATION_MANAGER_MAX_FAVORITES);

    assert(station_manager_select(
               manager,
               0x0000000000000001ULL) == ESP_OK);
    assert(station_manager_set_favorite(
               manager,
               0x0000000000000001ULL,
               false) == ESP_OK);
    assert(station_manager_get_selected(manager, &extra) == ESP_OK);
    assert(extra.favorite == false);

    assert(station_manager_destroy(manager) == ESP_OK);
}

static void test_invalid_ids_and_uninitialized_state(void)
{
    station_manager_t *manager = NULL;
    assert(station_manager_create(&manager) == ESP_OK);

    size_t count = 0U;
    assert(station_manager_get_favorite_count(
               manager,
               &count) == ESP_ERR_INVALID_STATE);
    station_t station;
    assert(station_manager_get(
               manager,
               0U,
               &station) == STATION_MANAGER_ERR_INVALID_ID);
    assert(station_manager_remove(
               manager,
               0U) == STATION_MANAGER_ERR_INVALID_ID);
    assert(station_manager_destroy(manager) == ESP_OK);
}

typedef struct {
    station_manager_t *manager;
    pthread_barrier_t *barrier;
    const char *url;
    station_source_t source;
    esp_err_t result;
    station_id_t id;
} add_thread_arg_t;

static void *add_thread(void *context)
{
    add_thread_arg_t *argument = (add_thread_arg_t *)context;
    station_t station = make_station(
        "Concurrent station",
        argument->url,
        argument->source);
    pthread_barrier_wait(argument->barrier);
    argument->result = station_manager_add(
        argument->manager,
        &station,
        &argument->id);
    return NULL;
}

typedef struct {
    station_manager_t *manager;
    pthread_barrier_t *barrier;
    const char *url;
    esp_err_t result;
    station_id_t id;
} temporary_thread_arg_t;

static void *temporary_thread(void *context)
{
    temporary_thread_arg_t *argument = (temporary_thread_arg_t *)context;
    station_t station = make_station(
        "Concurrent temporary",
        argument->url,
        STATION_SOURCE_RADIO_BROWSER);
    pthread_barrier_wait(argument->barrier);
    argument->result = station_manager_select_temporary(
        argument->manager,
        &station);
    return NULL;
}

static void start_two_threads(
    pthread_t threads[2],
    pthread_barrier_t *barrier,
    void *(*routine)(void *),
    void *arguments[2])
{
    assert(pthread_barrier_init(barrier, NULL, 2U) == 0);
    assert(pthread_create(&threads[0], NULL, routine, arguments[0]) == 0);
    assert(pthread_create(&threads[1], NULL, routine, arguments[1]) == 0);
    assert(pthread_join(threads[0], NULL) == 0);
    assert(pthread_join(threads[1], NULL) == 0);
    assert(pthread_barrier_destroy(barrier) == 0);
}

static void test_concurrent_same_url(void)
{
    station_manager_t *manager = new_manager();
    pthread_t threads[2];
    pthread_barrier_t barrier;
    add_thread_arg_t arguments[2] = {
        {
            .manager = manager,
            .barrier = &barrier,
            .url = "https://radio.example/concurrent-same",
            .source = STATION_SOURCE_MANUAL,
        },
        {
            .manager = manager,
            .barrier = &barrier,
            .url = "https://radio.example/concurrent-same",
            .source = STATION_SOURCE_MANUAL,
        },
    };
    void *contexts[2] = {&arguments[0], &arguments[1]};
    start_two_threads(threads, &barrier, add_thread, contexts);

    const bool first_ok = arguments[0].result == ESP_OK;
    const bool second_ok = arguments[1].result == ESP_OK;
    assert(first_ok != second_ok);
    assert(first_ok ||
           arguments[0].result == STATION_MANAGER_ERR_DUPLICATE);
    assert(second_ok ||
           arguments[1].result == STATION_MANAGER_ERR_DUPLICATE);
    assert(arguments[0].id != arguments[1].id ||
           !first_ok || !second_ok);

    size_t count = 0U;
    assert(station_manager_get_favorite_count(manager, &count) == ESP_OK);
    assert(count == 2U);
    assert(station_manager_destroy(manager) == ESP_OK);
}

static void test_concurrent_distinct_urls_and_temporary_selection(void)
{
    station_manager_t *manager = new_manager();
    pthread_t threads[2];
    pthread_barrier_t barrier;
    add_thread_arg_t add_arguments[2] = {
        {
            .manager = manager,
            .barrier = &barrier,
            .url = "https://radio.example/concurrent-one",
            .source = STATION_SOURCE_MANUAL,
        },
        {
            .manager = manager,
            .barrier = &barrier,
            .url = "https://radio.example/concurrent-two",
            .source = STATION_SOURCE_MANUAL,
        },
    };
    void *add_contexts[2] = {
        &add_arguments[0],
        &add_arguments[1],
    };
    start_two_threads(threads, &barrier, add_thread, add_contexts);
    assert(add_arguments[0].result == ESP_OK);
    assert(add_arguments[1].result == ESP_OK);
    assert(add_arguments[0].id != add_arguments[1].id);

    pthread_barrier_t temporary_barrier;
    temporary_thread_arg_t temporary_arguments[2] = {
        {
            .manager = manager,
            .barrier = &temporary_barrier,
            .url = "https://radio.example/concurrent-temporary-one",
        },
        {
            .manager = manager,
            .barrier = &temporary_barrier,
            .url = "https://radio.example/concurrent-temporary-two",
        },
    };
    void *temporary_contexts[2] = {
        &temporary_arguments[0],
        &temporary_arguments[1],
    };
    start_two_threads(
        threads,
        &temporary_barrier,
        temporary_thread,
        temporary_contexts);
    assert(temporary_arguments[0].result == ESP_OK);
    assert(temporary_arguments[1].result == ESP_OK);

    station_t selected;
    assert(station_manager_get_selected(manager, &selected) == ESP_OK);
    assert((selected.id & 0x8000000000000000ULL) != 0U);

    station_t after_temporary = make_station(
        "After temporary selections",
        "https://radio.example/after-temporary",
        STATION_SOURCE_MANUAL);
    station_id_t after_temporary_id = 0U;
    assert(station_manager_add(
               manager,
               &after_temporary,
               &after_temporary_id) == ESP_OK);
    assert(after_temporary_id > selected.id);
    assert(station_manager_destroy(manager) == ESP_OK);
}

static void test_concurrent_limit(void)
{
    station_manager_t *manager = new_manager();
    for (size_t index = 0U; index < STATION_MANAGER_MAX_FAVORITES - 2U;
         ++index) {
        char url[STATION_URL_MAX_LEN + 1U];
        snprintf(
            url,
            sizeof(url),
            "https://radio.example/concurrent-limit/%u",
            (unsigned)index);
        station_t station = make_station(
            "Concurrent limit",
            url,
            STATION_SOURCE_MANUAL);
        station_id_t id = 0U;
        assert(station_manager_add(manager, &station, &id) == ESP_OK);
    }

    pthread_t threads[2];
    pthread_barrier_t barrier;
    add_thread_arg_t arguments[2] = {
        {
            .manager = manager,
            .barrier = &barrier,
            .url = "https://radio.example/concurrent-limit/a",
            .source = STATION_SOURCE_MANUAL,
        },
        {
            .manager = manager,
            .barrier = &barrier,
            .url = "https://radio.example/concurrent-limit/b",
            .source = STATION_SOURCE_MANUAL,
        },
    };
    void *contexts[2] = {&arguments[0], &arguments[1]};
    start_two_threads(threads, &barrier, add_thread, contexts);

    const size_t successes =
        (arguments[0].result == ESP_OK ? 1U : 0U) +
        (arguments[1].result == ESP_OK ? 1U : 0U);
    assert(successes == 1U);
    assert(
        arguments[0].result == ESP_OK ||
        arguments[0].result == STATION_MANAGER_ERR_FAVORITE_LIMIT);
    assert(
        arguments[1].result == ESP_OK ||
        arguments[1].result == STATION_MANAGER_ERR_FAVORITE_LIMIT);

    size_t count = 0U;
    assert(station_manager_get_favorite_count(manager, &count) == ESP_OK);
    assert(count == STATION_MANAGER_MAX_FAVORITES);
    assert(station_manager_destroy(manager) == ESP_OK);
}

int main(void)
{
    test_layout_and_factory();
    test_add_update_and_duplicate_rules();
    test_repeated_initialization_preserves_state();
    test_url_syntax_and_metadata_values();
    test_enum_boundaries();
    test_source_is_immutable_on_update();
    test_temporary_favorite_semantics();
    test_ids_are_not_reused();
    test_temporary_id_promotion_and_url_validation();
    test_capacity_and_selection_removal();
    test_invalid_ids_and_uninitialized_state();
    test_concurrent_same_url();
    test_concurrent_distinct_urls_and_temporary_selection();
    test_concurrent_limit();
    puts("station_manager host tests: ok");
    return 0;
}
