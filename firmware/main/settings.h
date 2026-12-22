#pragma once
// Phone settings: the SIP account, the Wi-Fi network and the LCD's colours. The values built into the firmware
// (sdkconfig) are the defaults; whatever was changed on the phone is kept in flash (NVS
// namespace "phone") and wins over them.

#include "sip_ua.h"

typedef struct {
    sip_config_t sip;
    char wifi_ssid[33];
    char wifi_pass[65];
    uint8_t theme;  // theme_t (display.h)
} settings_t;

void settings_defaults(settings_t *s);        // the built-in values
void settings_load(settings_t *s);            // defaults, then what is stored
void settings_save(const settings_t *s);
void settings_reset(void);                    // forget everything stored
