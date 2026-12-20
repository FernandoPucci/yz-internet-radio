idf_component_register(
    SRCS "src/wifi_service_contracts.c"
    INCLUDE_DIRS "include"
    REQUIRES
        esp_common
        freertos
)
