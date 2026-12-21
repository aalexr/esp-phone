#include <string.h>
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "sdkconfig.h"
#include "net.h"

#if CONFIG_PHONE_NET_WIFI
#include "esp_wifi.h"
#else
#include "esp_eth.h"
#include "esp_eth_mac_openeth.h"
#endif

static const char *TAG = "net";
static net_cb_t s_cb;

static void on_ip(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (id == IP_EVENT_STA_GOT_IP || id == IP_EVENT_ETH_GOT_IP) {
        ip_event_got_ip_t *e = data;
        char ip[16];
        esp_ip4addr_ntoa(&e->ip_info.ip, ip, sizeof ip);
        ESP_LOGI(TAG, "got IP %s", ip);
        s_cb(true, ip);
    } else {
        s_cb(false, NULL);
    }
}

#if CONFIG_PHONE_NET_WIFI
static void on_wifi(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (id == WIFI_EVENT_STA_START) {
        esp_wifi_connect();
    } else if (id == WIFI_EVENT_STA_DISCONNECTED) {
        wifi_event_sta_disconnected_t *e = data;
        ESP_LOGW(TAG, "Wi-Fi disconnected (reason %d), reconnecting", e->reason);
        s_cb(false, NULL);
        esp_wifi_connect();
    }
}

static void wifi_apply(const char *ssid, const char *password)
{
    wifi_config_t wc = {0};
    strncpy((char *)wc.sta.ssid, ssid, sizeof wc.sta.ssid);
    strncpy((char *)wc.sta.password, password, sizeof wc.sta.password);
    wc.sta.threshold.authmode = password[0] ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN;
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &wc));
    ESP_LOGI(TAG, "connecting to Wi-Fi \"%s\"", ssid);
}

void net_start(net_cb_t cb, const char *ssid, const char *password)
{
    s_cb = cb;
    esp_netif_create_default_wifi_sta();
    wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&init));
    // The phone keeps its settings itself (settings.c): no second copy in the Wi-Fi driver's flash.
    esp_wifi_set_storage(WIFI_STORAGE_RAM);
    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_wifi, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_ip, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_LOST_IP, on_ip, NULL));

    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    wifi_apply(ssid, password);
    ESP_ERROR_CHECK(esp_wifi_start());
    // Calls need low latency: no power save yet. Modem sleep comes with the battery work.
    esp_wifi_set_ps(WIFI_PS_NONE);
}

void net_set_wifi(const char *ssid, const char *password)
{
    wifi_apply(ssid, password);
    esp_wifi_disconnect();  // the disconnect event reconnects, now to the new network
}

#else  // OpenCores Ethernet, only present in QEMU

void net_set_wifi(const char *ssid, const char *password)
{
}

void net_start(net_cb_t cb, const char *ssid, const char *password)
{
    s_cb = cb;
    esp_netif_config_t ncfg = ESP_NETIF_DEFAULT_ETH();
    esp_netif_t *netif = esp_netif_new(&ncfg);

    eth_mac_config_t mac_cfg = ETH_MAC_DEFAULT_CONFIG();
    eth_phy_config_t phy_cfg = ETH_PHY_DEFAULT_CONFIG();
    phy_cfg.autonego_timeout_ms = 100;
    esp_eth_mac_t *mac = esp_eth_mac_new_openeth(&mac_cfg);
    esp_eth_phy_t *phy = esp_eth_phy_new_generic(&phy_cfg);
    esp_eth_config_t cfg = ETH_DEFAULT_CONFIG(mac, phy);
    esp_eth_handle_t eth;
    ESP_ERROR_CHECK(esp_eth_driver_install(&cfg, &eth));
    ESP_ERROR_CHECK(esp_netif_attach(netif, esp_eth_new_netif_glue(eth)));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_ETH_GOT_IP, on_ip, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_ETH_LOST_IP, on_ip, NULL));
    ESP_ERROR_CHECK(esp_eth_start(eth));
    ESP_LOGI(TAG, "QEMU Ethernet started");
}
#endif
