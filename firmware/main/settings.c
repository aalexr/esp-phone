#include <stdio.h>
#include <string.h>
#include "esp_log.h"
#include "nvs.h"
#include "display.h"
#include "sdkconfig.h"
#include "settings.h"

static const char *TAG = "settings";
#define NS "phone"

#ifndef CONFIG_PHONE_WIFI_SSID  // Ethernet build (QEMU): no Wi-Fi settings
#define CONFIG_PHONE_WIFI_SSID ""
#define CONFIG_PHONE_WIFI_PASSWORD ""
#endif

void settings_defaults(settings_t *s)
{
    memset(s, 0, sizeof *s);
    s->sip.port = CONFIG_PHONE_SIP_PORT;
#ifdef CONFIG_PHONE_SIP_TRANSPORT_TCP
    s->sip.tcp = true;
#endif
    s->sip.expires = CONFIG_PHONE_SIP_EXPIRES;
    snprintf(s->sip.server, sizeof s->sip.server, "%s", CONFIG_PHONE_SIP_SERVER);
    snprintf(s->sip.domain, sizeof s->sip.domain, "%s", CONFIG_PHONE_SIP_DOMAIN);
    snprintf(s->sip.user, sizeof s->sip.user, "%s", CONFIG_PHONE_SIP_USER);
    snprintf(s->sip.auth_user, sizeof s->sip.auth_user, "%s", CONFIG_PHONE_SIP_AUTH_USER);
    snprintf(s->sip.password, sizeof s->sip.password, "%s", CONFIG_PHONE_SIP_PASSWORD);
    snprintf(s->wifi_ssid, sizeof s->wifi_ssid, "%s", CONFIG_PHONE_WIFI_SSID);
    snprintf(s->wifi_pass, sizeof s->wifi_pass, "%s", CONFIG_PHONE_WIFI_PASSWORD);
    s->theme = THEME_DEFAULT;
}

// The stored text fields: NVS key, where it lives, how big it is.
#define FIELDS(s) \
    {"server", (s)->sip.server, sizeof (s)->sip.server}, \
    {"domain", (s)->sip.domain, sizeof (s)->sip.domain}, \
    {"user", (s)->sip.user, sizeof (s)->sip.user}, \
    {"auth", (s)->sip.auth_user, sizeof (s)->sip.auth_user}, \
    {"pass", (s)->sip.password, sizeof (s)->sip.password}, \
    {"ssid", (s)->wifi_ssid, sizeof (s)->wifi_ssid}, \
    {"wpass", (s)->wifi_pass, sizeof (s)->wifi_pass}

typedef struct {
    const char *key;
    char *val;
    size_t size;
} field_t;

void settings_load(settings_t *s)
{
    settings_defaults(s);
    nvs_handle_t h;
    if (nvs_open(NS, NVS_READONLY, &h) != ESP_OK) {
        return;  // nothing stored yet
    }
    field_t f[] = {FIELDS(s)};
    int n = 0;
    for (size_t i = 0; i < sizeof f / sizeof f[0]; i++) {
        size_t len = f[i].size;
        n += nvs_get_str(h, f[i].key, f[i].val, &len) == ESP_OK;
    }
    uint16_t port;
    uint8_t tcp, theme;
    if (nvs_get_u16(h, "port", &port) == ESP_OK && port) {
        s->sip.port = port;
        n++;
    }
    if (nvs_get_u8(h, "tcp", &tcp) == ESP_OK) {
        s->sip.tcp = tcp;
        n++;
    }
    if (nvs_get_u8(h, "theme", &theme) == ESP_OK && theme < THEME_COUNT) {
        s->theme = theme;
        n++;
    }
    nvs_close(h);
    ESP_LOGI(TAG, "%d settings loaded from flash", n);
}

void settings_save(const settings_t *s)
{
    nvs_handle_t h;
    if (nvs_open(NS, NVS_READWRITE, &h) != ESP_OK) {
        ESP_LOGE(TAG, "cannot open settings storage");
        return;
    }
    settings_t *w = (settings_t *)s;  // FIELDS wants non-const pointers; nothing is written
    field_t f[] = {FIELDS(w)};
    esp_err_t err = ESP_OK;
    for (size_t i = 0; i < sizeof f / sizeof f[0] && err == ESP_OK; i++) {
        err = nvs_set_str(h, f[i].key, f[i].val);
    }
    if (err == ESP_OK) {
        err = nvs_set_u16(h, "port", s->sip.port);
    }
    if (err == ESP_OK) {
        err = nvs_set_u8(h, "tcp", s->sip.tcp);
    }
    if (err == ESP_OK) {
        err = nvs_set_u8(h, "theme", s->theme);
    }
    if (err == ESP_OK) {
        err = nvs_commit(h);
    }
    nvs_close(h);
    if (err == ESP_OK) {
        ESP_LOGI(TAG, "settings saved");
    } else {
        ESP_LOGE(TAG, "saving settings failed: %s", esp_err_to_name(err));
    }
}

void settings_reset(void)
{
    nvs_handle_t h;
    if (nvs_open(NS, NVS_READWRITE, &h) == ESP_OK) {
        nvs_erase_all(h);
        nvs_commit(h);
        nvs_close(h);
    }
    ESP_LOGI(TAG, "settings reset to the built-in values");
}
