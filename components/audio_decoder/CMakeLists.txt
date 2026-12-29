idf_component_register(
    SRCS "src/audio_decoder.c"
    INCLUDE_DIRS "include"
    REQUIRES
        esp_audio_codec
        esp_timer
        freertos
)
