idf_component_register(
    SRCS "src/audio_engine.c"
    INCLUDE_DIRS "include"
    REQUIRES
        audio_decoder
        audio_output_i2s
        freertos
        stream_transport
)
