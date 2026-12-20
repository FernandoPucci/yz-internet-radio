#include "../src/config_manager_internal.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static uint32_t test_crc32_update(uint32_t crc, uint8_t byte)
{
    crc ^= byte;
    for (unsigned int bit = 0U; bit < 8U; ++bit) {
        crc = (crc & 1U) != 0U
                  ? (crc >> 1U) ^ 0xedb88320U
                  : crc >> 1U;
    }
    return crc;
}

static void rewrite_record_crc(uint8_t *buffer, size_t length)
{
    uint32_t crc = 0xffffffffU;
    for (size_t i = 0U; i < 28U; ++i) {
        crc = test_crc32_update(crc, buffer[i]);
    }
    for (size_t i = CONFIG_MANAGER_RECORD_HEADER_SIZE; i < length; ++i) {
        crc = test_crc32_update(crc, buffer[i]);
    }
    crc ^= 0xffffffffU;
    buffer[28U] = (uint8_t)(crc & 0xffU);
    buffer[29U] = (uint8_t)((crc >> 8U) & 0xffU);
    buffer[30U] = (uint8_t)((crc >> 16U) & 0xffU);
    buffer[31U] = (uint8_t)((crc >> 24U) & 0xffU);
}

static void fill_maximum_model(config_manager_model_t *model)
{
    memset(model, 0, sizeof(*model));
    model->schema_version = CONFIG_MANAGER_SCHEMA_VERSION;
    model->generation = 42U;
    model->wifi_profile_count = CONFIG_MANAGER_MAX_WIFI_PROFILES;

    for (size_t i = 0; i < model->wifi_profile_count; ++i) {
        config_manager_wifi_profile_model_t *profile =
            &model->wifi_profiles[i];
        profile->profile_id = (uint32_t)i + 1U;
        profile->ssid_len = CONFIG_MANAGER_WIFI_SSID_MAX_LEN;
        profile->password_len = CONFIG_MANAGER_WIFI_PASSWORD_MAX_LEN;
        for (size_t j = 0; j < profile->ssid_len; ++j) {
            profile->ssid[j] = (uint8_t)(0x80U + i + j);
        }
        memset(profile->password, (int)('a' + i), profile->password_len);
        profile->priority = (uint8_t)i;
        profile->security_type = CONFIG_MANAGER_WIFI_SECURITY_WPA2_PSK;
        profile->hidden = (i % 2U) != 0U;
    }
}

static void test_round_trip_and_raw_ssid(void)
{
    config_manager_model_t original;
    config_manager_model_t decoded;
    uint8_t buffer[CONFIG_MANAGER_MAX_RECORD_SIZE];
    size_t length = 0U;

    fill_maximum_model(&original);
    assert(config_serialize_model(
               &original,
               buffer,
               sizeof(buffer),
               &length) == ESP_OK);
    assert(length < CONFIG_MANAGER_MAX_RECORD_SIZE);
    assert(config_deserialize_model(buffer, length, &decoded) == ESP_OK);
    assert(decoded.generation == original.generation);
    assert(decoded.wifi_profile_count == original.wifi_profile_count);
    assert(memcmp(
               decoded.wifi_profiles,
               original.wifi_profiles,
               sizeof(original.wifi_profiles)) == 0);
}

static void test_corruption_and_truncation(void)
{
    config_manager_model_t model;
    config_manager_model_t decoded;
    uint8_t buffer[CONFIG_MANAGER_MAX_RECORD_SIZE];
    size_t length = 0U;

    fill_maximum_model(&model);
    assert(config_serialize_model(
               &model,
               buffer,
               sizeof(buffer),
               &length) == ESP_OK);

    buffer[length - 1U] ^= 0x01U;
    assert(config_deserialize_model(
               buffer,
               length,
               &decoded) == ESP_ERR_INVALID_CRC);

    assert(config_serialize_model(
               &model,
               buffer,
               sizeof(buffer),
               &length) == ESP_OK);
    buffer[8U] = 2U;
    rewrite_record_crc(buffer, length);
    assert(config_deserialize_model(
               buffer,
               length,
               &decoded) == ESP_ERR_NOT_SUPPORTED);

    assert(config_serialize_model(
               &model,
               buffer,
               sizeof(buffer),
               &length) == ESP_OK);
    assert(config_deserialize_model(
               buffer,
               length - 1U,
               &decoded) != ESP_OK);
}

static void test_validation_limits(void)
{
    config_manager_wifi_profile_input_t profile = {
        .ssid_len = 0U,
        .password_len = 0U,
        .security_type = CONFIG_MANAGER_WIFI_SECURITY_OPEN,
    };
    assert(config_validate_profile_input(&profile) != ESP_OK);

    profile.ssid_len = 1U;
    profile.security_type = CONFIG_MANAGER_WIFI_SECURITY_WPA2_PSK;
    profile.password_len = 7U;
    assert(config_validate_profile_input(&profile) != ESP_OK);

    profile.security_type = CONFIG_MANAGER_WIFI_SECURITY_OPEN;
    profile.password_len = 1U;
    assert(config_validate_profile_input(&profile) != ESP_OK);
}

int main(void)
{
    test_round_trip_and_raw_ssid();
    test_corruption_and_truncation();
    test_validation_limits();
    puts("config_manager host tests: ok");
    return 0;
}
