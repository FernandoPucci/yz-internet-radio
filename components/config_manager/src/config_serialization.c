#include "config_manager_internal.h"

#include <string.h>

static void put_u16(uint8_t *buffer, size_t offset, uint16_t value)
{
    buffer[offset] = (uint8_t)(value & 0xffU);
    buffer[offset + 1U] = (uint8_t)((value >> 8U) & 0xffU);
}

static void put_u32(uint8_t *buffer, size_t offset, uint32_t value)
{
    for (size_t i = 0; i < 4U; ++i) {
        buffer[offset + i] = (uint8_t)((value >> (8U * i)) & 0xffU);
    }
}

static void put_u64(uint8_t *buffer, size_t offset, uint64_t value)
{
    for (size_t i = 0; i < 8U; ++i) {
        buffer[offset + i] = (uint8_t)((value >> (8U * i)) & 0xffU);
    }
}

static uint16_t get_u16(const uint8_t *buffer, size_t offset)
{
    return (uint16_t)buffer[offset] |
           ((uint16_t)buffer[offset + 1U] << 8U);
}

static uint32_t get_u32(const uint8_t *buffer, size_t offset)
{
    uint32_t value = 0U;
    for (size_t i = 0; i < 4U; ++i) {
        value |= (uint32_t)buffer[offset + i] << (8U * i);
    }
    return value;
}

static uint64_t get_u64(const uint8_t *buffer, size_t offset)
{
    uint64_t value = 0U;
    for (size_t i = 0; i < 8U; ++i) {
        value |= (uint64_t)buffer[offset + i] << (8U * i);
    }
    return value;
}

static uint32_t crc32_update(uint32_t crc, uint8_t byte)
{
    crc ^= byte;
    for (unsigned int bit = 0U; bit < 8U; ++bit) {
        crc = (crc & 1U) != 0U
                  ? (crc >> 1U) ^ 0xedb88320U
                  : crc >> 1U;
    }
    return crc;
}

static uint32_t record_crc(const uint8_t *buffer, size_t length)
{
    uint32_t crc = 0xffffffffU;
    for (size_t i = 0; i < 28U; ++i) {
        crc = crc32_update(crc, buffer[i]);
    }
    for (size_t i = CONFIG_MANAGER_RECORD_HEADER_SIZE; i < length; ++i) {
        crc = crc32_update(crc, buffer[i]);
    }
    return crc ^ 0xffffffffU;
}

esp_err_t config_serialize_model(
    const config_manager_model_t *model,
    uint8_t *buffer,
    size_t capacity,
    size_t *length)
{
    if (model == NULL || buffer == NULL || length == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    esp_err_t err = config_validate_model(model);
    if (err != ESP_OK) {
        return err;
    }

    /*
     * Payload:
     *   u16 section_count
     *   u16 section_type
     *   u16 section_size
     *   wifi section:
     *     u16 profile_count
     *     repeated profile records
     */
    size_t payload_offset = CONFIG_MANAGER_RECORD_HEADER_SIZE;
    size_t position = payload_offset;
    size_t wifi_section_size = 2U;
    for (size_t i = 0; i < model->wifi_profile_count; ++i) {
        wifi_section_size += 12U +
                             model->wifi_profiles[i].ssid_len +
                             model->wifi_profiles[i].password_len;
    }
    size_t payload_size = 6U + wifi_section_size;
    size_t total_size = payload_offset + payload_size;
    if (total_size > capacity ||
        wifi_section_size > UINT16_MAX ||
        payload_size > UINT32_MAX) {
        return ESP_ERR_INVALID_SIZE;
    }

    memset(buffer, 0, total_size);
    put_u16(buffer, position, 1U);
    position += 2U;
    put_u16(buffer, position, CONFIG_MANAGER_WIFI_SECTION_TYPE);
    position += 2U;
    put_u16(buffer, position, (uint16_t)wifi_section_size);
    position += 2U;
    put_u16(buffer, position, (uint16_t)model->wifi_profile_count);
    position += 2U;

    for (size_t i = 0; i < model->wifi_profile_count; ++i) {
        const config_manager_wifi_profile_model_t *profile =
            &model->wifi_profiles[i];
        put_u32(buffer, position, profile->profile_id);
        position += 4U;
        buffer[position++] = profile->priority;
        buffer[position++] = profile->hidden ? 1U : 0U;
        buffer[position++] = (uint8_t)profile->security_type;
        buffer[position++] = 0U;
        put_u16(buffer, position, (uint16_t)profile->ssid_len);
        position += 2U;
        put_u16(buffer, position, (uint16_t)profile->password_len);
        position += 2U;
        memcpy(buffer + position, profile->ssid, profile->ssid_len);
        position += profile->ssid_len;
        memcpy(buffer + position, profile->password, profile->password_len);
        position += profile->password_len;
    }

    put_u32(buffer, 0U, CONFIG_MANAGER_RECORD_MAGIC);
    put_u16(buffer, 4U, CONFIG_MANAGER_RECORD_FORMAT_VERSION);
    put_u16(buffer, 6U, CONFIG_MANAGER_RECORD_HEADER_SIZE);
    put_u16(buffer, 8U, model->schema_version);
    put_u16(buffer, 10U, 0U);
    put_u64(buffer, 12U, model->generation);
    put_u32(buffer, 20U, (uint32_t)payload_size);
    put_u32(buffer, 24U, (uint32_t)total_size);
    put_u32(buffer, 28U, record_crc(buffer, total_size));

    *length = total_size;
    return ESP_OK;
}

esp_err_t config_deserialize_model(
    const uint8_t *buffer,
    size_t length,
    config_manager_model_t *model)
{
    if (buffer == NULL || model == NULL ||
        length < CONFIG_MANAGER_RECORD_HEADER_SIZE ||
        length > CONFIG_MANAGER_MAX_RECORD_SIZE) {
        return ESP_ERR_INVALID_SIZE;
    }

    if (get_u32(buffer, 0U) != CONFIG_MANAGER_RECORD_MAGIC ||
        get_u16(buffer, 4U) != CONFIG_MANAGER_RECORD_FORMAT_VERSION ||
        get_u16(buffer, 6U) != CONFIG_MANAGER_RECORD_HEADER_SIZE) {
        return ESP_ERR_INVALID_CRC;
    }

    uint32_t payload_size = get_u32(buffer, 20U);
    uint32_t total_size = get_u32(buffer, 24U);
    if (payload_size > length - CONFIG_MANAGER_RECORD_HEADER_SIZE ||
        total_size != length ||
        total_size != CONFIG_MANAGER_RECORD_HEADER_SIZE + payload_size ||
        get_u32(buffer, 28U) != record_crc(buffer, length)) {
        return ESP_ERR_INVALID_CRC;
    }

    uint16_t schema_version = get_u16(buffer, 8U);
    if (schema_version != CONFIG_MANAGER_SCHEMA_VERSION) {
        return ESP_ERR_NOT_SUPPORTED;
    }

    memset(model, 0, sizeof(*model));
    model->schema_version = schema_version;
    model->generation = get_u64(buffer, 12U);
    if (model->generation == 0U || payload_size < 6U) {
        return ESP_ERR_INVALID_SIZE;
    }

    size_t payload_begin = CONFIG_MANAGER_RECORD_HEADER_SIZE;
    size_t payload_end = payload_begin + payload_size;
    size_t position = payload_begin;
    uint16_t section_count = get_u16(buffer, position);
    position += 2U;
    bool wifi_section_seen = false;

    for (uint16_t section = 0U; section < section_count; ++section) {
        if (position + 4U > payload_end) {
            return ESP_ERR_INVALID_SIZE;
        }
        uint16_t section_type = get_u16(buffer, position);
        uint16_t section_size = get_u16(buffer, position + 2U);
        position += 4U;
        if (position + section_size > payload_end) {
            return ESP_ERR_INVALID_SIZE;
        }
        size_t section_end = position + section_size;

        if (section_type != CONFIG_MANAGER_WIFI_SECTION_TYPE ||
            wifi_section_seen) {
            return ESP_ERR_NOT_SUPPORTED;
        }
        wifi_section_seen = true;
        if (section_size < 2U) {
            return ESP_ERR_INVALID_SIZE;
        }

        uint16_t profile_count = get_u16(buffer, position);
        position += 2U;
        if (profile_count > CONFIG_MANAGER_MAX_WIFI_PROFILES) {
            return ESP_ERR_INVALID_SIZE;
        }
        model->wifi_profile_count = profile_count;

        for (uint16_t i = 0U; i < profile_count; ++i) {
            if (position + 12U > section_end) {
                return ESP_ERR_INVALID_SIZE;
            }
            config_manager_wifi_profile_model_t *profile =
                &model->wifi_profiles[i];
            profile->profile_id = get_u32(buffer, position);
            position += 4U;
            profile->priority = buffer[position++];
            uint8_t flags = buffer[position++];
            profile->security_type =
                (config_manager_wifi_security_type_t)buffer[position++];
            uint8_t reserved = buffer[position++];
            profile->ssid_len = get_u16(buffer, position);
            position += 2U;
            profile->password_len = get_u16(buffer, position);
            position += 2U;

            if ((flags & (uint8_t)~1U) != 0U ||
                reserved != 0U ||
                profile->ssid_len > CONFIG_MANAGER_WIFI_SSID_MAX_LEN ||
                profile->password_len >
                    CONFIG_MANAGER_WIFI_PASSWORD_MAX_LEN ||
                position + profile->ssid_len + profile->password_len >
                    section_end) {
                return ESP_ERR_INVALID_SIZE;
            }
            profile->hidden = (flags & 1U) != 0U;
            memcpy(profile->ssid, buffer + position, profile->ssid_len);
            position += profile->ssid_len;
            memcpy(
                profile->password,
                buffer + position,
                profile->password_len);
            position += profile->password_len;
        }
        if (position != section_end) {
            return ESP_ERR_INVALID_SIZE;
        }
        position = section_end;
    }

    if (!wifi_section_seen || position != payload_end) {
        return ESP_ERR_INVALID_SIZE;
    }
    return config_migrate_model(model);
}
