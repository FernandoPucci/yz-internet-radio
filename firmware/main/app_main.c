#include "application_controller.h"
#include "audio_engine/audio_engine.h"
#include "audio_output_i2s.h"
#include "bmp280/bmp280.h"
#include "board_config.h"
#include "boot_splash.h"
#include "config_manager/config_manager.h"
#include "display_platform.h"
#include "encoder_driver.h"
#include "firmware_version.h"
#include "input_service.h"
#include "wifi_service/wifi_service.h"
#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_idf_version.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "main_ui.h"
#include "nvs_flash.h"
#include "radio_browser/radio_browser.h"
#include "sdkconfig.h"
#include "standby_controller.h"
#include "station_manager/station_manager.h"
#include "station_storage/station_storage.h"
#include "time_service/time_service.h"

#include <inttypes.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *TAG = "yz_firmware";

static const char *station_source_name(station_source_t source)
{
    switch (source) {
    case STATION_SOURCE_FACTORY:
        return "factory";
    case STATION_SOURCE_MANUAL:
        return "manual";
    case STATION_SOURCE_RADIO_BROWSER:
        return "radio_browser";
    default:
        return "unknown";
    }
}

static const char *station_delivery_name(station_delivery_t delivery)
{
    switch (delivery) {
    case STATION_DELIVERY_DIRECT_STREAM:
        return "direct";
    case STATION_DELIVERY_HLS:
        return "hls";
    default:
        return "unknown";
    }
}

typedef struct {
    display_platform_t display;
    boot_splash_t splash;
    encoder_driver_t encoder;
    application_controller_t *application;
    input_service_t *input;
    wifi_service_t *wifi;
    bmp280_t *bmp280;
    time_service_t *time;
    radio_browser_t *radio_browser;
    station_manager_t *station_manager;
    station_storage_t *station_storage;
    audio_engine_t *audio_engine;
    audio_output_i2s_t *audio_output;
    standby_controller_t *standby;
    uint32_t audio_shutdown_timeout_ms;
    bool display_initialized;
    bool encoder_initialized;
    bool ui_transition_attempted;
    bool ui_ready;
} firmware_context_t;

static firmware_context_t s_context;

struct application_discovery_page {
    radio_browser_search_response_t response;
};

static esp_err_t transition_to_main_ui(void *context);

static esp_err_t discovery_backend_search(
    const application_discovery_query_t *query,
    uint64_t discovery_request_id,
    uint64_t deadline_us,
    application_discovery_page_t **page,
    void *context)
{
    firmware_context_t *firmware = (firmware_context_t *)context;
    if (query == NULL || page == NULL || firmware == NULL ||
        firmware->radio_browser == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    *page = NULL;
    struct application_discovery_page *created =
        heap_caps_malloc_prefer(
            sizeof(*created),
            2U,
            MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT,
            MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (created == NULL) {
        return ESP_ERR_NO_MEM;
    }
    const radio_browser_search_request_t request = {
        .name = query->name,
        .country_code = query->country_code,
        .tag = query->tag,
        .offset = query->offset,
        .limit = query->limit,
        .hide_broken = false,
    };
    const esp_err_t err = radio_browser_search_until_request(
        firmware->radio_browser,
        discovery_request_id,
        &request,
        &created->response,
        deadline_us);
    if (err != ESP_OK) {
        heap_caps_free(created);
        return err == RADIO_BROWSER_ERR_CANCELLED
                   ? APPLICATION_DISCOVERY_ERR_CANCELLED
                   : err == RADIO_BROWSER_ERR_DEADLINE
                         ? APPLICATION_DISCOVERY_ERR_DEADLINE
                         : err;
    }
    *page = (application_discovery_page_t *)created;
    return ESP_OK;
}

static esp_err_t discovery_backend_page_get_info(
    const application_discovery_page_t *page,
    application_discovery_page_info_t *info,
    void *context)
{
    (void)context;
    if (page == NULL || info == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    const struct application_discovery_page *concrete =
        (const struct application_discovery_page *)page;
    *info = (application_discovery_page_info_t) {
        .count = concrete->response.count,
        .offset = concrete->response.offset,
        .limit = concrete->response.limit,
        .has_more = concrete->response.has_more,
    };
    return ESP_OK;
}

static application_station_compatibility_t discovery_station_compatibility(
    const station_t *station)
{
    if (station->delivery == STATION_DELIVERY_HLS) {
        return APPLICATION_STATION_COMPATIBILITY_INCOMPATIBLE;
    }
    if (station->delivery != STATION_DELIVERY_DIRECT_STREAM ||
        station->codec[0] == '\0') {
        return APPLICATION_STATION_COMPATIBILITY_UNKNOWN;
    }
    char codec[STATION_CODEC_MAX_LEN + 1U];
    (void)snprintf(codec, sizeof(codec), "%s", station->codec);
    for (size_t index = 0U; codec[index] != '\0'; ++index) {
        if (codec[index] >= 'A' && codec[index] <= 'Z') {
            codec[index] = (char)(codec[index] - 'A' + 'a');
        }
    }
    return strcmp(codec, "aac") == 0 ||
                   strcmp(codec, "he-aac") == 0 ||
                   strcmp(codec, "aacp") == 0
               ? APPLICATION_STATION_COMPATIBILITY_COMPATIBLE
               : APPLICATION_STATION_COMPATIBILITY_INCOMPATIBLE;
}

static esp_err_t discovery_backend_page_copy_station(
    const application_discovery_page_t *page,
    size_t index,
    application_station_view_t *view,
    void *context)
{
    (void)context;
    if (page == NULL || view == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    const struct application_discovery_page *concrete =
        (const struct application_discovery_page *)page;
    if (index >= concrete->response.count) {
        return ESP_ERR_NOT_FOUND;
    }
    const station_t *station = &concrete->response.results[index].station;
    *view = (application_station_view_t) {
        .station_id = station->id,
        .bitrate_bps = station->bitrate_bps,
        .bitrate_valid = station->bitrate_bps > 0U,
        .delivery =
            station->delivery == STATION_DELIVERY_HLS
                ? APPLICATION_STATION_DELIVERY_HLS
                : station->delivery == STATION_DELIVERY_DIRECT_STREAM
                      ? APPLICATION_STATION_DELIVERY_DIRECT_STREAM
                      : APPLICATION_STATION_DELIVERY_UNKNOWN,
        .compatibility = discovery_station_compatibility(station),
    };
    (void)snprintf(view->name, sizeof(view->name), "%s", station->name);
    (void)snprintf(
        view->country_code,
        sizeof(view->country_code),
        "%s",
        station->country_code);
    (void)snprintf(
        view->country,
        sizeof(view->country),
        "%s",
        station->country);
    (void)snprintf(view->codec, sizeof(view->codec), "%s", station->codec);
    size_t tag_length = 0U;
    for (size_t tag_index = 0U;
         tag_index < STATION_MAX_TAGS;
         ++tag_index) {
        if (station->tags[tag_index][0] == '\0') {
            continue;
        }
        const char *separator = tag_length == 0U ? "" : ", ";
        const int written = snprintf(
            &view->tags[tag_length],
            sizeof(view->tags) - tag_length,
            "%s%s",
            separator,
            station->tags[tag_index]);
        if (written < 0 ||
            (size_t)written >= sizeof(view->tags) - tag_length) {
            break;
        }
        tag_length += (size_t)written;
    }
    return ESP_OK;
}

static esp_err_t discovery_backend_page_copy_station_model(
    const application_discovery_page_t *page,
    size_t index,
    station_t *station,
    void *context)
{
    (void)context;
    if (page == NULL || station == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    const struct application_discovery_page *concrete =
        (const struct application_discovery_page *)page;
    if (index >= concrete->response.count) {
        return ESP_ERR_NOT_FOUND;
    }
    *station = concrete->response.results[index].station;
    return ESP_OK;
}

static void discovery_backend_page_release(
    application_discovery_page_t *page,
    void *context)
{
    (void)context;
    heap_caps_free(page);
}

static esp_err_t discovery_backend_cancel(
    uint64_t discovery_request_id,
    void *context)
{
    firmware_context_t *firmware = (firmware_context_t *)context;
    if (firmware == NULL || firmware->radio_browser == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    const esp_err_t err = radio_browser_cancel_request(
        firmware->radio_browser,
        discovery_request_id);
    return err == RADIO_BROWSER_ERR_CANCELLED ? ESP_OK : err;
}

static esp_err_t application_command_sink(
    const application_command_t *command,
    void *context)
{
    firmware_context_t *firmware = (firmware_context_t *)context;
    if (command == NULL || firmware == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    switch (command->event.type) {
    case APPLICATION_EVENT_AUDIO_TEST_TOGGLE:
        if (firmware->audio_output == NULL) {
            return ESP_ERR_INVALID_STATE;
        }
        return audio_output_i2s_toggle(firmware->audio_output);
    case APPLICATION_EVENT_AUDIO_PLAY:
#if !CONFIG_YZ_AUDIO_I2S_DIAGNOSTIC
        if (firmware->audio_engine == NULL ||
            !command->station_valid) {
            return ESP_ERR_INVALID_STATE;
        }
        if (firmware->wifi == NULL) {
            return ESP_ERR_INVALID_STATE;
        }
        {
            wifi_service_status_t wifi_status;
            const esp_err_t wifi_err = wifi_service_get_status(
                firmware->wifi,
                &wifi_status);
            if (wifi_err != ESP_OK || !wifi_status.ipv4_ready) {
                ESP_LOGW(TAG, "audio start rejected: IPv4 is not ready");
                return ESP_ERR_INVALID_STATE;
            }
        }
        ESP_LOGI(
            TAG,
            "station requested: id=%" PRIu64 " name=\"%s\" country=\"%s\" "
            "language=\"%s\" codec=%s bitrate=%" PRIu32
            " delivery=%s source=%s favorite=%s",
            command->station.id,
            command->station.name,
            command->station.country,
            command->station.language,
            command->station.codec[0] != '\0'
                ? command->station.codec
                : "unknown",
            command->station.bitrate_bps,
            station_delivery_name(command->station.delivery),
            station_source_name(command->station.source),
            command->station.favorite ? "yes" : "no");
        ESP_LOGI(
            TAG,
            "station stream: url=%s source_url=%s provider_id=%s",
            command->station.stream_url,
            command->station.source_url[0] != '\0'
                ? command->station.source_url
                : "-",
            command->station.provider_id[0] != '\0'
                ? command->station.provider_id
                : "-");
        ESP_LOGI(
            TAG,
            "station tags: [%s] [%s] [%s] [%s] [%s] [%s] [%s] [%s]",
            command->station.tags[0],
            command->station.tags[1],
            command->station.tags[2],
            command->station.tags[3],
            command->station.tags[4],
            command->station.tags[5],
            command->station.tags[6],
            command->station.tags[7]);
        return audio_engine_play(
            firmware->audio_engine,
            command->station.stream_url,
            command->request_id);
#else
        return ESP_ERR_NOT_SUPPORTED;
#endif
    case APPLICATION_EVENT_AUDIO_STOP:
#if !CONFIG_YZ_AUDIO_I2S_DIAGNOSTIC
        if (firmware->audio_engine == NULL) {
            return ESP_ERR_INVALID_STATE;
        }
        return audio_engine_stop_request(
            firmware->audio_engine,
            command->request_id);
#else
        return ESP_ERR_NOT_SUPPORTED;
#endif
    case APPLICATION_EVENT_NONE:
    default:
        return ESP_ERR_NOT_SUPPORTED;
    }
}

static esp_err_t application_station_mutation_sink(
    station_manager_t *manager,
    application_station_mutation_t mutation,
    void *mutation_context,
    void *context)
{
    firmware_context_t *firmware = (firmware_context_t *)context;
    if (firmware == NULL ||
        firmware->station_storage == NULL ||
        manager == NULL ||
        mutation == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    return station_storage_commit_manager_mutation(
        firmware->station_storage,
        manager,
        mutation,
        mutation_context);
}

#if !CONFIG_YZ_AUDIO_I2S_DIAGNOSTIC
static void audio_engine_metadata_sink(
    const char *metadata,
    size_t bytes,
    void *context)
{
    firmware_context_t *firmware = (firmware_context_t *)context;
    if (firmware == NULL || firmware->application == NULL ||
        metadata == NULL || bytes == 0U) {
        return;
    }
    (void)application_controller_publish_audio_metadata(
        firmware->application,
        metadata,
        bytes);
}

static void audio_engine_bitrate_sink(
    uint32_t bitrate_bps,
    uint64_t request_id,
    uint32_t session_generation,
    void *context)
{
    firmware_context_t *firmware = (firmware_context_t *)context;
    if (firmware == NULL || firmware->application == NULL) {
        return;
    }
    (void)application_controller_update_audio_bitrate(
        firmware->application,
        bitrate_bps,
        request_id,
        session_generation);
}

static void audio_engine_event_sink(
    audio_engine_state_t state,
    esp_err_t error,
    const audio_engine_snapshot_t *snapshot,
    uint64_t request_id,
    uint32_t session_generation,
    void *context)
{
    firmware_context_t *firmware = (firmware_context_t *)context;
    if (firmware == NULL || firmware->application == NULL) {
        return;
    }

    application_playback_state_t playback_state =
        APPLICATION_PLAYBACK_STATE_STANDBY;
    switch (state) {
    case AUDIO_ENGINE_STATE_CONNECTING:
        playback_state = APPLICATION_PLAYBACK_STATE_CONNECTING;
        break;
    case AUDIO_ENGINE_STATE_BUFFERING:
        playback_state = APPLICATION_PLAYBACK_STATE_BUFFERING;
        break;
    case AUDIO_ENGINE_STATE_PLAYING:
        playback_state = APPLICATION_PLAYBACK_STATE_PLAYING;
        break;
    case AUDIO_ENGINE_STATE_STOPPING:
        playback_state = APPLICATION_PLAYBACK_STATE_STOPPING;
        break;
    case AUDIO_ENGINE_STATE_ERROR:
        playback_state = APPLICATION_PLAYBACK_STATE_ERROR;
        break;
    case AUDIO_ENGINE_STATE_IDLE:
    default:
        playback_state = APPLICATION_PLAYBACK_STATE_STANDBY;
        break;
    }
    if (state == AUDIO_ENGINE_STATE_ERROR) {
        ESP_LOGE(
            TAG,
            "audio session failed: request=%" PRIu64
            " generation=%" PRIu32 " error=%s(0x%08" PRIx32 ")",
            request_id,
            session_generation,
            esp_err_to_name(error),
            (uint32_t)error);
    }

    const application_event_t event = {
        .type = APPLICATION_EVENT_AUDIO_STATE_CHANGED,
        .origin = APPLICATION_EVENT_ORIGIN_UNKNOWN,
        .payload = {
            .audio = {
                .state = playback_state,
                .error = error,
                .format_valid =
                    snapshot != NULL && snapshot->format_valid,
                .codec =
                    snapshot != NULL && snapshot->format_valid &&
                            snapshot->format.codec ==
                                AUDIO_DECODER_CODEC_AAC
                        ? APPLICATION_AUDIO_CODEC_AAC
                        : APPLICATION_AUDIO_CODEC_UNKNOWN,
                .sample_rate_hz =
                    snapshot != NULL && snapshot->format_valid
                        ? snapshot->format.sample_rate_hz
                        : 0U,
                .channels =
                    snapshot != NULL && snapshot->format_valid
                        ? snapshot->format.channels
                        : 0U,
                .bits_per_sample =
                    snapshot != NULL && snapshot->format_valid
                        ? snapshot->format.bits_per_sample
                        : 0U,
                .bitrate_bps =
                    snapshot != NULL && snapshot->format_valid
                        ? snapshot->format.bitrate_bps
                        : 0U,
                .request_id = request_id,
                .session_generation = session_generation,
            },
        },
        .timestamp_us = esp_timer_get_time(),
    };
    (void)application_controller_publish(firmware->application, &event);
}
#endif

static void bmp280_snapshot_sink(
    const bmp280_snapshot_t *snapshot,
    void *context)
{
    firmware_context_t *firmware = (firmware_context_t *)context;
    if (firmware == NULL ||
        firmware->application == NULL ||
        snapshot == NULL) {
        return;
    }

    const application_environmental_state_t environmental = {
        .initialized = snapshot->initialized,
        .valid = snapshot->valid,
        .ever_valid = snapshot->ever_valid,
        .humidity_available = false,
        .temperature_c = snapshot->temperature_c,
        .pressure_hpa = snapshot->pressure_hpa,
        .timestamp_us = snapshot->timestamp_us,
        .last_error = (int32_t)snapshot->last_error,
    };
    (void)application_controller_publish_environmental(
        firmware->application,
        &environmental);
}

static esp_err_t ui_command_sink(ui_command_t command, void *context)
{
    firmware_context_t *firmware = (firmware_context_t *)context;
    if (firmware == NULL || firmware->application == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    application_event_type_t event_type;
    switch (command) {
    case UI_COMMAND_AUDIO_TEST_TOGGLE:
        event_type = APPLICATION_EVENT_AUDIO_TEST_TOGGLE;
        break;
    case UI_COMMAND_AUDIO_PLAY:
        event_type = APPLICATION_EVENT_AUDIO_PLAY;
        break;
    case UI_COMMAND_AUDIO_STOP:
        event_type = APPLICATION_EVENT_AUDIO_STOP;
        break;
    case UI_COMMAND_NONE:
    default:
        return ESP_ERR_NOT_SUPPORTED;
    }

    const application_event_t event = {
        .type = event_type,
        .origin = APPLICATION_EVENT_ORIGIN_UI,
        .payload = {
            .command = {
                .station_id = 0x0000000000000001ULL,
                .temporary = false,
            },
        },
        .timestamp_us = esp_timer_get_time(),
    };
    return application_controller_publish(firmware->application, &event);
}

static esp_err_t application_system_sink(
    const application_event_t *event,
    void *context)
{
    firmware_context_t *firmware = (firmware_context_t *)context;
    if (firmware == NULL || firmware->standby == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    if (event != NULL &&
        event->type == APPLICATION_EVENT_INPUT_BUTTON_LONG_PRESS &&
        main_ui_is_discovery_active()) {
        return ESP_OK;
    }
    return standby_controller_handle_input(firmware->standby, event);
}

static void ui_lifecycle_sink(
    main_ui_lifecycle_event_t event,
    void *context)
{
    firmware_context_t *firmware = (firmware_context_t *)context;
    if (firmware == NULL || firmware->standby == NULL) {
        return;
    }
    if (event == MAIN_UI_LIFECYCLE_ANIMATION_DONE) {
        (void)standby_controller_notify_ui_event(
            firmware->standby,
            STANDBY_UI_EVENT_ANIMATION_DONE);
    } else if (event == MAIN_UI_LIFECYCLE_PRESENTATION_STARTED) {
        (void)standby_controller_notify_ui_event(
            firmware->standby,
            STANDBY_UI_EVENT_PRESENTATION_STARTED);
    } else if (event == MAIN_UI_LIFECYCLE_STANDBY_PRESENTED) {
        (void)standby_controller_notify_ui_event(
            firmware->standby,
            STANDBY_UI_EVENT_STANDBY_PRESENTED);
    }
}

static esp_err_t standby_ui_request(
    standby_ui_request_t request,
    void *context)
{
    firmware_context_t *firmware = (firmware_context_t *)context;
    if (firmware == NULL || !firmware->ui_ready) {
        return ESP_ERR_INVALID_STATE;
    }

    main_ui_mode_t mode;
    switch (request) {
    case STANDBY_UI_REQUEST_SHUTDOWN_ANIMATION:
        mode = MAIN_UI_MODE_SHUTDOWN_ANIMATION;
        break;
    case STANDBY_UI_REQUEST_STANDBY:
        mode = MAIN_UI_MODE_STANDBY;
        break;
    case STANDBY_UI_REQUEST_ERROR:
        mode = MAIN_UI_MODE_SHUTDOWN_ERROR;
        break;
    default:
        return ESP_ERR_INVALID_ARG;
    }
    return main_ui_request_mode(mode);
}

static esp_err_t standby_prepare_ui(void *context)
{
    firmware_context_t *firmware = (firmware_context_t *)context;
    if (firmware == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (firmware->ui_ready) {
        return ESP_OK;
    }

    const esp_err_t cancel_err = boot_splash_cancel(&firmware->splash);
    if (cancel_err == ESP_ERR_INVALID_STATE) {
        const int64_t deadline =
            esp_timer_get_time() + 2LL * 1000LL * 1000LL;
        while (!firmware->ui_ready &&
               esp_timer_get_time() < deadline) {
            vTaskDelay(pdMS_TO_TICKS(10));
        }
        return firmware->ui_ready ? ESP_OK : ESP_ERR_TIMEOUT;
    }
    if (cancel_err != ESP_OK) {
        return cancel_err;
    }
    return transition_to_main_ui(firmware);
}

#if !CONFIG_YZ_AUDIO_I2S_DIAGNOSTIC
static esp_err_t wait_audio_quiescent(
    firmware_context_t *firmware,
    uint32_t timeout_ms,
    bool *retry_allowed)
{
    const int64_t deadline =
        esp_timer_get_time() + (int64_t)timeout_ms * 1000LL;
    audio_engine_snapshot_t snapshot;
    while (esp_timer_get_time() < deadline) {
        if (firmware->audio_engine == NULL) {
            return ESP_OK;
        }
        const esp_err_t err = audio_engine_get_snapshot(
            firmware->audio_engine,
            &snapshot);
        if (err == ESP_OK) {
            if (!snapshot.session_active &&
                (snapshot.state == AUDIO_ENGINE_STATE_IDLE ||
                 snapshot.state == AUDIO_ENGINE_STATE_ERROR)) {
                return ESP_OK;
            }
            if (retry_allowed != NULL &&
                snapshot.state == AUDIO_ENGINE_STATE_ERROR) {
                *retry_allowed = true;
            }
        }
        vTaskDelay(pdMS_TO_TICKS(50));
    }
    return ESP_ERR_TIMEOUT;
}

static esp_err_t standby_audio_shutdown(void *context)
{
    firmware_context_t *firmware = (firmware_context_t *)context;
    if (firmware == NULL || firmware->audio_engine == NULL) {
        return ESP_OK;
    }

    const uint32_t timeout_ms =
        firmware->audio_shutdown_timeout_ms > 0U
            ? firmware->audio_shutdown_timeout_ms
            : 11000U;
    ESP_LOGI(TAG, "audio shutdown attempt 1");
    esp_err_t err = audio_engine_stop(firmware->audio_engine);
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        ESP_LOGW(TAG, "audio stop request failed: %s", esp_err_to_name(err));
    }

    bool retry_allowed = false;
    err = wait_audio_quiescent(
        firmware,
        timeout_ms,
        &retry_allowed);
    if (err != ESP_OK && retry_allowed) {
        ESP_LOGW(TAG, "audio cleanup reached ERROR; retrying stop once");
        err = audio_engine_stop(firmware->audio_engine);
        if (err == ESP_OK || err == ESP_ERR_INVALID_STATE) {
            retry_allowed = false;
            err = wait_audio_quiescent(
                firmware,
                timeout_ms,
                &retry_allowed);
        }
    }
    if (err != ESP_OK) {
        ESP_LOGE(
            TAG,
            "audio cleanup did not become quiescent: %s",
            esp_err_to_name(err));
        return err;
    }

    ESP_LOGI(TAG, "audio engine destroy barrier");
    err = audio_engine_destroy(firmware->audio_engine);
    if (err != ESP_OK) {
        ESP_LOGE(
            TAG,
            "audio engine destroy failed; preserving handle: %s",
            esp_err_to_name(err));
        return err;
    }
    firmware->audio_engine = NULL;
    ESP_LOGI(TAG, "audio resources released for standby");
    return ESP_OK;
}
#else
static esp_err_t standby_audio_shutdown(void *context)
{
    (void)context;
    return ESP_ERR_NOT_SUPPORTED;
}
#endif

static esp_err_t initialize_default_nvs(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES ||
        err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_LOGW(TAG, "default NVS requires erase: %s", esp_err_to_name(err));
        err = nvs_flash_erase();
        if (err != ESP_OK) {
            return err;
        }
        err = nvs_flash_init();
    }
    return err;
}

#if !CONFIG_YZ_AUDIO_I2S_DIAGNOSTIC
static void wifi_event_sink(
    const wifi_service_event_t *event,
    void *context)
{
    if (event == NULL) {
        return;
    }
    firmware_context_t *firmware = (firmware_context_t *)context;
    if (firmware != NULL && firmware->time != NULL) {
        if (event->status.ipv4_ready) {
            (void)time_service_notify_network_event(
                firmware->time,
                TIME_SERVICE_NETWORK_EVENT_IPV4_ACQUIRED);
        } else if (event->type == WIFI_SERVICE_EVENT_IP_LOST ||
                   event->type == WIFI_SERVICE_EVENT_DISCONNECTED) {
            (void)time_service_notify_network_event(
                firmware->time,
                TIME_SERVICE_NETWORK_EVENT_IPV4_LOST);
        }
    }
    ESP_LOGI(
        "wifi_service",
        "event=%d state=%d profile=%lu disconnect=%d driver_reason=%u "
        "link=%d ipv4=%d ipv4_ready=%s error=%s",
        (int)event->type,
        (int)event->current_state,
        (unsigned long)event->profile_id,
        (int)event->disconnect_reason,
        (unsigned)event->driver_reason,
        (int)event->status.station_link,
        (int)event->status.station_ipv4,
         event->status.ipv4_ready ? "true" : "false",
         esp_err_to_name(event->error));
}
#endif

static void cleanup_wifi_service(firmware_context_t *firmware)
{
    if (firmware->wifi == NULL) {
        return;
    }

    esp_err_t err = wifi_service_stop(firmware->wifi);
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        ESP_LOGW(TAG, "Wi-Fi stop cleanup failed: %s", esp_err_to_name(err));
        return;
    }
    err = wifi_service_deinitialize(firmware->wifi);
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        ESP_LOGW(
            TAG,
            "Wi-Fi deinitialize cleanup failed: %s",
            esp_err_to_name(err));
        return;
    }
    err = wifi_service_destroy(firmware->wifi);
    if (err == ESP_OK) {
        firmware->wifi = NULL;
    } else {
        ESP_LOGW(TAG, "Wi-Fi destroy cleanup failed: %s", esp_err_to_name(err));
    }
}

static esp_err_t start_radio_browser(firmware_context_t *firmware)
{
    radio_browser_config_t config;
    radio_browser_config_default(&config);
    esp_err_t err = radio_browser_create(
        &firmware->radio_browser,
        &config);
    if (err != ESP_OK) {
        ESP_LOGW(
            TAG,
            "Radio Browser adapter unavailable; local catalog remains usable: %s",
            esp_err_to_name(err));
        return ESP_OK;
    }
    err = radio_browser_initialize(firmware->radio_browser);
    if (err != ESP_OK) {
        ESP_LOGW(
            TAG,
            "Radio Browser adapter initialization failed: %s",
            esp_err_to_name(err));
        (void)radio_browser_destroy(firmware->radio_browser);
        firmware->radio_browser = NULL;
    }
    return ESP_OK;
}

static esp_err_t start_station_storage(firmware_context_t *firmware)
{
    esp_err_t err = station_manager_create(&firmware->station_manager);
    if (err != ESP_OK) {
        return err;
    }
    err = station_manager_initialize(firmware->station_manager);
    if (err != ESP_OK) {
        (void)station_manager_destroy(firmware->station_manager);
        firmware->station_manager = NULL;
        return err;
    }

    err = station_storage_create(&firmware->station_storage);
    if (err != ESP_OK) {
        ESP_LOGW(
            TAG,
            "StationStorage creation failed; factory catalog remains in RAM: %s",
            esp_err_to_name(err));
        return ESP_OK;
    }

    err = station_storage_initialize(firmware->station_storage);
    if (err != ESP_OK) {
        ESP_LOGW(
            TAG,
            "StationStorage unavailable; factory catalog remains in RAM: %s",
            esp_err_to_name(err));
        return ESP_OK;
    }

    station_manager_snapshot_t *snapshot = calloc(
        1U,
        sizeof(*snapshot));
    if (snapshot == NULL) {
        ESP_LOGW(TAG, "StationStorage snapshot allocation failed");
        return ESP_OK;
    }

    station_storage_status_t status;
    err = station_storage_load(
        firmware->station_storage,
        snapshot,
        &status);
    if (err == ESP_OK) {
        err = station_manager_replace_snapshot(
            firmware->station_manager,
            snapshot);
        if (err != ESP_OK) {
            ESP_LOGW(
                TAG,
                "Stored station snapshot rejected; factory catalog remains "
                "in RAM: %s",
                esp_err_to_name(err));
        } else {
            ESP_LOGI(
                TAG,
                "StationStorage snapshot loaded: generation=%" PRIu64
                " slot=%u favorites=%u",
                status.generation,
                (unsigned)status.active_slot,
                (unsigned)snapshot->favorite_count);
        }
    } else if (err == ESP_ERR_NOT_FOUND) {
        err = station_manager_export_snapshot(
            firmware->station_manager,
            snapshot);
        if (err == ESP_OK) {
            err = station_storage_save(
                firmware->station_storage,
                snapshot);
        }
        if (err != ESP_OK) {
            ESP_LOGW(
                TAG,
                "Factory catalog could not be persisted; keeping RAM copy: %s",
                esp_err_to_name(err));
        } else {
            ESP_LOGI(TAG, "Factory station catalog persisted");
        }
    } else {
        ESP_LOGW(
            TAG,
            "StationStorage recovery required; factory catalog remains in RAM: "
            "%s",
            esp_err_to_name(err));
    }
    free(snapshot);
    return ESP_OK;
}

#if CONFIG_WIFI_SERVICE_RUN_LIFECYCLE_SELF_TEST && \
    !CONFIG_YZ_AUDIO_I2S_DIAGNOSTIC
static esp_err_t run_wifi_service_lifecycle_self_test(void)
{
    wifi_service_config_t config;
    wifi_service_config_default(&config);
    wifi_service_t *service = NULL;

    esp_err_t err = wifi_service_create(&service, &config);
    if (err != ESP_OK) {
        return err;
    }
    err = wifi_service_destroy(service);
    if (err != ESP_OK) {
        return err;
    }

    service = NULL;
    err = wifi_service_create(&service, &config);
    if (err != ESP_OK) {
        return err;
    }
    err = wifi_service_initialize(service);
    if (err != ESP_OK) {
        (void)wifi_service_destroy(service);
        return err;
    }
    err = wifi_service_initialize(service);
    if (err != ESP_ERR_INVALID_STATE) {
        (void)wifi_service_deinitialize(service);
        (void)wifi_service_destroy(service);
        return ESP_FAIL;
    }
    err = wifi_service_start(service);
    if (err != ESP_OK) {
        (void)wifi_service_deinitialize(service);
        (void)wifi_service_destroy(service);
        return err;
    }
    err = wifi_service_start(service);
    if (err != ESP_ERR_INVALID_STATE) {
        (void)wifi_service_stop(service);
        (void)wifi_service_deinitialize(service);
        (void)wifi_service_destroy(service);
        return ESP_FAIL;
    }
    err = wifi_service_stop(service);
    if (err != ESP_OK) {
        return err;
    }
    err = wifi_service_stop(service);
    if (err != ESP_OK) {
        (void)wifi_service_deinitialize(service);
        (void)wifi_service_destroy(service);
        return err;
    }
    err = wifi_service_start(service);
    if (err != ESP_OK) {
        (void)wifi_service_deinitialize(service);
        (void)wifi_service_destroy(service);
        return err;
    }
    err = wifi_service_stop(service);
    if (err != ESP_OK) {
        return err;
    }
    err = wifi_service_deinitialize(service);
    if (err != ESP_OK) {
        (void)wifi_service_destroy(service);
        return err;
    }
    err = wifi_service_destroy(service);
    ESP_LOGI(TAG, "WiFiService lifecycle self-test: %s", esp_err_to_name(err));
    return err;
}
#endif

#if CONFIG_WIFI_SERVICE_RUN_DISCONNECT_SELF_TEST && \
    !CONFIG_YZ_AUDIO_I2S_DIAGNOSTIC
static esp_err_t run_wifi_service_disconnect_self_test(void)
{
    wifi_service_config_t config;
    wifi_service_config_default(&config);
    config.event_sink = wifi_event_sink;
    wifi_service_t *service = NULL;
    bool initialized = false;
    bool started = false;
    esp_err_t result = wifi_service_create(&service, &config);
    if (result != ESP_OK) {
        return result;
    }

    result = wifi_service_initialize(service);
    if (result != ESP_OK) {
        goto cleanup;
    }
    initialized = true;
    result = wifi_service_start(service);
    if (result != ESP_OK) {
        goto cleanup;
    }
    started = true;
    result = wifi_service_connect(service);
    if (result != ESP_OK) {
        goto cleanup;
    }

    vTaskDelay(pdMS_TO_TICKS(3000U));
    result = wifi_service_disconnect(service);
    if (result != ESP_OK) {
        goto cleanup;
    }

    const TickType_t deadline =
        xTaskGetTickCount() + pdMS_TO_TICKS(5000U);
    bool requested_disconnect_observed = false;
    while ((int32_t)(xTaskGetTickCount() - deadline) < 0) {
        wifi_service_status_t status;
        result = wifi_service_get_status(service, &status);
        if (result != ESP_OK) {
            goto cleanup;
        }
        if (status.state == WIFI_SERVICE_STATE_DISCONNECTED &&
            status.last_disconnect_reason ==
                WIFI_SERVICE_DISCONNECT_REASON_REQUESTED &&
            status.station_link == WIFI_SERVICE_LINK_DOWN &&
            status.station_ipv4 == WIFI_SERVICE_IPV4_LOST) {
            requested_disconnect_observed = true;
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(50U));
    }
    result = requested_disconnect_observed ? ESP_OK : ESP_ERR_TIMEOUT;

cleanup:
    if (started) {
        const esp_err_t stop_result = wifi_service_stop(service);
        if (result == ESP_OK && stop_result != ESP_OK) {
            result = stop_result;
        }
    }
    if (initialized) {
        const esp_err_t deinitialize_result =
            wifi_service_deinitialize(service);
        if (result == ESP_OK && deinitialize_result != ESP_OK) {
            result = deinitialize_result;
        }
    }
    if (service != NULL) {
        const esp_err_t destroy_result = wifi_service_destroy(service);
        if (result == ESP_OK && destroy_result != ESP_OK) {
            result = destroy_result;
        }
    }
    ESP_LOGI(
        TAG,
        "WiFiService disconnect self-test: %s",
        esp_err_to_name(result));
    return result;
}
#endif

static ui_wifi_state_t ui_wifi_state_from_service(
    wifi_service_state_t state)
{
    switch (state) {
    case WIFI_SERVICE_STATE_NO_CONFIGURATION:
        return UI_WIFI_STATE_NO_CONFIGURATION;
    case WIFI_SERVICE_STATE_SCANNING:
        return UI_WIFI_STATE_SCANNING;
    case WIFI_SERVICE_STATE_CONNECTING:
        return UI_WIFI_STATE_CONNECTING;
    case WIFI_SERVICE_STATE_CONNECTED:
        return UI_WIFI_STATE_CONNECTED;
    case WIFI_SERVICE_STATE_AUTHENTICATION_FAILED:
        return UI_WIFI_STATE_AUTHENTICATION_FAILED;
    case WIFI_SERVICE_STATE_AP_UNAVAILABLE:
        return UI_WIFI_STATE_AP_UNAVAILABLE;
    case WIFI_SERVICE_STATE_DISCONNECTED:
        return UI_WIFI_STATE_DISCONNECTED;
    case WIFI_SERVICE_STATE_RECONNECTING:
        return UI_WIFI_STATE_RECONNECTING;
    case WIFI_SERVICE_STATE_ERROR:
        return UI_WIFI_STATE_ERROR;
    case WIFI_SERVICE_STATE_UNINITIALIZED:
    case WIFI_SERVICE_STATE_SOFTAP_ACTIVE:
    case WIFI_SERVICE_STATE_STOPPED:
    case WIFI_SERVICE_STATE_INITIALIZING:
    default:
        return UI_WIFI_STATE_UNAVAILABLE;
    }
}

static esp_err_t ui_diagnostic_provider(
    ui_diagnostic_state_t *ui_state,
    void *context)
{
    firmware_context_t *firmware = (firmware_context_t *)context;
    application_state_t application_state;

    if (ui_state == NULL || firmware == NULL ||
        firmware->application == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    esp_err_t err = application_controller_get_state(
        firmware->application,
        &application_state);
    if (err != ESP_OK) {
        return err;
    }

    ui_state->rotate_cw_count = application_state.rotate_cw_count;
    ui_state->rotate_ccw_count = application_state.rotate_ccw_count;
    ui_state->button_press_count = application_state.button_press_count;
    ui_state->button_release_count = application_state.button_release_count;
    ui_state->button_click_count = application_state.button_click_count;
    ui_state->button_long_press_count =
        application_state.button_long_press_count;
    ui_state->central_queue_overflow_count =
        application_state.central_queue_overflow_count;
    ui_state->navigation_gesture_count =
        application_state.navigation_gesture_count;
    ui_state->navigation_gesture_direction =
        application_state.navigation_gesture_direction;
    ui_state->button_pressed = application_state.button_pressed;
    ui_state->environmental.initialized =
        application_state.environmental.initialized;
    ui_state->environmental.valid =
        application_state.environmental.valid;
    ui_state->environmental.ever_valid =
        application_state.environmental.ever_valid;
    ui_state->environmental.humidity_available =
        application_state.environmental.humidity_available;
    ui_state->environmental.temperature_c =
        application_state.environmental.temperature_c;
    ui_state->environmental.pressure_hpa =
        application_state.environmental.pressure_hpa;
    ui_state->environmental.timestamp_us =
        application_state.environmental.timestamp_us;
    ui_state->environmental.last_error =
        application_state.environmental.last_error;
    memset(&ui_state->wifi, 0, sizeof(ui_state->wifi));
    ui_state->wifi.state = UI_WIFI_STATE_UNAVAILABLE;
    memset(&ui_state->audio, 0, sizeof(ui_state->audio));
    ui_state->audio.state = UI_AUDIO_STATE_UNAVAILABLE;

    if (firmware->wifi != NULL) {
        wifi_service_status_t wifi_status;
        err = wifi_service_get_status(firmware->wifi, &wifi_status);
        if (err == ESP_OK) {
            ui_state->wifi.state =
                ui_wifi_state_from_service(wifi_status.state);
            ui_state->wifi.ssid_valid = wifi_status.network.ssid_valid;
            ui_state->wifi.ssid_len = wifi_status.network.ssid_len;
            if (ui_state->wifi.ssid_len > UI_WIFI_SSID_MAX_LEN) {
                ui_state->wifi.ssid_len = UI_WIFI_SSID_MAX_LEN;
            }
            if (ui_state->wifi.ssid_valid) {
                memcpy(
                    ui_state->wifi.ssid,
                    wifi_status.network.ssid,
                    ui_state->wifi.ssid_len);
            }
            ui_state->wifi.rssi_valid = wifi_status.network.rssi_valid;
            ui_state->wifi.rssi = wifi_status.network.rssi;
            ui_state->wifi.ipv4_valid = wifi_status.network.ipv4.valid;
            if (ui_state->wifi.ipv4_valid) {
                memcpy(
                    ui_state->wifi.ipv4,
                    wifi_status.network.ipv4.address,
                    sizeof(ui_state->wifi.ipv4));
            }
            ui_state->wifi.ipv4_ready = wifi_status.ipv4_ready;
            ui_state->wifi.last_driver_reason =
                wifi_status.last_driver_disconnect_reason;
        }
    }

#if CONFIG_YZ_AUDIO_I2S_DIAGNOSTIC
    ui_state->audio.available = firmware->audio_output != NULL;
    ui_state->audio.diagnostic_mode = true;
    if (firmware->audio_output != NULL) {
        audio_output_i2s_snapshot_t audio_snapshot;
        err = audio_output_i2s_get_snapshot(
            firmware->audio_output,
            &audio_snapshot);
        if (err == ESP_OK) {
            switch (audio_snapshot.state) {
            case AUDIO_OUTPUT_I2S_STATE_INITIALIZING:
                ui_state->audio.state = UI_AUDIO_STATE_INITIALIZING;
                break;
            case AUDIO_OUTPUT_I2S_STATE_READY:
                ui_state->audio.state = UI_AUDIO_STATE_READY;
                break;
            case AUDIO_OUTPUT_I2S_STATE_RUNNING:
                ui_state->audio.state = UI_AUDIO_STATE_RUNNING;
                break;
            case AUDIO_OUTPUT_I2S_STATE_ERROR:
                ui_state->audio.state = UI_AUDIO_STATE_ERROR;
                break;
            case AUDIO_OUTPUT_I2S_STATE_STOPPED:
                ui_state->audio.state = UI_AUDIO_STATE_STOPPED;
                break;
            case AUDIO_OUTPUT_I2S_STATE_UNINITIALIZED:
            default:
                ui_state->audio.state = UI_AUDIO_STATE_ERROR;
                break;
            }
            switch (audio_snapshot.pattern) {
            case AUDIO_OUTPUT_I2S_PATTERN_LEFT_ONLY:
                ui_state->audio.pattern = UI_AUDIO_PATTERN_LEFT_ONLY;
                break;
            case AUDIO_OUTPUT_I2S_PATTERN_RIGHT_ONLY:
                ui_state->audio.pattern = UI_AUDIO_PATTERN_RIGHT_ONLY;
                break;
            case AUDIO_OUTPUT_I2S_PATTERN_STEREO:
                ui_state->audio.pattern = UI_AUDIO_PATTERN_STEREO;
                break;
            case AUDIO_OUTPUT_I2S_PATTERN_SILENCE:
            default:
                ui_state->audio.pattern = UI_AUDIO_PATTERN_SILENCE;
                break;
            }
            ui_state->audio.left_active = audio_snapshot.left_active;
            ui_state->audio.right_active = audio_snapshot.right_active;
            ui_state->audio.sample_rate_hz = audio_snapshot.sample_rate_hz;
            ui_state->audio.tone_frequency_hz =
                audio_snapshot.tone_frequency_hz;
            ui_state->audio.data_bit_width =
                audio_snapshot.data_bit_width;
            ui_state->audio.slot_bit_width =
                audio_snapshot.slot_bit_width;
            ui_state->audio.dma_desc_num = audio_snapshot.dma_desc_num;
            ui_state->audio.dma_frame_num = audio_snapshot.dma_frame_num;
            ui_state->audio.stage_duration_ms =
                audio_snapshot.stage_duration_ms;
            ui_state->audio.runtime_ms = audio_snapshot.runtime_ms;
            ui_state->audio.cycle_count = audio_snapshot.cycle_count;
            ui_state->audio.frames_sent = audio_snapshot.frames_sent;
            ui_state->audio.write_calls = audio_snapshot.write_calls;
            ui_state->audio.write_failures =
                audio_snapshot.write_failures;
            ui_state->audio.write_timeouts =
                audio_snapshot.write_timeouts;
            ui_state->audio.last_error = audio_snapshot.last_error;
        }
    }
#else
    ui_state->audio.available = firmware->audio_engine != NULL;
    ui_state->audio.diagnostic_mode = false;
    ui_state->audio.format_valid = application_state.audio_format_valid;
    ui_state->audio.codec =
        application_state.audio_codec == APPLICATION_AUDIO_CODEC_AAC
            ? UI_AUDIO_CODEC_AAC
            : UI_AUDIO_CODEC_UNKNOWN;
    ui_state->audio.audio_sample_rate_hz =
        application_state.audio_sample_rate_hz;
    ui_state->audio.audio_channels = application_state.audio_channels;
    ui_state->audio.audio_bits_per_sample =
        application_state.audio_bits_per_sample;
    ui_state->audio.audio_bitrate_bps =
        application_state.audio_bitrate_bps;
    ui_state->audio.metadata_valid =
        application_state.audio_metadata_valid;
    ui_state->audio.metadata_truncated =
        application_state.audio_metadata_truncated;
    ui_state->audio.metadata_bytes =
        application_state.audio_metadata_bytes;
    if (ui_state->audio.metadata_bytes > UI_AUDIO_METADATA_MAX_LEN) {
        ui_state->audio.metadata_bytes = UI_AUDIO_METADATA_MAX_LEN;
    }
    if (ui_state->audio.metadata_valid) {
        memcpy(
            ui_state->audio.metadata,
            application_state.audio_metadata,
            ui_state->audio.metadata_bytes);
        ui_state->audio.metadata[ui_state->audio.metadata_bytes] = '\0';
    }
    if (application_state.playback_station_valid) {
        snprintf(
            ui_state->audio.station_name,
            sizeof(ui_state->audio.station_name),
            "%s",
            application_state.playback_station.name);
    }
    switch (application_state.playback_state) {
    case APPLICATION_PLAYBACK_STATE_CONNECTING:
        ui_state->audio.state = UI_AUDIO_STATE_CONNECTING;
        break;
    case APPLICATION_PLAYBACK_STATE_BUFFERING:
        ui_state->audio.state = UI_AUDIO_STATE_BUFFERING;
        break;
    case APPLICATION_PLAYBACK_STATE_PLAYING:
        ui_state->audio.state = UI_AUDIO_STATE_RUNNING;
        break;
    case APPLICATION_PLAYBACK_STATE_STOPPING:
        ui_state->audio.state = UI_AUDIO_STATE_STOPPING;
        break;
    case APPLICATION_PLAYBACK_STATE_ERROR:
        ui_state->audio.state = UI_AUDIO_STATE_ERROR;
        break;
    case APPLICATION_PLAYBACK_STATE_STANDBY:
    default:
        ui_state->audio.state = UI_AUDIO_STATE_STANDBY;
        break;
    }
    ui_state->audio.last_error = application_state.playback_error;
#endif

    switch (application_state.last_event) {
    case APPLICATION_EVENT_INPUT_ROTATE_CW:
        ui_state->last_event = UI_LAST_INPUT_EVENT_ROTATE_CW;
        break;
    case APPLICATION_EVENT_INPUT_ROTATE_CCW:
        ui_state->last_event = UI_LAST_INPUT_EVENT_ROTATE_CCW;
        break;
    case APPLICATION_EVENT_INPUT_BUTTON_PRESSED:
        ui_state->last_event = UI_LAST_INPUT_EVENT_BUTTON_PRESSED;
        break;
    case APPLICATION_EVENT_INPUT_BUTTON_RELEASED:
        ui_state->last_event = UI_LAST_INPUT_EVENT_BUTTON_RELEASED;
        break;
    case APPLICATION_EVENT_INPUT_BUTTON_CLICK:
        ui_state->last_event = UI_LAST_INPUT_EVENT_BUTTON_CLICK;
        break;
    case APPLICATION_EVENT_INPUT_BUTTON_LONG_PRESS:
        ui_state->last_event = UI_LAST_INPUT_EVENT_BUTTON_LONG_PRESS;
        break;
    case APPLICATION_EVENT_AUDIO_TEST_TOGGLE:
        ui_state->last_event = UI_LAST_INPUT_EVENT_NONE;
        break;
    case APPLICATION_EVENT_NONE:
    default:
        ui_state->last_event = UI_LAST_INPUT_EVENT_NONE;
        break;
    }

    return ESP_OK;
}

static ui_discovery_phase_t ui_discovery_phase_from_application(
    application_discovery_phase_t phase)
{
    switch (phase) {
    case APPLICATION_DISCOVERY_LOADING:
        return UI_DISCOVERY_PHASE_LOADING;
    case APPLICATION_DISCOVERY_CANCELLING:
        return UI_DISCOVERY_PHASE_CANCELLING;
    case APPLICATION_DISCOVERY_READY:
        return UI_DISCOVERY_PHASE_READY;
    case APPLICATION_DISCOVERY_EMPTY:
        return UI_DISCOVERY_PHASE_EMPTY;
    case APPLICATION_DISCOVERY_ERROR:
    case APPLICATION_DISCOVERY_TIMEOUT:
        return UI_DISCOVERY_PHASE_ERROR;
    case APPLICATION_DISCOVERY_CANCELLED:
        return UI_DISCOVERY_PHASE_IDLE;
    case APPLICATION_DISCOVERY_IDLE:
    default:
        return UI_DISCOVERY_PHASE_IDLE;
    }
}

static void ui_discovery_copy_view(
    const application_station_view_t *source,
    ui_discovery_result_t *destination)
{
    memset(destination, 0, sizeof(*destination));
    destination->token.discovery_request_id =
        source->token.discovery_request_id;
    destination->token.page_generation = source->token.page_generation;
    destination->token.result_index = source->token.result_index;
    destination->station_id = source->station_id;
    snprintf(destination->name, sizeof(destination->name), "%s", source->name);
    snprintf(
        destination->country,
        sizeof(destination->country),
        "%s",
        source->country);
    snprintf(destination->tags, sizeof(destination->tags), "%s", source->tags);
    snprintf(destination->codec, sizeof(destination->codec), "%s", source->codec);
    destination->bitrate_bps = source->bitrate_bps;
    destination->bitrate_valid = source->bitrate_valid;
    destination->compatibility =
        source->compatibility == APPLICATION_STATION_COMPATIBILITY_COMPATIBLE
            ? UI_DISCOVERY_COMPATIBILITY_COMPATIBLE
            : source->compatibility ==
                    APPLICATION_STATION_COMPATIBILITY_INCOMPATIBLE
                  ? UI_DISCOVERY_COMPATIBILITY_INCOMPATIBLE
                  : UI_DISCOVERY_COMPATIBILITY_UNKNOWN;
}

static esp_err_t ui_discovery_provider(
    ui_discovery_state_t *ui_state,
    void *context)
{
    firmware_context_t *firmware = (firmware_context_t *)context;
    if (ui_state == NULL || firmware == NULL ||
        firmware->application == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    const uint32_t requested_window_offset = ui_state->window_offset;
    memset(ui_state, 0, sizeof(*ui_state));
    ui_state->available = firmware->radio_browser != NULL;
    if (!ui_state->available) {
        ui_state->phase = UI_DISCOVERY_PHASE_UNAVAILABLE;
        return ESP_OK;
    }

    application_discovery_state_t discovery;
    esp_err_t err = application_controller_get_discovery_state(
        firmware->application,
        &discovery);
    if (err != ESP_OK) {
        return err;
    }
    ui_state->phase = ui_discovery_phase_from_application(discovery.phase);
    ui_state->discovery_request_id = discovery.discovery_request_id;
    ui_state->page_generation = discovery.page_generation;
    ui_state->offset = discovery.offset;
    ui_state->limit = discovery.limit;
    ui_state->window_offset =
        requested_window_offset < discovery.count
            ? requested_window_offset
            : 0U;
    ui_state->count = discovery.count;
    ui_state->has_more = discovery.has_more;
    if (discovery.page_valid) {
        ui_state->visible_count =
            discovery.count - ui_state->window_offset;
        if (ui_state->visible_count > UI_DISCOVERY_VISIBLE_RESULTS) {
            ui_state->visible_count = UI_DISCOVERY_VISIBLE_RESULTS;
        }
        for (size_t index = 0U;
             index < ui_state->visible_count;
             ++index) {
            application_station_view_t view;
            err = application_controller_get_discovery_result(
                firmware->application,
                (application_station_token_t) {
                    .discovery_request_id = discovery.discovery_request_id,
                    .page_generation = discovery.page_generation,
                    .result_index = (uint16_t)(
                        ui_state->window_offset + index),
                },
                &view);
            if (err != ESP_OK) {
                ui_state->visible_count = index;
                break;
            }
            ui_discovery_copy_view(&view, &ui_state->results[index]);
        }
    }

    err = application_controller_get_favorite_count(
        firmware->application,
        &ui_state->favorite_count);
    if (err != ESP_OK) {
        return err;
    }
    ui_state->favorite_visible_count = ui_state->favorite_count;
    if (ui_state->favorite_visible_count > UI_DISCOVERY_VISIBLE_RESULTS) {
        ui_state->favorite_visible_count = UI_DISCOVERY_VISIBLE_RESULTS;
    }
    for (size_t index = 0U;
         index < ui_state->favorite_visible_count;
         ++index) {
        application_station_view_t view;
        err = application_controller_get_favorite_view(
            firmware->application,
            index,
            &view);
        if (err != ESP_OK) {
            ui_state->favorite_visible_count = index;
            break;
        }
        ui_discovery_copy_view(&view, &ui_state->favorites[index]);
    }

    application_state_t application_state;
    err = application_controller_get_state(
        firmware->application,
        &application_state);
    if (err == ESP_OK) {
        ui_state->catalog_operation_id =
            application_state.last_catalog_operation_id;
        ui_state->catalog_error =
            application_state.catalog_operation_error;
        ui_state->catalog_operation_pending =
            application_state.catalog_operation_state ==
                APPLICATION_CATALOG_OPERATION_FAVORITING ||
            application_state.catalog_operation_state ==
                APPLICATION_CATALOG_OPERATION_UNFAVORITING ||
            application_state.catalog_operation_state ==
                APPLICATION_CATALOG_OPERATION_STOPPING;
    }
    return ESP_OK;
}

static esp_err_t ui_discovery_command_sink(
    const ui_discovery_command_t *command,
    void *context)
{
    firmware_context_t *firmware = (firmware_context_t *)context;
    if (command == NULL || firmware == NULL ||
        firmware->application == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    switch (command->type) {
    case UI_DISCOVERY_COMMAND_SEARCH:
    case UI_DISCOVERY_COMMAND_NEXT_PAGE:
    case UI_DISCOVERY_COMMAND_PREVIOUS_PAGE: {
        application_discovery_query_t query = {0};
        snprintf(query.name, sizeof(query.name), "%s", command->name);
        snprintf(
            query.country_code,
            sizeof(query.country_code),
            "%s",
            command->country_code);
        snprintf(query.tag, sizeof(query.tag), "%s", command->tag);
        query.offset = command->offset;
        query.limit = command->limit;
        uint64_t request_id = 0U;
        return application_controller_request_search(
            firmware->application,
            &query,
            &request_id);
    }
    case UI_DISCOVERY_COMMAND_CANCEL: {
        application_discovery_state_t state;
        if (application_controller_get_discovery_state(
                firmware->application,
                &state) != ESP_OK ||
            state.discovery_request_id == 0U) {
            return ESP_ERR_NOT_FOUND;
        }
        return application_controller_cancel_search(
            firmware->application,
            state.discovery_request_id);
    }
    case UI_DISCOVERY_COMMAND_PLAY_RESULT:
        return application_controller_request_discovery_play(
            firmware->application,
            (application_station_token_t) {
                .discovery_request_id =
                    command->token.discovery_request_id,
                .page_generation = command->token.page_generation,
                .result_index = command->token.result_index,
            },
            APPLICATION_EVENT_ORIGIN_UI);
    case UI_DISCOVERY_COMMAND_FAVORITE_RESULT:
        return application_controller_request_discovery_favorite(
            firmware->application,
            (application_station_token_t) {
                .discovery_request_id =
                    command->token.discovery_request_id,
                .page_generation = command->token.page_generation,
                .result_index = command->token.result_index,
            },
            APPLICATION_EVENT_ORIGIN_UI);
    case UI_DISCOVERY_COMMAND_PLAY_FAVORITE:
        return application_controller_request_play(
            firmware->application,
            command->station_id,
            false,
            APPLICATION_EVENT_ORIGIN_UI);
    case UI_DISCOVERY_COMMAND_UNFAVORITE:
        return application_controller_request_unfavorite(
            firmware->application,
            command->station_id,
            APPLICATION_EVENT_ORIGIN_UI);
    case UI_DISCOVERY_COMMAND_NONE:
    default:
        return ESP_ERR_NOT_SUPPORTED;
    }
}

static esp_err_t ui_clock_provider(
    bool refresh,
    main_ui_clock_snapshot_t *ui_snapshot,
    void *context)
{
    firmware_context_t *firmware = (firmware_context_t *)context;
    if (firmware == NULL || firmware->time == NULL ||
        ui_snapshot == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    time_service_status_t status;
    esp_err_t err = time_service_get_status(
        firmware->time,
        &status);
    if (err != ESP_OK) {
        return err;
    }

    memset(ui_snapshot, 0, sizeof(*ui_snapshot));
    ui_snapshot->valid = status.has_valid_time;
    ui_snapshot->generation = status.generation;
    snprintf(
        ui_snapshot->text,
        sizeof(ui_snapshot->text),
        "--:--");
    snprintf(
        ui_snapshot->standby_text,
        sizeof(ui_snapshot->standby_text),
        "-- : --");
    snprintf(
        ui_snapshot->date_text,
        sizeof(ui_snapshot->date_text),
        "DATA INDISPONÍVEL");
    snprintf(
        ui_snapshot->year_text,
        sizeof(ui_snapshot->year_text),
        "AGUARDANDO SNTP");
    if (!refresh) {
        return ESP_OK;
    }

    time_service_clock_snapshot_t snapshot;
    err = time_service_get_clock_snapshot(
        firmware->time,
        &snapshot);
    if (err != ESP_OK) {
        return err;
    }
    ui_snapshot->valid = snapshot.valid;
    ui_snapshot->generation = snapshot.generation;
    ui_snapshot->next_minute_monotonic_us =
        snapshot.next_minute_monotonic_us;
    if (snapshot.valid) {
        snprintf(
            ui_snapshot->text,
            sizeof(ui_snapshot->text),
            "%02d:%02d",
            snapshot.local_time.tm_hour,
            snapshot.local_time.tm_min);
        snprintf(
            ui_snapshot->standby_text,
            sizeof(ui_snapshot->standby_text),
            "%02d : %02d",
            snapshot.local_time.tm_hour,
            snapshot.local_time.tm_min);
        static const char *const months[] = {
            "JANEIRO",
            "FEVEREIRO",
            "MARÇO",
            "ABRIL",
            "MAIO",
            "JUNHO",
            "JULHO",
            "AGOSTO",
            "SETEMBRO",
            "OUTUBRO",
            "NOVEMBRO",
            "DEZEMBRO",
        };
        const int month = snapshot.local_time.tm_mon;
        const char *month_name =
            month >= 0 && month < 12 ? months[month] : "MÊS INVÁLIDO";
        snprintf(
            ui_snapshot->date_text,
            sizeof(ui_snapshot->date_text),
            "%02d DE %s",
            snapshot.local_time.tm_mday,
            month_name);
        snprintf(
            ui_snapshot->year_text,
            sizeof(ui_snapshot->year_text),
            "%04d",
            snapshot.local_time.tm_year + 1900);
    }
    return ESP_OK;
}

static esp_err_t transition_to_main_ui(void *context)
{
    firmware_context_t *firmware = (firmware_context_t *)context;
    if (firmware == NULL || firmware->application == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (firmware->ui_transition_attempted || firmware->ui_ready) {
        ESP_LOGE(TAG, "main UI transition requested more than once");
        return ESP_ERR_INVALID_STATE;
    }

    firmware->ui_transition_attempted = true;
    esp_err_t err = main_ui_start_with_provider_and_command_and_clock(
        &firmware->display,
        ui_diagnostic_provider,
        firmware,
        ui_command_sink,
        firmware,
        ui_clock_provider,
        firmware);
    if (err != ESP_OK) {
        ESP_LOGE(
            TAG,
            "main UI initialization failed: %s",
            esp_err_to_name(err));
        return err;
    }

    err = main_ui_set_lifecycle_sink(ui_lifecycle_sink, firmware);
    if (err != ESP_OK) {
        ESP_LOGE(
            TAG,
            "main UI lifecycle sink initialization failed: %s",
            esp_err_to_name(err));
        return err;
    }

    err = main_ui_set_discovery_provider(
        ui_discovery_provider,
        firmware);
    if (err != ESP_OK) {
        ESP_LOGE(
            TAG,
            "main UI discovery provider initialization failed: %s",
            esp_err_to_name(err));
        return err;
    }
    err = main_ui_set_discovery_command_sink(
        ui_discovery_command_sink,
        firmware);
    if (err != ESP_OK) {
        ESP_LOGE(
            TAG,
            "main UI discovery command initialization failed: %s",
            esp_err_to_name(err));
        return err;
    }

    firmware->ui_ready = true;
    ESP_LOGI(TAG, "main UI readiness confirmed");
    return ESP_OK;
}

static esp_err_t stop_application_stack(firmware_context_t *firmware)
{
    if (firmware->standby != NULL) {
        esp_err_t err = standby_controller_destroy(firmware->standby);
        if (err != ESP_OK) {
            return err;
        }
        firmware->standby = NULL;
    }
    if (firmware->audio_engine != NULL) {
        esp_err_t err = audio_engine_destroy(firmware->audio_engine);
        if (err != ESP_OK) {
            return err;
        }
        firmware->audio_engine = NULL;
    }
    if (firmware->bmp280 != NULL) {
        esp_err_t err = bmp280_destroy(firmware->bmp280);
        if (err != ESP_OK) {
            return err;
        }
        firmware->bmp280 = NULL;
    }
    cleanup_wifi_service(firmware);
    if (firmware->time != NULL) {
        esp_err_t err = time_service_destroy(firmware->time);
        if (err != ESP_OK) {
            return err;
        }
        firmware->time = NULL;
    }
    if (firmware->input != NULL) {
        esp_err_t err = input_service_destroy(firmware->input);
        if (err != ESP_OK) {
            return err;
        }
        firmware->input = NULL;
    }
    if (firmware->encoder_initialized) {
        esp_err_t err = encoder_driver_deinit(&firmware->encoder);
        if (err != ESP_OK) {
            return err;
        }
        firmware->encoder_initialized = false;
    }
    if (firmware->audio_output != NULL) {
        esp_err_t err = audio_output_i2s_destroy(firmware->audio_output);
        if (err != ESP_OK) {
            return err;
        }
        firmware->audio_output = NULL;
    }
    if (firmware->application != NULL) {
        esp_err_t err = application_controller_destroy(firmware->application);
        if (err != ESP_OK) {
            return err;
        }
        firmware->application = NULL;
    }
    if (firmware->station_storage != NULL) {
        esp_err_t err = station_storage_destroy(firmware->station_storage);
        if (err != ESP_OK) {
            return err;
        }
        firmware->station_storage = NULL;
    }
    if (firmware->radio_browser != NULL) {
        esp_err_t err = radio_browser_destroy(firmware->radio_browser);
        if (err != ESP_OK) {
            return err;
        }
        firmware->radio_browser = NULL;
    }
    if (firmware->station_manager != NULL) {
        esp_err_t err = station_manager_destroy(firmware->station_manager);
        if (err != ESP_OK) {
            return err;
        }
        firmware->station_manager = NULL;
    }

    return ESP_OK;
}

static esp_err_t start_time_service(firmware_context_t *firmware)
{
    time_service_config_t config;
    time_service_config_default(&config);
    esp_err_t err = time_service_create(
        &firmware->time,
        &config);
    if (err != ESP_OK) {
        return err;
    }
    err = time_service_initialize(firmware->time);
    if (err != ESP_OK) {
        (void)time_service_destroy(firmware->time);
        firmware->time = NULL;
        return err;
    }
    err = time_service_start(firmware->time);
    if (err != ESP_OK) {
        (void)time_service_destroy(firmware->time);
        firmware->time = NULL;
        return err;
    }
    ESP_LOGI(
        TAG,
        "TimeService ready; waiting for IPv4/NTP synchronization");
    return ESP_OK;
}

static esp_err_t start_bmp280_service(firmware_context_t *firmware)
{
    bmp280_config_t config;
    bmp280_config_default(&config);
    config.sda_gpio = YZ_BOARD_BMP280_SDA_GPIO;
    config.scl_gpio = YZ_BOARD_BMP280_SCL_GPIO;
    config.i2c_address = BMP280_DEFAULT_I2C_ADDRESS;
    config.snapshot_sink = bmp280_snapshot_sink;
    config.snapshot_sink_context = firmware;

    esp_err_t err = bmp280_create(&firmware->bmp280, &config);
    if (err != ESP_OK) {
        return err;
    }
    err = bmp280_initialize(firmware->bmp280);
    if (err != ESP_OK) {
        (void)bmp280_destroy(firmware->bmp280);
        firmware->bmp280 = NULL;
        return err;
    }
    err = bmp280_start(firmware->bmp280);
    if (err != ESP_OK) {
        (void)bmp280_destroy(firmware->bmp280);
        firmware->bmp280 = NULL;
        return err;
    }
    ESP_LOGI(
        TAG,
        "BMP280 service started: SDA=%d SCL=%d address=0x%02X",
        config.sda_gpio,
        config.scl_gpio,
        config.i2c_address);
    return ESP_OK;
}

#if !CONFIG_YZ_AUDIO_I2S_DIAGNOSTIC
static esp_err_t start_wifi_service(firmware_context_t *firmware)
{
    wifi_service_config_t wifi_config;
    wifi_service_config_default(&wifi_config);
    const char *source_commit = firmware_version_source_commit_get();
    int hostname_length = snprintf(
        wifi_config.station_hostname,
        sizeof(wifi_config.station_hostname),
        "YZ-Internet-Radio-%.7s",
        source_commit != NULL ? source_commit : "unknown");
    if (hostname_length < 0 ||
        (size_t)hostname_length >= sizeof(wifi_config.station_hostname)) {
        return ESP_ERR_INVALID_SIZE;
    }
    wifi_config.event_sink = wifi_event_sink;
    wifi_config.event_sink_context = firmware;

    ESP_LOGI(
        TAG,
        "Wi-Fi station hostname=%s",
        wifi_config.station_hostname);
    esp_err_t err = wifi_service_create(
        &firmware->wifi,
        &wifi_config);
    if (err != ESP_OK) {
        return err;
    }
    err = wifi_service_initialize(firmware->wifi);
    if (err != ESP_OK) {
        cleanup_wifi_service(firmware);
        return err;
    }
    err = wifi_service_start(firmware->wifi);
    if (err != ESP_OK) {
        cleanup_wifi_service(firmware);
        return err;
    }
    err = wifi_service_connect(firmware->wifi);
    if (err != ESP_OK) {
        ESP_LOGW(
            TAG,
            "Wi-Fi connection request was not accepted: %s",
            esp_err_to_name(err));
    }
    return ESP_OK;
}
#endif

static esp_err_t start_application_stack(firmware_context_t *firmware)
{
    static application_controller_config_t application_config;
    application_controller_config_default(&application_config);
    application_config.station_manager = firmware->station_manager;
    application_config.station_mutation_sink =
        application_station_mutation_sink;
    application_config.station_mutation_context = firmware;
    if (firmware->radio_browser != NULL) {
        application_config.discovery_backend = (application_discovery_backend_t) {
            .search = discovery_backend_search,
            .page_get_info = discovery_backend_page_get_info,
            .page_copy_station = discovery_backend_page_copy_station,
            .page_copy_station_model =
                discovery_backend_page_copy_station_model,
            .page_release = discovery_backend_page_release,
            .cancel = discovery_backend_cancel,
            .context = firmware,
        };
    }
    application_config.command_sink = application_command_sink;
    application_config.command_sink_context = firmware;
#if !CONFIG_YZ_AUDIO_I2S_DIAGNOSTIC
    application_config.system_sink = application_system_sink;
    application_config.system_sink_context = firmware;
#endif
    ESP_RETURN_ON_ERROR(
        application_controller_create(
            &firmware->application,
            &application_config),
        TAG,
        "application controller creation failed");
    ESP_RETURN_ON_ERROR(
        application_controller_start(firmware->application),
        TAG,
        "application controller start failed");

    esp_err_t bmp280_err = start_bmp280_service(firmware);
    if (bmp280_err != ESP_OK) {
        ESP_LOGW(
            TAG,
            "BMP280 unavailable; environmental header will show placeholders: %s",
            esp_err_to_name(bmp280_err));
    }

#if !CONFIG_YZ_AUDIO_I2S_DIAGNOSTIC
    static audio_engine_config_t audio_engine_config;
    audio_engine_config_default(&audio_engine_config);
    audio_engine_config.stream_url = CONFIG_YZ_AUDIO_STREAM_URL;
    audio_engine_config.output_config.bclk_gpio =
        YZ_BOARD_AUDIO_I2S_BCLK_GPIO;
    audio_engine_config.output_config.ws_gpio =
        YZ_BOARD_AUDIO_I2S_WS_GPIO;
    audio_engine_config.output_config.dout_gpio =
        YZ_BOARD_AUDIO_I2S_DOUT_GPIO;
    ESP_RETURN_ON_ERROR(
        audio_engine_create(
            &firmware->audio_engine,
            &audio_engine_config,
            audio_engine_event_sink,
            firmware,
            audio_engine_metadata_sink,
            firmware,
            audio_engine_bitrate_sink,
            firmware),
        TAG,
        "audio engine creation failed");
    firmware->audio_shutdown_timeout_ms =
        audio_engine_config.operation_timeout_ms + 10000U;
    ESP_RETURN_ON_ERROR(
        audio_engine_initialize(firmware->audio_engine),
        TAG,
        "audio engine initialization failed");

#endif

#if CONFIG_YZ_AUDIO_I2S_DIAGNOSTIC
    static audio_output_i2s_config_t audio_config;
    audio_output_i2s_config_default(&audio_config);
    audio_config.bclk_gpio = YZ_BOARD_AUDIO_I2S_BCLK_GPIO;
    audio_config.ws_gpio = YZ_BOARD_AUDIO_I2S_WS_GPIO;
    audio_config.dout_gpio = YZ_BOARD_AUDIO_I2S_DOUT_GPIO;
    ESP_RETURN_ON_ERROR(
        audio_output_i2s_create(
            &firmware->audio_output,
            &audio_config),
        TAG,
        "I2S output creation failed");
    const esp_err_t audio_init_err =
        audio_output_i2s_initialize(firmware->audio_output);
    if (audio_init_err != ESP_OK) {
        ESP_LOGE(
            TAG,
            "I2S output initialization failed; diagnostic screen will show "
            "the error: %s",
            esp_err_to_name(audio_init_err));
    }
#endif

#if !CONFIG_YZ_AUDIO_I2S_DIAGNOSTIC
    static standby_controller_config_t standby_config;
    standby_controller_config_default(&standby_config);
    standby_config.prepare_ui = standby_prepare_ui;
    standby_config.prepare_ui_context = firmware;
    standby_config.ui_request = standby_ui_request;
    standby_config.ui_context = firmware;
    standby_config.audio_shutdown = standby_audio_shutdown;
    standby_config.audio_context = firmware;
    ESP_RETURN_ON_ERROR(
        standby_controller_create(
            &firmware->standby,
            &standby_config),
        TAG,
        "standby controller creation failed");
    ESP_RETURN_ON_ERROR(
        standby_controller_start(firmware->standby),
        TAG,
        "standby controller start failed");
#endif

    encoder_driver_config_t encoder_config;
    encoder_driver_config_default(&encoder_config);
    encoder_config.clk_gpio = YZ_BOARD_ENCODER1_CLK_GPIO;
    encoder_config.dt_gpio = YZ_BOARD_ENCODER1_DT_GPIO;
    encoder_config.sw_gpio = YZ_BOARD_ENCODER1_SW_GPIO;
    encoder_config.invert_direction = true;
    ESP_RETURN_ON_ERROR(
        encoder_driver_init(&firmware->encoder, &encoder_config),
        TAG,
        "encoder initialization failed");
    firmware->encoder_initialized = true;
    ESP_RETURN_ON_ERROR(
        encoder_driver_start(&firmware->encoder),
        TAG,
        "encoder start failed");

    input_service_config_t input_config;
    input_service_config_default(&input_config);
    ESP_RETURN_ON_ERROR(
        input_service_create(
            &firmware->input,
            &firmware->encoder,
            firmware->application,
            &input_config),
        TAG,
        "input service creation failed");
    ESP_RETURN_ON_ERROR(
        input_service_start(firmware->input),
        TAG,
        "input service start failed");

    ESP_LOGI(TAG, "application, encoder and input service ready");
    return ESP_OK;
}

void app_main(void)
{
    ESP_LOGI(TAG, "YZ INTERNET RÁDIO integrated firmware boot");
    ESP_LOGI(TAG, "ESP-IDF %s, target=%s", esp_get_idf_version(), CONFIG_IDF_TARGET);
    ESP_LOGI(
        TAG,
        "firmware version=%s mode=%s official=%s source_commit=%s build_utc=%s",
        firmware_version_get(),
        firmware_version_build_mode_get(),
        firmware_version_is_official() ? "true" : "false",
        firmware_version_source_commit_get(),
        firmware_version_build_utc_get());

    esp_err_t err = initialize_default_nvs();
    if (err != ESP_OK) {
        ESP_LOGW(
            TAG,
            "default NVS unavailable; Wi-Fi driver may not start: %s",
            esp_err_to_name(err));
    }

    err = config_manager_init();
    if (err != ESP_OK) {
        /*
         * Configuration persistence is intentionally non-fatal for the local
         * display/input foundation. The ConfigManager retains its diagnostic
         * status and does not erase the dedicated partition automatically.
         */
        ESP_LOGW(
            TAG,
            "config manager unavailable; continuing without persistence: %s",
            esp_err_to_name(err));
    } else {
        config_manager_status_t config_status;
        if (config_manager_get_status(&config_status) == ESP_OK) {
            ESP_LOGI(
                TAG,
                "ConfigManager ready: profiles=%u storage_ready=%s",
                (unsigned)config_status.wifi_profile_count,
                config_status.storage_ready ? "true" : "false");
        }
    }

    err = start_station_storage(&s_context);
    if (err != ESP_OK) {
        ESP_LOGW(
            TAG,
            "StationManager unavailable; continuing without station catalog: %s",
            esp_err_to_name(err));
    }

    err = start_radio_browser(&s_context);
    if (err != ESP_OK) {
        ESP_LOGW(
            TAG,
            "Radio Browser adapter unavailable; continuing offline: %s",
            esp_err_to_name(err));
    }

    err = start_time_service(&s_context);
    if (err != ESP_OK) {
        ESP_LOGW(
            TAG,
            "TimeService unavailable; clock will remain --:--: %s",
            esp_err_to_name(err));
    }

#if CONFIG_WIFI_SERVICE_RUN_LIFECYCLE_SELF_TEST && \
    !CONFIG_YZ_AUDIO_I2S_DIAGNOSTIC
    err = run_wifi_service_lifecycle_self_test();
    if (err != ESP_OK) {
        ESP_LOGW(
            TAG,
            "Wi-Fi lifecycle self-test failed; continuing: %s",
            esp_err_to_name(err));
    }
#endif

#if CONFIG_WIFI_SERVICE_RUN_DISCONNECT_SELF_TEST && \
    !CONFIG_YZ_AUDIO_I2S_DIAGNOSTIC
    err = run_wifi_service_disconnect_self_test();
    if (err != ESP_OK) {
        ESP_LOGW(
            TAG,
            "Wi-Fi disconnect self-test failed; continuing: %s",
            esp_err_to_name(err));
    }
#endif

#if CONFIG_YZ_AUDIO_I2S_DIAGNOSTIC
    ESP_LOGI(
        TAG,
        "I2S diagnostic mode enabled; Wi-Fi and network self-tests skipped");
#else
    err = start_wifi_service(&s_context);
    if (err != ESP_OK) {
        ESP_LOGW(
            TAG,
            "Wi-Fi service unavailable; continuing with local UI: %s",
            esp_err_to_name(err));
    }
#endif

    err = display_platform_init(&s_context.display);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "display initialization failed: %s", esp_err_to_name(err));
        return;
    }
    s_context.display_initialized = true;

    err = display_platform_set_landscape(&s_context.display);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "display landscape configuration failed: %s", esp_err_to_name(err));
        return;
    }

    err = start_application_stack(&s_context);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "application stack initialization failed: %s", esp_err_to_name(err));
        esp_err_t cleanup_err = stop_application_stack(&s_context);
        if (cleanup_err != ESP_OK) {
            ESP_LOGE(TAG, "application stack cleanup failed: %s", esp_err_to_name(cleanup_err));
        }
        return;
    }

    err = boot_splash_start(
        &s_context.splash,
        &s_context.display,
        transition_to_main_ui,
        &s_context);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "boot splash initialization failed: %s", esp_err_to_name(err));
        esp_err_t cleanup_err = stop_application_stack(&s_context);
        if (cleanup_err != ESP_OK) {
            ESP_LOGE(TAG, "application stack cleanup failed: %s", esp_err_to_name(cleanup_err));
        }
        return;
    }

    ESP_LOGI(TAG, "integrated firmware startup complete; waiting for UI readiness");
}

