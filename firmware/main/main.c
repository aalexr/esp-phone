#include <stdio.h>
#include <string.h>
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "nvs_flash.h"
#include "sdkconfig.h"
#include "display.h"
#include "keypad.h"
#include "net.h"
#include "settings.h"
#include "ui.h"
#if CONFIG_PHONE_USB_AUDIO
#include "usb_audio.h"
#endif

void app_main(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(err);
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());

    static settings_t set;
    settings_load(&set);

    display_init(set.theme);
    ui_start(&set);
    keypad_start(ui_post_key);
    net_start(ui_post_net, set.wifi_ssid, set.wifi_pass);
#if CONFIG_PHONE_USB_AUDIO
    usb_audio_start();
#endif
}
