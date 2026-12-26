idf_component_register(
    SRCS
        "application_controller.c"
        "input_service.c"
    INCLUDE_DIRS "include"
    REQUIRES
        encoder
        freertos
        station_manager
)

