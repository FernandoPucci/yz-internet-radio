#include "cJSON.h"
#include "station_storage/station_storage.h"
#include "station_storage_codec.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define TEST_STORAGE_ROOT "/tmp/opencode/yz-station-storage-fs"
#define TEST_STORAGE_A TEST_STORAGE_ROOT "/STA_A.JSN"
#define TEST_STORAGE_B TEST_STORAGE_ROOT "/STA_B.JSN"
#define TEST_STORAGE_A_NEW TEST_STORAGE_ROOT "/STA_A.NEW"
#define TEST_STORAGE_B_NEW TEST_STORAGE_ROOT "/STA_B.NEW"

static station_manager_snapshot_t factory_snapshot(void)
{
    station_manager_snapshot_t snapshot = {0};
    snapshot.favorite_count = 1U;
    snapshot.next_dynamic_sequence = 1U;
    snapshot.favorites[0].id = 0x0000000000000001ULL;
    snprintf(
        snapshot.favorites[0].name,
        sizeof(snapshot.favorites[0].name),
        "Rádio Boa Nova");
    snprintf(
        snapshot.favorites[0].stream_url,
        sizeof(snapshot.favorites[0].stream_url),
        "https://8592.brasilstream.com.br/stream?rand=sPYg");
    snapshot.favorites[0].source = STATION_SOURCE_FACTORY;
    snapshot.favorites[0].delivery = STATION_DELIVERY_UNKNOWN;
    snapshot.favorites[0].favorite = true;
    return snapshot;
}

static void test_round_trip_and_crc(void)
{
    station_manager_snapshot_t original = factory_snapshot();
    char *document = NULL;
    size_t length = 0U;
    assert(station_storage_encode(
               &original,
               1U,
               &document,
               &length) == ESP_OK);
    assert(document != NULL);
    assert(length > 0U);
    assert(strstr(document, "\"crc32\":\"16172F66\"") != NULL);

    station_manager_snapshot_t decoded = {0};
    uint64_t generation = 0U;
    assert(station_storage_decode(
               document,
               length,
               &decoded,
               &generation) == ESP_OK);
    assert(generation == 1U);
    assert(memcmp(&original, &decoded, sizeof(original)) == 0);
    free(document);
}

static char *reorder_and_add_unknown(
    const char *document,
    size_t length)
{
    cJSON *original = cJSON_ParseWithLength(document, length);
    assert(original != NULL);
    cJSON *reordered = cJSON_CreateObject();
    assert(reordered != NULL);

    const char *keys[] = {
        "crc32",
        "favorites",
        "next_dynamic_sequence",
        "generation",
        "schema_version",
    };
    for (size_t index = 0U; index < sizeof(keys) / sizeof(keys[0]); ++index) {
        const cJSON *item = cJSON_GetObjectItemCaseSensitive(
            original,
            keys[index]);
        assert(item != NULL);
        cJSON *copy = cJSON_Duplicate(item, true);
        assert(copy != NULL);
        assert(cJSON_AddItemToObject(reordered, keys[index], copy));
    }
    assert(cJSON_AddStringToObject(
        reordered,
        "future_field",
        "ignored"));

    char *result = cJSON_Print(reordered);
    assert(result != NULL);
    cJSON_Delete(reordered);
    cJSON_Delete(original);
    return result;
}

static void test_property_order_whitespace_and_unknown_fields(void)
{
    station_manager_snapshot_t original = factory_snapshot();
    char *document = NULL;
    size_t length = 0U;
    assert(station_storage_encode(
               &original,
               9U,
               &document,
               &length) == ESP_OK);

    char *reordered = reorder_and_add_unknown(document, length);
    station_manager_snapshot_t decoded = {0};
    uint64_t generation = 0U;
    assert(station_storage_decode(
               reordered,
               strlen(reordered),
               &decoded,
               &generation) == ESP_OK);
    assert(generation == 9U);
    assert(memcmp(&original, &decoded, sizeof(original)) == 0);

    char *with_whitespace = malloc(strlen(reordered) + 8U);
    assert(with_whitespace != NULL);
    (void)snprintf(
        with_whitespace,
        strlen(reordered) + 8U,
        "\n\t%s \n",
        reordered);
    assert(station_storage_decode(
               with_whitespace,
               strlen(with_whitespace),
               &decoded,
               &generation) == ESP_OK);

    free(with_whitespace);
    free(reordered);
    free(document);
}

static void test_corruption_and_future_schema(void)
{
    station_manager_snapshot_t original = factory_snapshot();
    char *document = NULL;
    size_t length = 0U;
    assert(station_storage_encode(
               &original,
               2U,
               &document,
               &length) == ESP_OK);

    char *tampered = malloc(length + 1U);
    assert(tampered != NULL);
    memcpy(tampered, document, length + 1U);
    char *name = strstr(tampered, "Rádio Boa Nova");
    assert(name != NULL);
    name[0] = 'X';
    station_manager_snapshot_t decoded = {0};
    uint64_t generation = 0U;
    assert(station_storage_decode(
               tampered,
               length,
               &decoded,
               &generation) == ESP_ERR_INVALID_CRC);

    cJSON *missing = cJSON_ParseWithLength(document, length);
    assert(missing != NULL);
    cJSON *missing_favorites = cJSON_GetObjectItemCaseSensitive(
        missing,
        "favorites");
    assert(missing_favorites != NULL);
    cJSON *missing_station = cJSON_GetArrayItem(missing_favorites, 0);
    assert(missing_station != NULL);
    cJSON_DeleteItemFromObjectCaseSensitive(missing_station, "source_url");
    char *missing_document = cJSON_PrintUnformatted(missing);
    assert(missing_document != NULL);
    assert(station_storage_decode(
               missing_document,
               strlen(missing_document),
               &decoded,
               &generation) != ESP_OK);
    free(missing_document);
    cJSON_Delete(missing);

    cJSON *future = cJSON_ParseWithLength(document, length);
    assert(future != NULL);
    cJSON *schema = cJSON_GetObjectItemCaseSensitive(
        future,
        "schema_version");
    assert(schema != NULL);
    schema->valuedouble = 2.0;
    schema->valueint = 2;
    char *future_document = cJSON_PrintUnformatted(future);
    assert(future_document != NULL);
    assert(station_storage_decode(
               future_document,
               strlen(future_document),
               &decoded,
               &generation) == ESP_ERR_NOT_SUPPORTED);

    free(future_document);
    cJSON_Delete(future);
    free(tampered);
    free(document);
}

static void test_empty_snapshot_and_validation(void)
{
    station_manager_snapshot_t empty = {
        .favorite_count = 0U,
        .next_dynamic_sequence = 1U,
    };
    char *document = NULL;
    size_t length = 0U;
    assert(station_storage_encode(
               &empty,
               1U,
               &document,
               &length) == ESP_OK);
    station_manager_snapshot_t decoded = {0};
    uint64_t generation = 0U;
    assert(station_storage_decode(
               document,
               length,
               &decoded,
               &generation) == ESP_OK);
    assert(decoded.favorite_count == 0U);
    assert(generation == 1U);
    free(document);

    empty.next_dynamic_sequence = 0U;
    assert(station_manager_validate_snapshot(&empty) != ESP_OK);
}

static void test_maximum_favorites(void)
{
    station_manager_snapshot_t snapshot = {0};
    snapshot.favorite_count = STATION_MANAGER_MAX_FAVORITES;
    snapshot.next_dynamic_sequence = 1U;
    for (size_t index = 0U; index < snapshot.favorite_count; ++index) {
        station_t *station = &snapshot.favorites[index];
        station->id = (station_id_t)(index + 1U);
        snprintf(
            station->name,
            sizeof(station->name),
            "Factory %zu",
            index);
        snprintf(
            station->stream_url,
            sizeof(station->stream_url),
            "https://radio.example/factory/%zu?rand=%zu",
            index,
            index);
        station->source = STATION_SOURCE_FACTORY;
        station->delivery = STATION_DELIVERY_UNKNOWN;
        station->favorite = true;
        snprintf(
            station->tags[0],
            sizeof(station->tags[0]),
            "tag-%zu",
            index);
    }

    char *document = NULL;
    size_t length = 0U;
    assert(station_storage_encode(
               &snapshot,
               3U,
               &document,
               &length) == ESP_OK);
    assert(length < STATION_STORAGE_MAX_DOCUMENT_BYTES);
    station_manager_snapshot_t decoded = {0};
    uint64_t generation = 0U;
    assert(station_storage_decode(
               document,
               length,
               &decoded,
               &generation) == ESP_OK);
    assert(generation == 3U);
    assert(memcmp(&snapshot, &decoded, sizeof(snapshot)) == 0);
    free(document);
}

static void test_station_manager_snapshot_boundary(void)
{
    station_manager_t *manager = NULL;
    assert(station_manager_create(&manager) == ESP_OK);
    assert(station_manager_initialize(manager) == ESP_OK);

    station_t station = {0};
    snprintf(station.name, sizeof(station.name), "Snapshot manual");
    snprintf(
        station.stream_url,
        sizeof(station.stream_url),
        "https://radio.example/snapshot");
    station.source = STATION_SOURCE_MANUAL;
    station.delivery = STATION_DELIVERY_UNKNOWN;
    station_id_t id = 0U;
    assert(station_manager_add(manager, &station, &id) == ESP_OK);

    station_t temporary = station;
    snprintf(
        temporary.stream_url,
        sizeof(temporary.stream_url),
        "https://radio.example/snapshot-temporary");
    assert(station_manager_select_temporary(
               manager,
               &temporary) == ESP_OK);

    station_manager_snapshot_t snapshot = {0};
    assert(station_manager_export_snapshot(manager, &snapshot) == ESP_OK);
    assert(snapshot.favorite_count == 2U);
    assert(snapshot.next_dynamic_sequence > 1U);
    for (size_t index = 0U; index < snapshot.favorite_count; ++index) {
        assert(snapshot.favorites[index].favorite);
        assert(strcmp(
                   snapshot.favorites[index].stream_url,
                   temporary.stream_url) != 0);
    }

    station_manager_snapshot_t invalid = snapshot;
    invalid.next_dynamic_sequence = 0U;
    assert(station_manager_replace_snapshot(
               manager,
               &invalid) != ESP_OK);
    size_t count = 0U;
    assert(station_manager_get_favorite_count(manager, &count) == ESP_OK);
    assert(count == 2U);

    station_manager_snapshot_t empty = {
        .favorite_count = 0U,
        .next_dynamic_sequence = snapshot.next_dynamic_sequence,
    };
    assert(station_manager_replace_snapshot(manager, &empty) == ESP_OK);
    assert(station_manager_get_favorite_count(manager, &count) == ESP_OK);
    assert(count == 0U);
    station_t selected;
    assert(station_manager_get_selected(
               manager,
               &selected) == ESP_ERR_NOT_FOUND);
    assert(station_manager_destroy(manager) == ESP_OK);
}

static void clear_test_storage(void)
{
    (void)remove(TEST_STORAGE_A);
    (void)remove(TEST_STORAGE_B);
    (void)remove(TEST_STORAGE_A_NEW);
    (void)remove(TEST_STORAGE_B_NEW);
}

static void test_snapshot_recovery(void)
{
    clear_test_storage();
    station_storage_t *storage = NULL;
    assert(station_storage_create(&storage) == ESP_OK);
    assert(station_storage_initialize(storage) == ESP_OK);

    station_manager_snapshot_t factory = factory_snapshot();
    station_manager_snapshot_t loaded = {0};
    station_storage_status_t status = {0};
    assert(station_storage_load(
               storage,
               &loaded,
               &status) == ESP_ERR_NOT_FOUND);
    assert(!status.has_valid_snapshot);

    assert(station_storage_save(storage, &factory) == ESP_OK);
    assert(station_storage_load(
               storage,
               &loaded,
               &status) == ESP_OK);
    assert(status.generation == 1U);
    assert(status.active_slot == 0U);
    assert(memcmp(&factory, &loaded, sizeof(factory)) == 0);

    char *future_document = NULL;
    size_t future_length = 0U;
    assert(station_storage_encode(
               &factory,
               99U,
               &future_document,
               &future_length) == ESP_OK);
    cJSON *future = cJSON_ParseWithLength(future_document, future_length);
    assert(future != NULL);
    cJSON *future_schema = cJSON_GetObjectItemCaseSensitive(
        future,
        "schema_version");
    assert(future_schema != NULL);
    future_schema->valuedouble = 2.0;
    future_schema->valueint = 2;
    char *future_text = cJSON_PrintUnformatted(future);
    assert(future_text != NULL);
    FILE *future_file = fopen(TEST_STORAGE_B, "wb");
    assert(future_file != NULL);
    assert(fwrite(
               future_text,
               1U,
               strlen(future_text),
               future_file) == strlen(future_text));
    assert(fclose(future_file) == 0);
    cJSON_Delete(future);
    free(future_text);
    free(future_document);

    assert(station_storage_load(
               storage,
               &loaded,
               &status) == ESP_OK);
    assert(status.generation == 1U);
    assert(status.had_unsupported_schema);
    assert(status.recovery_required);
    assert(station_storage_save(storage, &factory) == ESP_ERR_NOT_SUPPORTED);
    assert(access(TEST_STORAGE_B, F_OK) == 0);
    assert(remove(TEST_STORAGE_B) == 0);

    station_manager_snapshot_t empty = {
        .favorite_count = 0U,
        .next_dynamic_sequence = 1U,
    };
    assert(station_storage_save(storage, &empty) == ESP_OK);
    assert(station_storage_load(
               storage,
               &loaded,
               &status) == ESP_OK);
    assert(status.generation == 2U);
    assert(status.active_slot == 1U);
    assert(loaded.favorite_count == 0U);

    FILE *file = fopen(TEST_STORAGE_B, "wb");
    assert(file != NULL);
    assert(fputs("{corrupt", file) >= 0);
    assert(fclose(file) == 0);
    file = fopen(TEST_STORAGE_B_NEW, "wb");
    assert(file != NULL);
    assert(fputs("{abandoned", file) >= 0);
    assert(fclose(file) == 0);

    assert(station_storage_deinitialize(storage) == ESP_OK);
    assert(station_storage_initialize(storage) == ESP_OK);
    assert(station_storage_load(
               storage,
               &loaded,
               &status) == ESP_OK);
    assert(status.generation == 1U);
    assert(status.active_slot == 0U);
    assert(status.had_invalid_snapshot);
    assert(loaded.favorite_count == 1U);

    file = fopen(TEST_STORAGE_A, "wb");
    assert(file != NULL);
    assert(fputs("{also-corrupt", file) >= 0);
    assert(fclose(file) == 0);
    assert(station_storage_deinitialize(storage) == ESP_OK);
    assert(station_storage_initialize(storage) == ESP_OK);
    assert(station_storage_load(
               storage,
               &loaded,
               &status) == ESP_ERR_INVALID_CRC);
    assert(status.recovery_required);
    assert(!status.has_valid_snapshot);
    assert(station_storage_destroy(storage) == ESP_OK);
    clear_test_storage();
}

typedef struct {
    station_t station;
    bool fail_after_add;
    station_id_t created_id;
} mutation_context_t;

static esp_err_t add_station_mutation(
    station_manager_t *manager,
    void *context)
{
    mutation_context_t *mutation = (mutation_context_t *)context;
    esp_err_t err = station_manager_add(
        manager,
        &mutation->station,
        &mutation->created_id);
    if (err != ESP_OK) {
        return err;
    }
    return mutation->fail_after_add ? ESP_FAIL : ESP_OK;
}

static mutation_context_t make_mutation(const char *url)
{
    mutation_context_t mutation = {0};
    snprintf(
        mutation.station.name,
        sizeof(mutation.station.name),
        "Transactional station");
    snprintf(
        mutation.station.stream_url,
        sizeof(mutation.station.stream_url),
        "%s",
        url);
    mutation.station.source = STATION_SOURCE_MANUAL;
    mutation.station.delivery = STATION_DELIVERY_UNKNOWN;
    return mutation;
}

static void test_transactional_mutations(void)
{
    clear_test_storage();

    station_storage_t *storage = NULL;
    station_manager_t *manager = NULL;
    assert(station_storage_create(&storage) == ESP_OK);
    assert(station_storage_initialize(storage) == ESP_OK);
    assert(station_manager_create(&manager) == ESP_OK);
    assert(station_manager_initialize(manager) == ESP_OK);

    mutation_context_t first = make_mutation(
        "https://radio.example/transaction-first");
    assert(station_storage_commit_manager_mutation(
               storage,
               manager,
               add_station_mutation,
               &first) == ESP_OK);
    assert((first.created_id & 0x7FFFFFFFFFFFFFFFULL) == 1U);

    station_manager_snapshot_t before_failed = {0};
    assert(station_manager_export_snapshot(
               manager,
               &before_failed) == ESP_OK);
    mutation_context_t failed = make_mutation(
        "https://radio.example/transaction-failed");
    failed.fail_after_add = true;
    assert(station_storage_commit_manager_mutation(
               storage,
               manager,
               add_station_mutation,
               &failed) == ESP_FAIL);

    station_manager_snapshot_t after_failed = {0};
    assert(station_manager_export_snapshot(
               manager,
               &after_failed) == ESP_OK);
    assert(after_failed.favorite_count == before_failed.favorite_count);
    assert(after_failed.next_dynamic_sequence ==
           before_failed.next_dynamic_sequence + 1U);

    station_manager_snapshot_t persisted = {0};
    station_storage_status_t status = {0};
    assert(station_storage_load(
               storage,
               &persisted,
               &status) == ESP_OK);
    assert(status.generation == 1U);
    assert(persisted.favorite_count == before_failed.favorite_count);

    mutation_context_t third = make_mutation(
        "https://radio.example/transaction-third");
    assert(station_storage_commit_manager_mutation(
               storage,
               manager,
               add_station_mutation,
               &third) == ESP_OK);
    assert((third.created_id & 0x7FFFFFFFFFFFFFFFULL) == 3U);

    assert(station_storage_deinitialize(storage) == ESP_OK);
    mutation_context_t unavailable = make_mutation(
        "https://radio.example/transaction-unavailable");
    assert(station_storage_commit_manager_mutation(
               storage,
               manager,
               add_station_mutation,
               &unavailable) == ESP_ERR_INVALID_STATE);
    assert(station_storage_destroy(storage) == ESP_OK);
    assert(station_manager_destroy(manager) == ESP_OK);
    clear_test_storage();
}

int main(void)
{
    test_round_trip_and_crc();
    test_property_order_whitespace_and_unknown_fields();
    test_corruption_and_future_schema();
    test_empty_snapshot_and_validation();
    test_maximum_favorites();
    test_station_manager_snapshot_boundary();
    test_snapshot_recovery();
    test_transactional_mutations();
    puts("station_storage host tests: ok");
    return 0;
}
