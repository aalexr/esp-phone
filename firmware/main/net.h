#pragma once
#include <stdbool.h>
#include <stddef.h>

typedef void (*net_cb_t)(bool up, const char *ip);

// Brings up Wi-Fi (station) or, in QEMU, the emulated OpenCores Ethernet.
// The callback fires on every address gain and loss.
// ssid / password: the Wi-Fi network to join (ignored with Ethernet).
void net_start(net_cb_t cb, const char *ssid, const char *password);

// Joins another Wi-Fi network (no effect with Ethernet).
void net_set_wifi(const char *ssid, const char *password);
