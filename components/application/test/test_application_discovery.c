#include "application_controller.h"

#include <assert.h>
#include <pthread.h>
#include <sched.h>
#include <stdlib.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

/*
 * This fake deliberately models the ownership boundary: a page is created by
 * search, handed to the controller only through completion, and can be
 * released exactly once. No station_manager or RadioBrowser implementation is
 * linked into this test.
 */
struct application_discovery_page {
    application_station_view_t view;
};

typedef struct {
    pthread_mutex_t mutex;
    pthread_cond_t condition;
    bool block_search;
    bool ignore_cancel;
    bool allow_return;
    bool entered;
    bool cancelled;
    char started[8][APPLICATION_DISCOVERY_NAME_MAX_LEN + 1U];
    size_t started_count;
    size_t pages_created;
    size_t pages_released;
    size_t page_accesses;
    size_t double_releases;
    size_t cancel_count;
    uint64_t last_cancel_id;
    bool fail_page_info;
} fake_backend_t;

static void fake_init(fake_backend_t *fake)
{
    memset(fake, 0, sizeof(*fake));
    assert(pthread_mutex_init(&fake->mutex, NULL) == 0);
    assert(pthread_cond_init(&fake->condition, NULL) == 0);
}

static void fake_destroy(fake_backend_t *fake)
{
    assert(pthread_cond_destroy(&fake->condition) == 0);
    assert(pthread_mutex_destroy(&fake->mutex) == 0);
}

static esp_err_t fake_search(
    const application_discovery_query_t *query,
    uint64_t request_id,
    uint64_t deadline_us,
    application_discovery_page_t **page,
    void *context)
{
    (void)deadline_us;
    fake_backend_t *fake = context;
    assert(query != NULL);
    assert(page != NULL);
    *page = NULL;

    (void)pthread_mutex_lock(&fake->mutex);
    if (fake->started_count < 8U) {
        (void)snprintf(
            fake->started[fake->started_count++],
            sizeof(fake->started[0]),
            "%s",
            query->name);
    }
    fake->entered = true;
    fake->cancelled = false;
    (void)pthread_cond_broadcast(&fake->condition);
    while (fake->block_search &&
           !fake->allow_return &&
           (!fake->cancelled || fake->ignore_cancel)) {
        (void)pthread_cond_wait(&fake->condition, &fake->mutex);
    }
    const bool cancelled = fake->cancelled;
    const bool fail_info = fake->fail_page_info;
    fake->entered = false;
    (void)pthread_mutex_unlock(&fake->mutex);

    if (cancelled) {
        return APPLICATION_DISCOVERY_ERR_CANCELLED;
    }

    struct application_discovery_page *created =
        calloc(1U, sizeof(*created));
    assert(created != NULL);
    (void)snprintf(
        created->view.name,
        sizeof(created->view.name),
        "%s",
        query->name);
    (void)snprintf(
        created->view.country_code,
        sizeof(created->view.country_code),
        "BR");
    created->view.delivery = APPLICATION_STATION_DELIVERY_DIRECT_STREAM;
    created->view.compatibility =
        APPLICATION_STATION_COMPATIBILITY_COMPATIBLE;
    created->view.bitrate_bps = 128000U;
    created->view.bitrate_valid = true;

    (void)pthread_mutex_lock(&fake->mutex);
    ++fake->pages_created;
    if (fail_info) {
        /* page_get_info(), not search(), owns this failure injection. */
    }
    (void)pthread_mutex_unlock(&fake->mutex);
    *page = (application_discovery_page_t *)created;
    (void)request_id;
    return ESP_OK;
}

static esp_err_t fake_page_get_info(
    const application_discovery_page_t *page,
    application_discovery_page_info_t *info,
    void *context)
{
    fake_backend_t *fake = context;
    assert(page != NULL);
    assert(info != NULL);
    (void)pthread_mutex_lock(&fake->mutex);
    const bool fail = fake->fail_page_info;
    (void)pthread_mutex_unlock(&fake->mutex);
    if (fail) {
        return ESP_ERR_INVALID_RESPONSE;
    }
    *info = (application_discovery_page_info_t) {
        .count = 1U,
        .offset = 0U,
        .limit = 1U,
        .has_more = false,
    };
    return ESP_OK;
}

static esp_err_t fake_page_copy(
    const application_discovery_page_t *page,
    size_t index,
    application_station_view_t *view,
    void *context)
{
    fake_backend_t *fake = context;
    assert(page != NULL);
    assert(view != NULL);
    if (index != 0U) {
        return ESP_ERR_NOT_FOUND;
    }
    (void)pthread_mutex_lock(&fake->mutex);
    ++fake->page_accesses;
    (void)pthread_mutex_unlock(&fake->mutex);
    *view = ((const struct application_discovery_page *)page)->view;
    return ESP_OK;
}

static void fake_page_release(
    application_discovery_page_t *page,
    void *context)
{
    fake_backend_t *fake = context;
    if (page == NULL) {
        return;
    }
    (void)pthread_mutex_lock(&fake->mutex);
    if (((struct application_discovery_page *)page)->view.name[0] == '\0') {
        ++fake->double_releases;
    } else {
        ((struct application_discovery_page *)page)->view.name[0] = '\0';
        ++fake->pages_released;
    }
    (void)pthread_mutex_unlock(&fake->mutex);
    free(page);
}

static esp_err_t fake_cancel(uint64_t request_id, void *context)
{
    fake_backend_t *fake = context;
    (void)pthread_mutex_lock(&fake->mutex);
    ++fake->cancel_count;
    fake->last_cancel_id = request_id;
    fake->cancelled = true;
    if (!fake->ignore_cancel) {
        (void)pthread_cond_broadcast(&fake->condition);
    }
    (void)pthread_mutex_unlock(&fake->mutex);
    return ESP_OK;
}

static application_controller_t *create_controller(
    fake_backend_t *fake,
    uint32_t stop_timeout_ms)
{
    application_controller_config_t config;
    application_controller_config_default(&config);
    config.discovery_operation_timeout_ms = 1000U;
    config.discovery_stop_timeout_ms = stop_timeout_ms;
    config.discovery_backend = (application_discovery_backend_t) {
        .search = fake_search,
        .page_get_info = fake_page_get_info,
        .page_copy_station = fake_page_copy,
        .page_release = fake_page_release,
        .cancel = fake_cancel,
        .context = fake,
    };
    application_controller_t *controller = NULL;
    assert(application_controller_create(&controller, &config) == ESP_OK);
    assert(application_controller_start(controller) == ESP_OK);
    return controller;
}

static application_discovery_query_t query(const char *name)
{
    application_discovery_query_t result = {0};
    (void)snprintf(result.name, sizeof(result.name), "%s", name);
    result.limit = 1U;
    return result;
}

static void wait_for_backend_entered(fake_backend_t *fake)
{
    (void)pthread_mutex_lock(&fake->mutex);
    while (!fake->entered) {
        (void)pthread_cond_wait(&fake->condition, &fake->mutex);
    }
    (void)pthread_mutex_unlock(&fake->mutex);
}

static bool wait_for_started_count(fake_backend_t *fake, size_t count)
{
    for (unsigned attempt = 0U; attempt < 100000U; ++attempt) {
        (void)pthread_mutex_lock(&fake->mutex);
        const bool ready = fake->started_count >= count;
        (void)pthread_mutex_unlock(&fake->mutex);
        if (ready) {
            return true;
        }
        sched_yield();
    }
    return false;
}

static bool wait_for_phase(
    application_controller_t *controller,
    application_discovery_phase_t phase)
{
    for (unsigned attempt = 0U; attempt < 100000U; ++attempt) {
        application_discovery_state_t state;
        assert(application_controller_get_discovery_state(
                   controller,
                   &state) == ESP_OK);
        if (state.phase == phase) {
            return true;
        }
        sched_yield();
    }
    return false;
}

static void test_latest_request_wins_and_token(void)
{
    fake_backend_t fake;
    fake_init(&fake);
    application_controller_t *controller = create_controller(&fake, 500U);

    (void)pthread_mutex_lock(&fake.mutex);
    fake.block_search = true;
    (void)pthread_mutex_unlock(&fake.mutex);

    uint64_t request_a = 0U;
    uint64_t request_b = 0U;
    uint64_t request_c = 0U;
    application_discovery_query_t query_a = query("A");
    application_discovery_query_t query_b = query("B");
    application_discovery_query_t query_c = query("C");
    assert(application_controller_request_search(
               controller, &query_a,
               &request_a) == ESP_OK);
    wait_for_backend_entered(&fake);
    assert(application_controller_request_search(
               controller, &query_b,
               &request_b) == ESP_OK);
    assert(application_controller_request_search(
               controller, &query_c,
               &request_c) == ESP_OK);
    assert(application_controller_cancel_search(controller, request_b) ==
           ESP_ERR_NOT_FOUND);
    assert(request_a < request_b && request_b < request_c);
    assert(wait_for_started_count(&fake, 2U));

    (void)pthread_mutex_lock(&fake.mutex);
    fake.block_search = false;
    (void)pthread_cond_broadcast(&fake.condition);
    (void)pthread_mutex_unlock(&fake.mutex);
    assert(wait_for_phase(controller, APPLICATION_DISCOVERY_READY));
    (void)pthread_mutex_lock(&fake.mutex);
    assert(fake.started_count == 2U);
    assert(strcmp(fake.started[0], "A") == 0);
    assert(strcmp(fake.started[1], "C") == 0);
    (void)pthread_mutex_unlock(&fake.mutex);

    application_discovery_state_t state;
    assert(application_controller_get_discovery_state(controller, &state) ==
           ESP_OK);
    const application_station_token_t token = {
        .discovery_request_id = request_c,
        .page_generation = state.page_generation,
        .result_index = 0U,
    };
    application_station_view_t view;
    assert(application_controller_get_discovery_result(
               controller, token, &view) == ESP_OK);
    assert(strcmp(view.name, "C") == 0);
    assert(application_controller_get_discovery_result(
               controller,
               (application_station_token_t) {
                   .discovery_request_id = request_a,
                   .page_generation = token.page_generation,
                   .result_index = 0U,
               },
               &view) == ESP_ERR_NOT_FOUND);

    assert(application_controller_destroy(controller) == ESP_OK);
    (void)pthread_mutex_lock(&fake.mutex);
    assert(fake.pages_created == fake.pages_released);
    assert(fake.double_releases == 0U);
    assert(fake.page_accesses == 1U);
    (void)pthread_mutex_unlock(&fake.mutex);
    fake_destroy(&fake);
}

static void test_pending_cancel_does_not_stick(void)
{
    fake_backend_t fake;
    fake_init(&fake);
    application_controller_t *controller = create_controller(&fake, 500U);
    (void)pthread_mutex_lock(&fake.mutex);
    fake.block_search = true;
    (void)pthread_mutex_unlock(&fake.mutex);

    uint64_t active = 0U;
    uint64_t pending = 0U;
    application_discovery_query_t query_a = query("A");
    application_discovery_query_t query_c = query("C");
    assert(application_controller_request_search(
               controller, &query_a,
               &active) == ESP_OK);
    wait_for_backend_entered(&fake);
    assert(application_controller_request_search(
               controller, &query_c,
               &pending) == ESP_OK);
    assert(application_controller_cancel_search(controller, pending) == ESP_OK);
    assert(wait_for_phase(controller, APPLICATION_DISCOVERY_CANCELLED));
    assert(application_controller_cancel_search(controller, active) == ESP_OK);

    (void)pthread_mutex_lock(&fake.mutex);
    fake.block_search = false;
    (void)pthread_cond_broadcast(&fake.condition);
    (void)pthread_mutex_unlock(&fake.mutex);
    assert(application_controller_destroy(controller) == ESP_OK);
    (void)pthread_mutex_lock(&fake.mutex);
    assert(fake.started_count == 1U);
    assert(fake.pages_created == fake.pages_released);
    (void)pthread_mutex_unlock(&fake.mutex);
    fake_destroy(&fake);
}

static void test_invalid_page_is_released(void)
{
    fake_backend_t fake;
    fake_init(&fake);
    application_controller_t *controller = create_controller(&fake, 500U);
    (void)pthread_mutex_lock(&fake.mutex);
    fake.fail_page_info = true;
    (void)pthread_mutex_unlock(&fake.mutex);

    uint64_t request_id = 0U;
    application_discovery_query_t invalid_query = query("invalid-page");
    assert(application_controller_request_search(
               controller, &invalid_query, &request_id) == ESP_OK);
    assert(wait_for_phase(controller, APPLICATION_DISCOVERY_ERROR));
    assert(application_controller_destroy(controller) == ESP_OK);
    (void)pthread_mutex_lock(&fake.mutex);
    assert(fake.pages_created == 1U);
    assert(fake.pages_released == 1U);
    assert(fake.double_releases == 0U);
    (void)pthread_mutex_unlock(&fake.mutex);
    fake_destroy(&fake);
}

static void test_stop_timeout_then_retry_and_destroy(void)
{
    fake_backend_t fake;
    fake_init(&fake);
    application_controller_t *controller = create_controller(&fake, 100U);
    (void)pthread_mutex_lock(&fake.mutex);
    fake.block_search = true;
    fake.ignore_cancel = true;
    (void)pthread_mutex_unlock(&fake.mutex);

    uint64_t request_id = 0U;
    application_discovery_query_t slow_query = query("slow");
    assert(application_controller_request_search(
               controller, &slow_query,
               &request_id) == ESP_OK);
    wait_for_backend_entered(&fake);
    assert(application_controller_stop(controller) == ESP_ERR_TIMEOUT);
    assert(application_controller_destroy(controller) == ESP_ERR_TIMEOUT);

    (void)pthread_mutex_lock(&fake.mutex);
    fake.allow_return = true;
    fake.ignore_cancel = false;
    (void)pthread_cond_broadcast(&fake.condition);
    (void)pthread_mutex_unlock(&fake.mutex);
    assert(application_controller_stop(controller) == ESP_OK);
    assert(application_controller_destroy(controller) == ESP_OK);
    (void)pthread_mutex_lock(&fake.mutex);
    assert(fake.pages_created == fake.pages_released);
    assert(fake.double_releases == 0U);
    (void)pthread_mutex_unlock(&fake.mutex);
    fake_destroy(&fake);
}

int main(void)
{
    test_latest_request_wins_and_token();
    test_pending_cancel_does_not_stick();
    test_invalid_page_is_released();
    test_stop_timeout_then_retry_and_destroy();
    puts("application discovery host tests: ok");
    return 0;
}
