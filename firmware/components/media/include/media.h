#pragma once
// Call audio: RTP to and from the gateway, AMR-WB / AMR / G.711 encode and decode, and the
// audio device (the PC bridge in QEMU, silence until the USB sound card is supported).

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

typedef struct {
    char ip[48];        // remote RTP address and port from the SDP
    uint16_t port;
    char codec[16];     // "AMR-WB", "AMR", "PCMU", "PCMA"
    int pt;             // negotiated payload type
    bool octet_align;   // AMR payload format (RFC 4867): octet-aligned instead of bandwidth-efficient
    uint16_t mode_set;  // AMR modes the far end accepts (bit mask), 0 = any
} media_params_t;

#define MEDIA_RTP_PORT 4000

// Binds the RTP port and starts the media task (idle until media_start).
esp_err_t media_init(void);
void media_start(const media_params_t *p);
void media_stop(void);
