idf_component_register(
    SRCS "sip_ua.c" "sip_msg.c" "sip_auth.c" "sip_sdp.c"
    INCLUDE_DIRS "include"
    PRIV_INCLUDE_DIRS "."
    REQUIRES esp_common
    PRIV_REQUIRES lwip esp_timer esp_hw_support esp_rom log freertos media
)

# Fixed-size buffers truncate on purpose (snprintf).
target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-format-truncation)
