idf_component_register(
    SRCS "usb_audio.c" "uac_desc.c"
    INCLUDE_DIRS "include"
    PRIV_REQUIRES log freertos esp_hw_support espressif__usb espressif__usb_host_uac
)
target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-format-truncation)
