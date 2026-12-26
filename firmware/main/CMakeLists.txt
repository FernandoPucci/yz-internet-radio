idf_component_register(
    SRCS
        "app_main.c"
        "standby_controller.c"
    INCLUDE_DIRS "."
    REQUIRES
        application
        audio_engine
        audio_decoder
        audio_output_i2s
        bmp280
        board_config
        config_manager
        display_platform
        encoder
        firmware_version
        radio_browser
        stream_transport
        station_manager
        station_storage
        time_service
        ui
        wifi_service
)

