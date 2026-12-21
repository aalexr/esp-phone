#pragma once
#include <stdbool.h>
#include <stddef.h>

typedef void (*net_cb_t)(bool up, const char *ip);

// Brings up Wi-Fi (station) or, in QEMU, the emulated OpenCores Ethernet.
// The callback fires on every address gain and loss.
void net_start(net_cb_t cb);
