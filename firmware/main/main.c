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
#include "ui.h"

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

    sip_config_t sip = {
        .port = CONFIG_PHONE_SIP_PORT,
#ifdef CONFIG_PHONE_SIP_TRANSPORT_TCP
        .tcp = true,
#endif
        .expires = CONFIG_PHONE_SIP_EXPIRES,
    };
    snprintf(sip.server, sizeof sip.server, "%s", CONFIG_PHONE_SIP_SERVER);
    snprintf(sip.domain, sizeof sip.domain, "%s", CONFIG_PHONE_SIP_DOMAIN);
    snprintf(sip.user, sizeof sip.user, "%s", CONFIG_PHONE_SIP_USER);
    snprintf(sip.auth_user, sizeof sip.auth_user, "%s", CONFIG_PHONE_SIP_AUTH_USER);
    snprintf(sip.password, sizeof sip.password, "%s", CONFIG_PHONE_SIP_PASSWORD);

    display_init();
    ui_start(&sip);
    keypad_start(ui_post_key);
    net_start(ui_post_net);
}
