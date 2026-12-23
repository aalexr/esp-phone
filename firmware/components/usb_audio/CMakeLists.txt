idf_component_register(
    SRCS "usb_audio.c" "uac_desc.c"
    INCLUDE_DIRS "include"
    PRIV_REQUIRES log freertos espressif__usb
)
target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-format-truncation)
