idf_component_register(
    SRCS "main.c" "net.c" "keypad.c" "display.c" "render.c" "font5x7.c" "ui.c" "inbox.c" "settings.c" "textedit.c"
    INCLUDE_DIRS "."
    PRIV_REQUIRES sip usb_audio esp_wifi esp_eth esp_netif esp_event nvs_flash
                  esp_driver_gpio esp_driver_i2c esp_driver_spi esp_driver_uart esp_lcd esp_timer
)

# Fixed-size buffers truncate on purpose (snprintf).
target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-format-truncation)
