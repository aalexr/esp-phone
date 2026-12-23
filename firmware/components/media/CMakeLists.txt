idf_component_register(
    SRCS "media.c" "amr_rtp.c" "audio_io.c"
    INCLUDE_DIRS "include"
    PRIV_INCLUDE_DIRS "."
    REQUIRES esp_common
    PRIV_REQUIRES usb_audio lwip esp_timer esp_hw_support log freertos espressif__esp_audio_codec
)

target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-format-truncation)
