#include "application_controller.h"

#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

struct application_discovery_page {
    station_t station;
};

typedef struct {
    station_t station;
} catalog_backend_t;

typedef struct {
    unsigned play_calls;
    unsigned stop_calls;
    bool fail_stop_once;
    bool fail_all_stops;
    application_command_t last_command;
} catalog_command_context_t;

typedef struct {
    bool fail;
} catalog_mutation_context_t;

static esp_err_t backend_search(
    const application_discovery_query_t *query,
    uint64_t request_id,
    uint64_t deadline_us,
    application_discovery_page_t **page,
    void *context)
{
    (void)request_id;
    (void)deadline_us;
    catalog_backend_t *backend = context;
    struct application_discovery_page *created = calloc(1U, sizeof(*created));
    assert(created != NULL);
    created->station = backend->station;
    snprintf(
        created->station.name,
        sizeof(created->station.name),
        "%s",
        query->name[0] != '\0' ? query->name : backend->station.name);
    *page = (application_discovery_page_t *)created;
    return ESP_OK;
}

static esp_err_t backend_info(
    const application_discovery_page_t *page,
    application_discovery_page_info_t *info,
    void *context)
{
    (void)page;
    (void)context;
    *info = (application_discovery_page_info_t) {
        .count = 1U,
        .offset = 0U,
        .limit = 1U,
        .has_more = false,
    };
    return ESP_OK;
}

static esp_err_t backend_view(
    const application_discovery_page_t *page,
    size_t index,
    application_station_view_t *view,
    void *context)
{
    (void)context;
    if (index != 0U) {
        return ESP_ERR_NOT_FOUND;
    }
    const station_t *station =
        &((const struct application_discovery_page *)page)->station;
    memset(view, 0, sizeof(*view));
    snprintf(view->name, sizeof(view->name), "%s", station->name);
    snprintf(
        view->country_code,
        sizeof(view->country_code),
        "%s",
        station->country_code);
    view->compatibility = APPLICATION_STATION_COMPATIBILITY_COMPATIBLE;
    return ESP_OK;
}

static esp_err_t backend_model(
    const application_discovery_page_t *page,
    size_t index,
    station_t *station,
    void *context)
{
    (void)context;
    if (index != 0U) {
        return ESP_ERR_NOT_FOUND;
    }
    *station = ((const struct application_discovery_page *)page)->station;
    return ESP_OK;
}

static void backend_release(
    application_discovery_page_t *page,
    void *context)
{
    (void)context;
    free(page);
}

static esp_err_t backend_cancel(uint64_t request_id, void *context)
{
    (void)request_id;
    (void)context;
    return ESP_ERR_NOT_FOUND;
}

static esp_err_t command_sink(
    const application_command_t *command,
    void *context)
{
    catalog_command_context_t *commands = context;
    commands->last_command = *command;
    if (command->event.type == APPLICATION_EVENT_AUDIO_PLAY) {
        ++commands->play_calls;
    } else if (command->event.type == APPLICATION_EVENT_AUDIO_STOP) {
        ++commands->stop_calls;
        if (commands->fail_all_stops ||
            (commands->fail_stop_once && commands->stop_calls == 1U)) {
            return ESP_FAIL;
        }
    }
    return ESP_OK;
}

static esp_err_t mutation_sink(
    station_manager_t *manager,
    application_station_mutation_t mutation,
    void *mutation_context,
    void *context)
{
    catalog_mutation_context_t *mutations = context;
    if (mutations->fail) {
        return ESP_FAIL;
    }
    return mutation(manager, mutation_context);
}

static bool wait_for_catalog_state(
    application_controller_t *controller,
    application_catalog_operation_state_t expected,
    int32_t error)
{
    for (unsigned attempt = 0U; attempt < 300U; ++attempt) {
        application_state_t state;
        assert(application_controller_get_state(controller, &state) == ESP_OK);
        if (state.catalog_operation_state == expected &&
            (expected != APPLICATION_CATALOG_OPERATION_ERROR ||
             state.catalog_operation_error == error)) {
            return true;
        }
        usleep(10000U);
    }
    return false;
}

static bool wait_for_discovery_ready(
    application_controller_t *controller)
{
    for (unsigned attempt = 0U; attempt < 300U; ++attempt) {
        application_discovery_state_t state;
        assert(application_controller_get_discovery_state(
                   controller,
                   &state) == ESP_OK);
        if (state.phase == APPLICATION_DISCOVERY_READY) {
            return true;
        }
        usleep(10000U);
    }
    return false;
}

static bool wait_for_play_calls(
    catalog_command_context_t *commands,
    unsigned expected)
{
    for (unsigned attempt = 0U; attempt < 300U; ++attempt) {
        if (commands->play_calls >= expected) {
            return true;
        }
        usleep(10000U);
    }
    return false;
}

static application_event_t audio_event(
    application_playback_state_t state,
    uint64_t request_id,
    uint32_t generation)
{
    return (application_event_t) {
        .type = APPLICATION_EVENT_AUDIO_STATE_CHANGED,
        .payload = {
            .audio = {
                .state = state,
                .error = ESP_OK,
                .request_id = request_id,
                .session_generation = generation,
            },
        },
    };
}

int main(void)
{
    station_manager_t *manager = NULL;
    assert(station_manager_create(&manager) == ESP_OK);
    assert(station_manager_initialize(manager) == ESP_OK);

    catalog_backend_t backend = {0};
    snprintf(
        backend.station.name,
        sizeof(backend.station.name),
        "Remote AAC");
    snprintf(
        backend.station.stream_url,
        sizeof(backend.station.stream_url),
        "https://remote.example/aac");
    snprintf(
        backend.station.provider_id,
        sizeof(backend.station.provider_id),
        "remote-1");
    snprintf(
        backend.station.country_code,
        sizeof(backend.station.country_code),
        "BR");
    snprintf(
        backend.station.codec,
        sizeof(backend.station.codec),
        "AAC");
    backend.station.source = STATION_SOURCE_RADIO_BROWSER;
    backend.station.delivery = STATION_DELIVERY_DIRECT_STREAM;

    catalog_command_context_t commands = {0};
    catalog_mutation_context_t mutations = {0};
    application_controller_config_t config;
    application_controller_config_default(&config);
    config.station_manager = manager;
    config.discovery_backend = (application_discovery_backend_t) {
        .search = backend_search,
        .page_get_info = backend_info,
        .page_copy_station = backend_view,
        .page_copy_station_model = backend_model,
        .page_release = backend_release,
        .cancel = backend_cancel,
        .context = &backend,
    };
    config.command_sink = command_sink;
    config.command_sink_context = &commands;
    config.station_mutation_sink = mutation_sink;
    config.station_mutation_context = &mutations;

    application_controller_t *controller = NULL;
    assert(application_controller_create(&controller, &config) == ESP_OK);
    assert(application_controller_start(controller) == ESP_OK);

    application_discovery_query_t query = {0};
    snprintf(query.name, sizeof(query.name), "Remote");
    query.limit = 1U;
    uint64_t discovery_request_id = 0U;
    assert(application_controller_request_search(
               controller,
               &query,
               &discovery_request_id) == ESP_OK);
    assert(wait_for_discovery_ready(controller));

    application_discovery_state_t discovery_state;
    assert(application_controller_get_discovery_state(
               controller,
               &discovery_state) == ESP_OK);
    const application_station_token_t token = {
        .discovery_request_id = discovery_request_id,
        .page_generation = discovery_state.page_generation,
        .result_index = 0U,
    };

    assert(application_controller_request_discovery_play(
               controller,
               token,
               APPLICATION_EVENT_ORIGIN_UI) == ESP_OK);
    assert(wait_for_play_calls(&commands, 1U));
    assert(commands.last_command.station_valid);
    assert(commands.last_command.event.type == APPLICATION_EVENT_AUDIO_PLAY);
    assert(commands.last_command.event.payload.command.temporary);
    assert(strcmp(
               commands.last_command.station.stream_url,
               backend.station.stream_url) == 0);

    assert(application_controller_request_discovery_favorite(
               controller,
               token,
               APPLICATION_EVENT_ORIGIN_UI) == ESP_OK);
    assert(wait_for_catalog_state(
        controller,
        APPLICATION_CATALOG_OPERATION_COMPLETED,
        ESP_OK));

    size_t favorite_count = 0U;
    assert(application_controller_get_favorite_count(
               controller,
               &favorite_count) == ESP_OK);
    const size_t favorite_count_after_remote = favorite_count;
    assert(favorite_count_after_remote >= 1U);

    assert(application_controller_request_discovery_favorite(
               controller,
               token,
               APPLICATION_EVENT_ORIGIN_UI) == ESP_OK);
    assert(wait_for_catalog_state(
        controller,
        APPLICATION_CATALOG_OPERATION_ERROR,
        STATION_MANAGER_ERR_DUPLICATE));
    assert(application_controller_get_favorite_count(
               controller,
               &favorite_count) == ESP_OK);
    assert(favorite_count == favorite_count_after_remote);

    station_t factory;
    assert(station_manager_get(manager, 1U, &factory) == ESP_OK);
    assert(application_controller_request_play(
               controller,
               factory.id,
               false,
               APPLICATION_EVENT_ORIGIN_UI) == ESP_OK);
    assert(wait_for_play_calls(&commands, 2U));
    application_state_t state;
    assert(application_controller_get_state(controller, &state) == ESP_OK);
    application_event_t connecting = audio_event(
        APPLICATION_PLAYBACK_STATE_CONNECTING,
        state.last_command_request_id,
        7U);
    application_event_t playing = audio_event(
        APPLICATION_PLAYBACK_STATE_PLAYING,
        state.last_command_request_id,
        7U);
    assert(application_controller_publish(
               controller,
               &connecting) == ESP_OK);
    assert(application_controller_publish(
               controller,
               &playing) == ESP_OK);
    usleep(30000U);

    commands.fail_stop_once = true;
    assert(application_controller_request_unfavorite(
               controller,
               factory.id,
               APPLICATION_EVENT_ORIGIN_UI) == ESP_OK);
    usleep(30000U);
    assert(commands.stop_calls >= 2U);
    assert(application_controller_get_state(controller, &state) == ESP_OK);
    application_event_t standby = audio_event(
        APPLICATION_PLAYBACK_STATE_STANDBY,
        state.last_command_request_id,
        0U);
    assert(application_controller_publish(
               controller,
               &standby) == ESP_OK);
    assert(wait_for_catalog_state(
        controller,
        APPLICATION_CATALOG_OPERATION_COMPLETED,
        ESP_OK));

    station_t remote_favorite;
    assert(application_controller_get_favorite_count(
               controller,
               &favorite_count) == ESP_OK);
    const size_t favorite_count_after_factory_unfavorite = favorite_count;
    assert(station_manager_get_favorite_at(
               manager,
               favorite_count - 1U,
               &remote_favorite) == ESP_OK);
    commands.fail_stop_once = false;
    assert(application_controller_request_play(
               controller,
               remote_favorite.id,
               false,
               APPLICATION_EVENT_ORIGIN_UI) == ESP_OK);
    assert(wait_for_play_calls(&commands, 3U));
    assert(application_controller_get_state(controller, &state) == ESP_OK);
    connecting = audio_event(
        APPLICATION_PLAYBACK_STATE_CONNECTING,
        state.last_command_request_id,
        8U);
    playing = audio_event(
        APPLICATION_PLAYBACK_STATE_PLAYING,
        state.last_command_request_id,
        8U);
    assert(application_controller_publish(controller, &connecting) == ESP_OK);
    assert(application_controller_publish(controller, &playing) == ESP_OK);
    usleep(30000U);
    commands.fail_all_stops = true;
    assert(application_controller_request_unfavorite(
               controller,
               remote_favorite.id,
               APPLICATION_EVENT_ORIGIN_UI) == ESP_OK);
    assert(wait_for_catalog_state(
        controller,
        APPLICATION_CATALOG_OPERATION_ERROR,
        APPLICATION_CATALOG_ERR_STOP_FAILED));
    assert(application_controller_get_favorite_count(
               controller,
               &favorite_count) == ESP_OK);
    assert(favorite_count == favorite_count_after_factory_unfavorite);

    assert(application_controller_destroy(controller) == ESP_OK);
    assert(station_manager_destroy(manager) == ESP_OK);
    puts("application catalog host tests: ok");
    return 0;
}
