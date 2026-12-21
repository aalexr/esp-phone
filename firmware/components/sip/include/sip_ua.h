#pragma once
// Minimal SIP user agent for one line and one call at a time, talking to the VoWiFi gateway
// (Asterisk PJSIP) over TCP or UDP: REGISTER with digest auth, outgoing and incoming calls,
// CANCEL/BYE, DTMF via SIP INFO, and SIP MESSAGE (the gateway's SMS bridge).
// Call audio is run by the media component.

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

typedef struct {
    char server[64];    // gateway host / IP
    uint16_t port;      // 5060
    char domain[64];    // SIP domain; empty = server
    char user[32];      // SIP user: From / To / Contact
    char auth_user[64]; // digest user name; empty = same as user
    char password[64];
    bool tcp;           // false = UDP
    int expires;        // REGISTER expiry in seconds
} sip_config_t;

typedef enum {
    SIP_EV_REG,         // registered / code
    SIP_EV_INCOMING,    // peer
    SIP_EV_PROGRESS,    // code (180/183)
    SIP_EV_ANSWERED,    // codec
    SIP_EV_ENDED,       // code (0 = normal hangup)
    SIP_EV_MESSAGE,     // peer, text
} sip_ev_type_t;

typedef struct {
    sip_ev_type_t type;
    bool registered;
    int code;
    char peer[48];
    char codec[16];
    char text[641];     // MESSAGE body (one SMS part)
    char concat[24];    // MESSAGE: "ref:total:seq" when it is one part of a long SMS, else ""
} sip_event_t;

// Called from the SIP task: copy the event and return quickly.
typedef void (*sip_event_cb_t)(const sip_event_t *ev);

esp_err_t sip_ua_start(const sip_config_t *cfg, sip_event_cb_t cb);

// Switches a running UA to another account or server: ends any call, drops the connection and
// registers again with cfg. An empty server or user leaves the phone unregistered.
void sip_ua_reconfigure(const sip_config_t *cfg);

// Commands; all are queued to the SIP task.
void sip_ua_call(const char *number);
void sip_ua_answer(void);
void sip_ua_hangup(void);   // cancel / reject / bye, whatever fits the call state
void sip_ua_dtmf(char digit);
