idf_component_register(
    SRCS
        "src/config_manager.c"
        "src/config_storage.c"
        "src/config_validation.c"
        "src/config_migration.c"
        "src/config_serialization.c"
    INCLUDE_DIRS "include"
    PRIV_INCLUDE_DIRS "src"
    REQUIRES
        freertos
        nvs_flash
)
