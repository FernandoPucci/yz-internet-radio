#include "config_manager_internal.h"

esp_err_t config_migrate_model(config_manager_model_t *model)
{
    if (model == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    /*
     * Schema 1 is the first real schema. There is intentionally no fictitious
     * migration from an older version. Future migrations must transform a
     * known historical model and validate it before it is persisted.
     */
    if (model->schema_version != CONFIG_MANAGER_SCHEMA_VERSION) {
        return ESP_ERR_NOT_SUPPORTED;
    }

    return config_validate_model(model);
}
