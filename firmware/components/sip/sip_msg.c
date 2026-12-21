#include <ctype.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "sip_msg.h"

static const char *const s_compact[][2] = {
    {"i", "Call-ID"}, {"m", "Contact"}, {"l", "Content-Length"}, {"c", "Content-Type"},
    {"f", "From"},    {"t", "To"},      {"v", "Via"},            {"k", "Supported"},
    {"s", "Subject"},
};

static bool hdr_name_eq(const char *have, const char *want)
{
    if (strcasecmp(have, want) == 0) {
        return true;
    }
    for (size_t i = 0; i < sizeof s_compact / sizeof s_compact[0]; i++) {
        if (strcasecmp(want, s_compact[i][1]) == 0) {
            return strcasecmp(have, s_compact[i][0]) == 0;
        }
    }
    return false;
}

static char *trim(char *s)
{
    while (*s == ' ' || *s == '\t') {
        s++;
    }
    char *e = s + strlen(s);
    while (e > s && (e[-1] == ' ' || e[-1] == '\t')) {
        *--e = 0;
    }
    return s;
}

static void copy_n(char *out, size_t n, const char *s, size_t len)
{
    if (n == 0) {
        return;
    }
    if (len >= n) {
        len = n - 1;
    }
    memcpy(out, s, len);
    out[len] = 0;
}

int sip_msg_parse(sip_msg_t *m, const char *data, size_t len)
{
    m->n_hdrs = 0;
    m->is_request = false;
    m->method = m->uri = m->reason = NULL;
    m->status = 0;
    m->body = "";
    m->body_len = 0;
    if (len >= sizeof m->buf) {
        return -1;
    }
    memcpy(m->buf, data, len);
    m->buf[len] = 0;

    char *hend = strstr(m->buf, "\r\n\r\n");
    if (!hend) {
        return -1;
    }
    char *body = hend + 4;
    hend[2] = 0;  // the header block now ends with the last header's CRLF

    // Unfold continuation lines (CRLF followed by whitespace).
    for (char *p = m->buf; (p = strstr(p, "\r\n")) != NULL;) {
        if (p[2] == ' ' || p[2] == '\t') {
            p[0] = p[1] = ' ';
        } else {
            p += 2;
        }
    }

    bool first = true;
    for (char *line = m->buf; *line;) {
        char *next = strstr(line, "\r\n");
        if (!next) {
            break;
        }
        *next = 0;
        next += 2;
        if (first) {
            first = false;
            if (strncmp(line, "SIP/2.0 ", 8) == 0) {
                m->is_request = false;
                m->status = atoi(line + 8);
                if (m->status < 100 || m->status > 699) {
                    return -1;
                }
                char *r = strchr(line + 8, ' ');
                m->reason = r ? r + 1 : "";
            } else {
                char *sp1 = strchr(line, ' ');
                if (!sp1) {
                    return -1;
                }
                *sp1 = 0;
                char *sp2 = strchr(sp1 + 1, ' ');
                if (!sp2 || strcmp(sp2 + 1, "SIP/2.0") != 0) {
                    return -1;
                }
                *sp2 = 0;
                m->is_request = true;
                m->method = line;
                m->uri = sp1 + 1;
            }
        } else {
            char *colon = strchr(line, ':');
            if (colon && m->n_hdrs < SIP_MAX_HDRS) {
                *colon = 0;
                m->hdrs[m->n_hdrs].name = trim(line);
                m->hdrs[m->n_hdrs].value = trim(colon + 1);
                m->n_hdrs++;
            }
        }
        line = next;
    }
    if (first) {
        return -1;
    }

    size_t avail = len - (size_t)(body - m->buf);
    const char *cl = sip_msg_hdr(m, "Content-Length");
    size_t blen = cl ? strtoul(cl, NULL, 10) : avail;
    if (blen > avail) {
        blen = avail;
    }
    body[blen] = 0;
    m->body = body;
    m->body_len = (int)blen;
    return 0;
}

const char *sip_msg_hdr(const sip_msg_t *m, const char *name)
{
    for (int i = 0; i < m->n_hdrs; i++) {
        if (hdr_name_eq(m->hdrs[i].name, name)) {
            return m->hdrs[i].value;
        }
    }
    return NULL;
}

int sip_msg_hdr_all(const sip_msg_t *m, const char *name, const char **out, int max)
{
    int n = 0;
    for (int i = 0; i < m->n_hdrs && n < max; i++) {
        if (hdr_name_eq(m->hdrs[i].name, name)) {
            out[n++] = m->hdrs[i].value;
        }
    }
    return n;
}

bool sip_hdr_param(const char *h, const char *param, char *out, size_t n)
{
    if (!h) {
        return false;
    }
    const char *p = h;
    const char *lt = strchr(h, '<');
    const char *gt = lt ? strchr(lt, '>') : NULL;
    if (gt) {
        p = gt + 1;
    }
    size_t plen = strlen(param);
    while ((p = strchr(p, ';')) != NULL) {
        p++;
        while (*p == ' ') {
            p++;
        }
        char c = p[plen];
        if (strncasecmp(p, param, plen) == 0 && (c == '=' || c == ';' || c == ',' || c == ' ' || c == 0)) {
            size_t k = 0;
            const char *v = p + plen;
            if (*v == '=') {
                v++;
                if (*v == '"') {
                    v++;
                }
                while (*v && *v != ';' && *v != ',' && *v != '"' && *v != ' ' && k + 1 < n) {
                    out[k++] = *v++;
                }
            }
            if (n) {
                out[k] = 0;
            }
            return true;
        }
    }
    return false;
}

bool sip_hdr_uri(const char *h, char *out, size_t n)
{
    if (!h) {
        return false;
    }
    const char *s, *e;
    const char *lt = strchr(h, '<');
    if (lt) {
        s = lt + 1;
        e = strchr(s, '>');
        if (!e) {
            return false;
        }
    } else {
        s = h;
        while (*s == ' ') {
            s++;
        }
        e = s;
        while (*e && *e != ';' && *e != ' ' && *e != ',') {
            e++;
        }
    }
    copy_n(out, n, s, (size_t)(e - s));
    return true;
}

bool sip_hdr_user(const char *h, char *out, size_t n)
{
    char uri[160];
    if (!sip_hdr_uri(h, uri, sizeof uri)) {
        return false;
    }
    const char *s = strchr(uri, ':');
    s = s ? s + 1 : uri;
    const char *e = s;
    while (*e && *e != '@' && *e != ';' && *e != '?') {
        e++;
    }
    copy_n(out, n, s, (size_t)(e - s));
    return true;
}

void sip_hdr_display(const char *h, char *out, size_t n)
{
    if (n) {
        out[0] = 0;
    }
    if (!h) {
        return;
    }
    while (*h == ' ') {
        h++;
    }
    if (*h == '"') {
        const char *e = strchr(h + 1, '"');
        if (e) {
            copy_n(out, n, h + 1, (size_t)(e - h - 1));
        }
        return;
    }
    const char *lt = strchr(h, '<');
    if (lt) {
        const char *e = lt;
        while (e > h && e[-1] == ' ') {
            e--;
        }
        copy_n(out, n, h, (size_t)(e - h));
    }
}

bool sip_cseq(const char *h, uint32_t *num, char *method, size_t n)
{
    if (!h) {
        return false;
    }
    char *end;
    *num = strtoul(h, &end, 10);
    if (end == h) {
        return false;
    }
    while (*end == ' ') {
        end++;
    }
    copy_n(method, n, end, strlen(end));
    return true;
}

static const char *find_seq(const char *buf, size_t len, const char *seq, size_t slen)
{
    for (size_t i = 0; i + slen <= len; i++) {
        if (memcmp(buf + i, seq, slen) == 0) {
            return buf + i;
        }
    }
    return NULL;
}

int sip_msg_frame(const char *buf, size_t len, size_t *skip)
{
    size_t s = 0;
    while (s < len && (buf[s] == '\r' || buf[s] == '\n')) {
        s++;
    }
    *skip = s;
    buf += s;
    len -= s;

    const char *end = find_seq(buf, len, "\r\n\r\n", 4);
    if (!end) {
        return len >= SIP_MSG_MAX ? -1 : 0;
    }
    size_t hlen = (size_t)(end - buf) + 4;
    long cl = 0;
    for (const char *p = buf; p < end;) {
        const char *eol = find_seq(p, (size_t)(end + 2 - p), "\r\n", 2);
        if (!eol) {
            break;
        }
        const char *colon = memchr(p, ':', (size_t)(eol - p));
        if (colon) {
            const char *ne = colon;
            while (ne > p && (ne[-1] == ' ' || ne[-1] == '\t')) {
                ne--;
            }
            size_t nl = (size_t)(ne - p);
            if ((nl == 14 && strncasecmp(p, "Content-Length", 14) == 0) || (nl == 1 && (*p == 'l' || *p == 'L'))) {
                cl = strtol(colon + 1, NULL, 10);
            }
        }
        p = eol + 2;
    }
    if (cl < 0 || hlen + (size_t)cl >= SIP_MSG_MAX) {
        return -1;
    }
    if (len < hlen + (size_t)cl) {
        return 0;
    }
    return (int)(hlen + (size_t)cl);
}
