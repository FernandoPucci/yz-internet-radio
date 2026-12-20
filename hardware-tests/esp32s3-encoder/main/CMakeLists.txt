idf_component_register(
    SRCS
        "app_main.c"
        "encoder_test_ui.c"
    INCLUDE_DIRS "."
    REQUIRES
        board_config
        display_platform
        encoder
        ui
)
