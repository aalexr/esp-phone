#pragma once
#include <stdbool.h>
#include "sip_ua.h"

// Phone UI: owns the screen and turns keys and SIP events into actions.
// SIP starts once the network is first up; cfg->server empty = no account configured.
void ui_start(const sip_config_t *cfg);

// Safe to call from any task.
void ui_post_key(char key);
void ui_post_net(bool up, const char *ip);
void ui_post_sip(const sip_event_t *ev);
