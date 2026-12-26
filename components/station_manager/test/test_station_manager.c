#include "station_manager/station_manager.h"

#include <assert.h>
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
    duplicate.provider_id[0] = 'x';
    duplicate.provider_id[1] = '\0';
    assert(station_manager_add(manager, &duplicate, &duplicate_id) == ESP_OK);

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
    assert(station_manager_get(manager, 0U, NULL) == ESP_ERR_INVALID_ARG);
    assert(station_manager_destroy(manager) == ESP_OK);
}

int main(void)
{
    test_layout_and_factory();
    test_add_update_and_duplicate_rules();
    test_temporary_id_promotion_and_url_validation();
    test_capacity_and_selection_removal();
    test_invalid_ids_and_uninitialized_state();
    puts("station_manager host tests: ok");
    return 0;
}
