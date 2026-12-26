idf_component_register(
    SRCS
        "src/stream_transport.c"
        "src/stream_transport_idle.c"
        "src/stream_transport_icy.c"
    INCLUDE_DIRS "include"
    EMBED_TXTFILES
        "certs/usertrust_rsa_certification_authority.pem"
    REQUIRES
        esp_common
        esp_http_client
        esp-tls
        esp_timer
        freertos
)
