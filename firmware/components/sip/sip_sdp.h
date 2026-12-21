#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define SDP_MAX_FMT 16

typedef struct {
    int pt;
    char name[16];
    int rate;
    bool octet_align;   // AMR: a=fmtp octet-align=1 (else bandwidth-efficient)
    uint16_t mode_set;  // AMR: allowed modes as a bit mask, 0 = any
} sdp_fmt_t;

typedef struct {
    char ip[48];
    uint16_t port;
    int n_fmt;
    sdp_fmt_t fmt[SDP_MAX_FMT];
} sdp_media_t;

// Our offer: every codec we list in sip_sdp.c, in preference order.
int sdp_build_offer(char *out, size_t n, const char *ip, uint16_t port, uint32_t sess, uint32_t ver);

// Answer with one codec (and telephone-event at its rate when offered).
int sdp_build_answer(char *out, size_t n, const char *ip, uint16_t port, uint32_t sess, uint32_t ver,
                     const sdp_fmt_t *codec, const sdp_fmt_t *dtmf);

// Audio stream of an SDP body. Returns false if there is none.
bool sdp_parse(const char *body, sdp_media_t *m);

// First format of an offer we support (NULL if none); telephone-event at the same rate in *dtmf.
const sdp_fmt_t *sdp_choose(const sdp_media_t *m, const sdp_fmt_t **dtmf);

// First non-DTMF format (the codec of an answer), or NULL.
const sdp_fmt_t *sdp_first_codec(const sdp_media_t *m);
