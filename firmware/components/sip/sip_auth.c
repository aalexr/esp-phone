#include <stdio.h>
#include <string.h>
#include <strings.h>
#include "esp_random.h"
#include "esp_rom_md5.h"
#include "sip_auth.h"

static void md5_hex(const char *s, char out[33])
{
    md5_context_t ctx;
    uint8_t d[ESP_ROM_MD5_DIGEST_LEN];
    esp_rom_md5_init(&ctx);
    esp_rom_md5_update(&ctx, s, strlen(s));
    esp_rom_md5_final(d, &ctx);
    for (int i = 0; i < ESP_ROM_MD5_DIGEST_LEN; i++) {
        sprintf(out + 2 * i, "%02x", d[i]);
    }
}

// name=value or name="value" from a comma separated challenge.
static bool chal_param(const char *h, const char *name, char *out, size_t n)
{
    const char *p = h;
    if (strncasecmp(p, "Digest", 6) == 0) {
        p += 6;
    }
    size_t nl = strlen(name);
    while (*p) {
        while (*p == ' ' || *p == ',' || *p == '\t') {
            p++;
        }
        const char *eq = strchr(p, '=');
        if (!eq) {
            return false;
        }
        const char *ne = eq;
        while (ne > p && ne[-1] == ' ') {
            ne--;
        }
        const char *v = eq + 1;
        while (*v == ' ') {
            v++;
        }
        const char *ve;
        bool quoted = *v == '"';
        if (quoted) {
            v++;
            ve = strchr(v, '"');
            if (!ve) {
                return false;
            }
        } else {
            ve = v;
            while (*ve && *ve != ',') {
                ve++;
            }
        }
        if ((size_t)(ne - p) == nl && strncasecmp(p, name, nl) == 0) {
            size_t len = (size_t)(ve - v);
            if (len >= n) {
                return false;
            }
            memcpy(out, v, len);
            out[len] = 0;
            return true;
        }
        p = quoted ? ve + 1 : ve;
    }
    return false;
}

static bool has_token(const char *list, const char *tok)
{
    size_t tl = strlen(tok);
    for (const char *p = list; *p;) {
        while (*p == ' ' || *p == ',') {
            p++;
        }
        const char *e = p;
        while (*e && *e != ',' && *e != ' ') {
            e++;
        }
        if ((size_t)(e - p) == tl && strncasecmp(p, tok, tl) == 0) {
            return true;
        }
        p = e;
    }
    return false;
}

bool sip_digest_response(const char *challenge, const char *method, const char *uri,
                         const char *user, const char *password, uint32_t nc,
                         char *out, size_t n)
{
    char realm[96], nonce[160], opaque[160] = "", qop[48] = "", alg[24] = "MD5";
    if (!challenge || strncasecmp(challenge, "Digest", 6) != 0) {
        return false;
    }
    if (!chal_param(challenge, "realm", realm, sizeof realm) ||
        !chal_param(challenge, "nonce", nonce, sizeof nonce)) {
        return false;
    }
    chal_param(challenge, "opaque", opaque, sizeof opaque);
    chal_param(challenge, "qop", qop, sizeof qop);
    chal_param(challenge, "algorithm", alg, sizeof alg);
    if (strcasecmp(alg, "MD5") != 0) {
        return false;
    }
    bool use_qop = has_token(qop, "auth");

    char tmp[512], ha1[33], ha2[33], resp[33], cnonce[17], ncs[9];
    snprintf(tmp, sizeof tmp, "%s:%s:%s", user, realm, password);
    md5_hex(tmp, ha1);
    snprintf(tmp, sizeof tmp, "%s:%s", method, uri);
    md5_hex(tmp, ha2);
    snprintf(cnonce, sizeof cnonce, "%08lx%08lx", (unsigned long)esp_random(), (unsigned long)esp_random());
    snprintf(ncs, sizeof ncs, "%08lx", (unsigned long)nc);
    if (use_qop) {
        snprintf(tmp, sizeof tmp, "%s:%s:%s:%s:auth:%s", ha1, nonce, ncs, cnonce, ha2);
    } else {
        snprintf(tmp, sizeof tmp, "%s:%s:%s", ha1, nonce, ha2);
    }
    md5_hex(tmp, resp);

    int len = snprintf(out, n,
                       "Digest username=\"%s\", realm=\"%s\", nonce=\"%s\", uri=\"%s\", "
                       "response=\"%s\", algorithm=MD5",
                       user, realm, nonce, uri, resp);
    if (len > 0 && (size_t)len < n && opaque[0]) {
        len += snprintf(out + len, n - len, ", opaque=\"%s\"", opaque);
    }
    if (len > 0 && (size_t)len < n && use_qop) {
        len += snprintf(out + len, n - len, ", qop=auth, nc=%s, cnonce=\"%s\"", ncs, cnonce);
    }
    return len > 0 && (size_t)len < n;
}
