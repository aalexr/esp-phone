#pragma once
#include <stdbool.h>
#include "settings.h"
#include "sip_ua.h"

// Phone UI: owns the screen and turns keys and SIP events into actions.
// SIP starts once the network is up and an account is set (server and user not empty).
// The settings menu changes them, saves them and applies them at once.
void ui_start(const settings_t *set);

// Safe to call from any task.
void ui_post_key(char key);
void ui_post_net(bool up, const char *ip);
void ui_post_sip(const sip_event_t *ev);
