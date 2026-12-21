#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define SIP_MSG_MAX 4096
#define SIP_MAX_HDRS 48

typedef struct {
    const char *name;
    const char *value;
} sip_hdr_t;

typedef struct {
    char buf[SIP_MSG_MAX];      // private copy; all pointers below point into it
    bool is_request;
    const char *method;         // request
    const char *uri;            // request
    int status;                 // response
    const char *reason;         // response
    sip_hdr_t hdrs[SIP_MAX_HDRS];
    int n_hdrs;
    const char *body;
    int body_len;
} sip_msg_t;

// Parses one complete message (headers + body). Returns 0 on success.
int sip_msg_parse(sip_msg_t *m, const char *data, size_t len);

// First header with this name (full or compact form, case-insensitive), or NULL.
const char *sip_msg_hdr(const sip_msg_t *m, const char *name);

// All headers with this name, in order. Returns the count.
int sip_msg_hdr_all(const sip_msg_t *m, const char *name, const char **out, int max);

// ";param=value" from a header value (outside <...>). Returns true if found.
bool sip_hdr_param(const char *hval, const char *param, char *out, size_t n);

// The URI of a name-addr / addr-spec header value ("Bob" <sip:x@y>;tag=1 -> sip:x@y).
bool sip_hdr_uri(const char *hval, char *out, size_t n);

// User part of the URI in a header value (sip:+4917...@host -> +4917...).
bool sip_hdr_user(const char *hval, char *out, size_t n);

// Display name of a name-addr ("Bob" <sip:...> -> Bob), may be empty.
void sip_hdr_display(const char *hval, char *out, size_t n);

// CSeq "12 INVITE" -> 12, "INVITE".
bool sip_cseq(const char *hval, uint32_t *num, char *method, size_t n);

// For stream transports: length of the first complete message in buf, 0 if incomplete,
// -1 on garbage. Leading CRLFs (keepalives) are reported through *skip.
int sip_msg_frame(const char *buf, size_t len, size_t *skip);
