idf_component_register(
    SRCS "app_main.c"
    INCLUDE_DIRS "."
    REQUIRES
        application
        audio_output_i2s
        board_config
        config_manager
        display_platform
        encoder
        firmware_version
        ui
        wifi_service
)

