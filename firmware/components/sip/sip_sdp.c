#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "sip_sdp.h"

// What we offer, best first. AMR-WB / AMR go first: on the gateway those pass through to the
// carrier untranscoded. EVS comes here once it is benchmarked on the chip (and the gateway
// offers it locally). G.711 is the last resort. G.722 is left out on purpose.
// Bandwidth-efficient AMR (no fmtp octet-align=1), as on the IMS side.
static const sdp_fmt_t s_supported[] = {
    {.pt = 96, .name = "AMR-WB", .rate = 16000},
    {.pt = 97, .name = "AMR", .rate = 8000},
    {.pt = 0, .name = "PCMU", .rate = 8000},
    {.pt = 8, .name = "PCMA", .rate = 8000},
};
#define N_SUPPORTED (sizeof s_supported / sizeof s_supported[0])

static int put(char *out, size_t n, int len, const char *fmt_line_a, const sdp_fmt_t *f)
{
    (void)fmt_line_a;
    if (len < 0 || (size_t)len >= n) {
        return -1;
    }
    len += snprintf(out + len, n - len, "a=rtpmap:%d %s/%d\r\n", f->pt, f->name, f->rate);
    if (len < 0 || (size_t)len >= n || strncasecmp(f->name, "AMR", 3) != 0 || (!f->octet_align && !f->mode_set)) {
        return len;
    }
    // Echo the AMR parameters we were offered, so both ends agree on the payload format.
    len += snprintf(out + len, n - len, "a=fmtp:%d ", f->pt);
    bool first = true;
    if (f->mode_set) {
        len += snprintf(out + len, n - len, "mode-set=");
        for (int i = 0; i < 9 && (size_t)len < n; i++) {
            if (f->mode_set & (1u << i)) {
                len += snprintf(out + len, n - len, "%s%d", first ? "" : ",", i);
                first = false;
            }
        }
        first = false;
    }
    if (f->octet_align && (size_t)len < n) {
        len += snprintf(out + len, n - len, "%soctet-align=1", first ? "" : ";");
    }
    if ((size_t)len < n) {
        len += snprintf(out + len, n - len, "\r\n");
    }
    return len;
}

static int header(char *out, size_t n, const char *ip, uint16_t port, uint32_t sess, uint32_t ver)
{
    return snprintf(out, n,
                    "v=0\r\n"
                    "o=- %lu %lu IN IP4 %s\r\n"
                    "s=esp-phone\r\n"
                    "c=IN IP4 %s\r\n"
                    "t=0 0\r\n"
                    "m=audio %u RTP/AVP",
                    (unsigned long)sess, (unsigned long)ver, ip, ip, port);
}

static int trailer(char *out, size_t n, int len)
{
    if (len < 0 || (size_t)len >= n) {
        return -1;
    }
    len += snprintf(out + len, n - len, "a=ptime:20\r\na=sendrecv\r\n");
    return (size_t)len < n ? len : -1;
}

int sdp_build_offer(char *out, size_t n, const char *ip, uint16_t port, uint32_t sess, uint32_t ver)
{
    int len = header(out, n, ip, port, sess, ver);
    for (size_t i = 0; i < N_SUPPORTED && len > 0 && (size_t)len < n; i++) {
        len += snprintf(out + len, n - len, " %d", s_supported[i].pt);
    }
    if (len > 0 && (size_t)len < n) {
        len += snprintf(out + len, n - len, "\r\n");
    }
    for (size_t i = 0; i < N_SUPPORTED; i++) {
        len = put(out, n, len, NULL, &s_supported[i]);
    }
    return trailer(out, n, len);
}

int sdp_build_answer(char *out, size_t n, const char *ip, uint16_t port, uint32_t sess, uint32_t ver,
                     const sdp_fmt_t *codec, const sdp_fmt_t *dtmf)
{
    int len = header(out, n, ip, port, sess, ver);
    if (len > 0 && (size_t)len < n) {
        len += dtmf ? snprintf(out + len, n - len, " %d %d\r\n", codec->pt, dtmf->pt)
                    : snprintf(out + len, n - len, " %d\r\n", codec->pt);
    }
    len = put(out, n, len, NULL, codec);
    if (dtmf) {
        len = put(out, n, len, NULL, dtmf);
        if (len > 0 && (size_t)len < n) {
            len += snprintf(out + len, n - len, "a=fmtp:%d 0-15\r\n", dtmf->pt);
        }
    }
    return trailer(out, n, len);
}

static void static_name(sdp_fmt_t *f)
{
    switch (f->pt) {
    case 0: strcpy(f->name, "PCMU"); f->rate = 8000; break;
    case 8: strcpy(f->name, "PCMA"); f->rate = 8000; break;
    case 9: strcpy(f->name, "G722"); f->rate = 8000; break;
    case 18: strcpy(f->name, "G729"); f->rate = 8000; break;
    default: break;
    }
}

bool sdp_parse(const char *body, sdp_media_t *m)
{
    memset(m, 0, sizeof *m);
    bool in_audio = false, found = false;
    char session_ip[48] = "";
    for (const char *line = body; line && *line;) {
        const char *eol = strpbrk(line, "\r\n");
        size_t ll = eol ? (size_t)(eol - line) : strlen(line);
        char l[256];
        if (ll >= sizeof l) {
            ll = sizeof l - 1;
        }
        memcpy(l, line, ll);
        l[ll] = 0;

        if (strncmp(l, "m=", 2) == 0) {
            in_audio = !found && strncmp(l, "m=audio ", 8) == 0;
            if (in_audio) {
                found = true;
                char *p = l + 8;
                m->port = (uint16_t)strtoul(p, &p, 10);
                p = strchr(p, ' ');            // proto
                p = p ? strchr(p + 1, ' ') : NULL;  // first format
                while (p && *p && m->n_fmt < SDP_MAX_FMT) {
                    char *e;
                    long pt = strtol(p, &e, 10);
                    if (e == p) {
                        break;
                    }
                    sdp_fmt_t *f = &m->fmt[m->n_fmt++];
                    f->pt = (int)pt;
                    static_name(f);
                    p = e;
                }
            }
        } else if (strncmp(l, "c=IN IP4 ", 9) == 0) {
            if (in_audio) {
                snprintf(m->ip, sizeof m->ip, "%s", l + 9);
            } else if (!found) {
                snprintf(session_ip, sizeof session_ip, "%s", l + 9);
            }
        } else if (in_audio && strncmp(l, "a=fmtp:", 7) == 0) {
            char *e;
            long pt = strtol(l + 7, &e, 10);
            for (int i = 0; i < m->n_fmt; i++) {
                if (m->fmt[i].pt != pt) {
                    continue;
                }
                const char *oa = strcasestr(e, "octet-align=");
                m->fmt[i].octet_align = oa && oa[12] == '1';
                const char *ms = strcasestr(e, "mode-set=");
                if (ms) {
                    for (const char *q = ms + 9; *q >= '0' && *q <= '9';) {
                        char *qe;
                        long mode = strtol(q, &qe, 10);
                        if (mode >= 0 && mode < 16) {
                            m->fmt[i].mode_set |= (uint16_t)(1u << mode);
                        }
                        q = *qe == ',' ? qe + 1 : qe;
                    }
                }
            }
        } else if (in_audio && strncmp(l, "a=rtpmap:", 9) == 0) {
            char *e;
            long pt = strtol(l + 9, &e, 10);
            for (int i = 0; i < m->n_fmt; i++) {
                if (m->fmt[i].pt == pt) {
                    char name[16] = "";
                    int rate = 0;
                    if (sscanf(e, " %15[^/]/%d", name, &rate) >= 1) {
                        snprintf(m->fmt[i].name, sizeof m->fmt[i].name, "%s", name);
                        m->fmt[i].rate = rate;
                    }
                }
            }
        }
        if (!eol) {
            break;
        }
        line = eol;
        while (*line == '\r' || *line == '\n') {
            line++;
        }
    }
    if (found && !m->ip[0]) {
        snprintf(m->ip, sizeof m->ip, "%s", session_ip);
    }
    return found;
}

static bool is_dtmf(const sdp_fmt_t *f)
{
    return strcasecmp(f->name, "telephone-event") == 0;
}

const sdp_fmt_t *sdp_choose(const sdp_media_t *m, const sdp_fmt_t **dtmf)
{
    *dtmf = NULL;
    for (int i = 0; i < m->n_fmt; i++) {
        for (size_t k = 0; k < N_SUPPORTED; k++) {
            if (strcasecmp(m->fmt[i].name, s_supported[k].name) == 0 && m->fmt[i].rate == s_supported[k].rate) {
                for (int j = 0; j < m->n_fmt; j++) {
                    if (is_dtmf(&m->fmt[j]) && m->fmt[j].rate == m->fmt[i].rate) {
                        *dtmf = &m->fmt[j];
                    }
                }
                return &m->fmt[i];
            }
        }
    }
    return NULL;
}

const sdp_fmt_t *sdp_first_codec(const sdp_media_t *m)
{
    for (int i = 0; i < m->n_fmt; i++) {
        if (!is_dtmf(&m->fmt[i])) {
            return &m->fmt[i];
        }
    }
    return NULL;
}
