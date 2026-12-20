idf_component_register(
    SRCS
        "src/wifi_service.c"
        "src/wifi_service_contracts.c"
    INCLUDE_DIRS "include"
    REQUIRES
        esp_common
        freertos
    PRIV_REQUIRES
        config_manager
        esp_event
        esp_netif
        esp_timer
        esp_wifi
        heap
        log
)
