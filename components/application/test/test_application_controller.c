#include "application_controller.h"
#include "station_manager/station_manager.h"

#include <assert.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#define INVALID_STATION_ID 0x7FFFFFFFFFFFFFFFULL

typedef struct {
    atomic_uint calls;
} command_sink_context_t;

static esp_err_t command_sink(
    const application_command_t *command,
    void *context)
{
    command_sink_context_t *sink_context = context;
    assert(command != NULL);
    assert(sink_context != NULL);
    (void)atomic_fetch_add(&sink_context->calls, 1U);
    return ESP_OK;
}

static bool state_matches_active_session(
    const application_state_t *state,
    application_playback_state_t playback_state)
{
    return state->playback_session_valid &&
           state->active_playback_request_id == 1U &&
           state->active_session_generation == 7U &&
           state->playback_state == playback_state;
}

static bool wait_for_state(
    application_controller_t *controller,
    bool (*predicate)(const application_state_t *state),
    application_state_t *last_state)
{
    for (unsigned attempt = 0U; attempt < 100U; ++attempt) {
        application_state_t state;
        if (application_controller_get_state(controller, &state) ==
                ESP_OK &&
            predicate(&state)) {
            if (last_state != NULL) {
                *last_state = state;
            }
            return true;
        }
        usleep(10000U);
    }
    if (last_state != NULL) {
        (void)application_controller_get_state(controller, last_state);
    }
    return false;
}

static bool active_playing(const application_state_t *state)
{
    return state_matches_active_session(
        state,
        APPLICATION_PLAYBACK_STATE_PLAYING);
}

static bool first_command_seen(const application_state_t *state)
{
    return state->last_command_request_id == 1U;
}

static bool invalid_command_recorded(const application_state_t *state)
{
    return state->last_command_request_id == 2U &&
           state->last_command_error_request_id == 2U &&
           state->last_command_error == ESP_ERR_NOT_FOUND &&
           state_matches_active_session(
               state,
               APPLICATION_PLAYBACK_STATE_PLAYING);
}

static bool active_buffering(const application_state_t *state)
{
    return state_matches_active_session(
        state,
        APPLICATION_PLAYBACK_STATE_BUFFERING);
}

static application_event_t audio_event(
    application_playback_state_t state,
    uint64_t request_id,
    uint32_t session_generation)
{
    return (application_event_t) {
        .type = APPLICATION_EVENT_AUDIO_STATE_CHANGED,
        .origin = APPLICATION_EVENT_ORIGIN_UNKNOWN,
        .payload = {
            .audio = {
                .state = state,
                .error = ESP_OK,
                .format_valid = false,
                .request_id = request_id,
                .session_generation = session_generation,
            },
        },
    };
}

int main(void)
{
    station_manager_t *station_manager = NULL;
    assert(station_manager_create(&station_manager) == ESP_OK);
    assert(station_manager_initialize(station_manager) == ESP_OK);

    station_t factory_station;
    assert(station_manager_get(
               station_manager,
               0x0000000000000001ULL,
               &factory_station) == ESP_OK);
    assert(strcmp(factory_station.name, "Rádio Boa Nova") == 0);

    command_sink_context_t sink_context = {
        .calls = 0U,
    };
    application_controller_config_t config;
    application_controller_config_default(&config);
    config.station_manager = station_manager;
    config.command_sink = command_sink;
    config.command_sink_context = &sink_context;

    application_controller_t *controller = NULL;
    assert(application_controller_create(&controller, &config) == ESP_OK);
    assert(application_controller_start(controller) == ESP_OK);

    assert(application_controller_request_play(
               controller,
               factory_station.id,
               false,
               APPLICATION_EVENT_ORIGIN_UI) == ESP_OK);

    application_state_t state;
    assert(wait_for_state(controller, first_command_seen, &state));
    assert(atomic_load(&sink_context.calls) == 1U);
    assert(state.last_command_request_id == 1U);

    application_event_t event = audio_event(
        APPLICATION_PLAYBACK_STATE_CONNECTING,
        1U,
        7U);
    assert(application_controller_publish(
               controller,
               &event) == ESP_OK);
    event = audio_event(
        APPLICATION_PLAYBACK_STATE_PLAYING,
        1U,
        7U);
    assert(application_controller_publish(
               controller,
               &event) == ESP_OK);
    assert(wait_for_state(controller, active_playing, &state));

    assert(application_controller_update_audio_bitrate(
               controller,
               128000U,
               1U,
               7U) == ESP_OK);
    assert(application_controller_get_state(controller, &state) == ESP_OK);
    assert(state.audio_bitrate_bps == 128000U);
    assert(application_controller_update_audio_bitrate(
               controller,
               256000U,
               1U,
               6U) == ESP_ERR_INVALID_STATE);
    assert(application_controller_get_state(controller, &state) == ESP_OK);
    assert(state.audio_bitrate_bps == 128000U);
    assert(application_controller_update_audio_bitrate(
               controller,
               192000U,
               1U,
               7U) == ESP_OK);
    assert(application_controller_get_state(controller, &state) == ESP_OK);
    assert(state.audio_bitrate_bps == 192000U);

    assert(application_controller_request_play(
               controller,
               INVALID_STATION_ID,
               false,
               APPLICATION_EVENT_ORIGIN_UI) == ESP_OK);
    assert(wait_for_state(
               controller,
               invalid_command_recorded,
               &state));
    assert(atomic_load(&sink_context.calls) == 1U);

    event = audio_event(
        APPLICATION_PLAYBACK_STATE_BUFFERING,
        1U,
        7U);
    assert(application_controller_publish(controller, &event) == ESP_OK);
    assert(wait_for_state(controller, active_buffering, &state));
    assert(state.active_playback_request_id == 1U);
    assert(state.active_session_generation == 7U);

    assert(application_controller_destroy(controller) == ESP_OK);
    assert(station_manager_destroy(station_manager) == ESP_OK);
    puts("application controller host tests: ok");
    return 0;
}
