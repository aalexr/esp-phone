#include <string.h>
#include "uac_desc.h"

#define DESC_INTERFACE 0x04
#define DESC_ENDPOINT 0x05
#define DESC_CS_INTERFACE 0x24
#define CLASS_AUDIO 0x01
#define CLASS_HID 0x03
#define SUB_CONTROL 0x01
#define SUB_STREAMING 0x02
#define AC_HEADER 0x01
#define AS_FORMAT_TYPE 0x02
#define FORMAT_TYPE_I 0x01

static uint32_t u24(const uint8_t *p)
{
    return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16;
}

void uac_parse(const uint8_t *d, size_t len, uac_info_t *out)
{
    memset(out, 0, sizeof *out);
    out->ctrl_iface = -1;
    uint8_t cls = 0, sub = 0, num = 0, alt = 0;
    uac_stream_t *cur = NULL;  // the stream whose format was seen in this alternate setting
    for (size_t off = 0; off + 2 <= len;) {
        uint8_t bl = d[off], type = d[off + 1];
        if (bl < 2 || off + bl > len) {
            break;  // malformed: stop rather than read past the end
        }
        const uint8_t *p = d + off;
        if (type == DESC_INTERFACE && bl >= 9) {
            num = p[2];
            alt = p[3];
            cls = p[5];
            sub = p[6];
            cur = NULL;
            if (cls == CLASS_HID) {
                out->hid = true;
            } else if (cls == CLASS_AUDIO && sub == SUB_CONTROL) {
                out->ctrl_iface = num;
                if (p[7] == 0x20) {
                    out->adc = 0x0200;  // UAC 2.0 says so in bInterfaceProtocol
                }
            }
        } else if (type == DESC_CS_INTERFACE && cls == CLASS_AUDIO && bl >= 3) {
            if (sub == SUB_CONTROL && p[2] == AC_HEADER && bl >= 5 && !out->adc) {
                out->adc = p[3] | p[4] << 8;
            } else if (sub == SUB_STREAMING && p[2] == AS_FORMAT_TYPE && bl >= 8 && p[3] == FORMAT_TYPE_I &&
                       out->n < UAC_MAX_STREAMS) {
                cur = &out->s[out->n++];
                cur->iface = num;
                cur->alt = alt;
                cur->channels = p[4];
                cur->bytes = p[5];
                cur->bits = p[6];
                int n = p[7];
                if (n == 0 && bl >= 14) {  // continuous range: lower, upper
                    cur->continuous = true;
                    cur->rates[0] = u24(p + 8);
                    cur->rates[1] = u24(p + 11);
                    cur->n_rates = 2;
                } else {
                    for (int i = 0; i < n && i < UAC_MAX_RATES && 8 + 3 * i + 3 <= bl; i++) {
                        cur->rates[cur->n_rates++] = u24(p + 8 + 3 * i);
                    }
                }
            }
        } else if (type == DESC_ENDPOINT && bl >= 7 && cur && (p[3] & 0x03) == 0x01) {  // isochronous
            cur->ep = p[2];
            cur->in = p[2] & 0x80;
            cur->mps = (p[4] | p[5] << 8) & 0x7ff;
        }
        off += bl;
    }
}

bool uac_has_rate(const uac_stream_t *s, uint32_t rate)
{
    if (s->continuous) {
        return rate >= s->rates[0] && rate <= s->rates[1];
    }
    for (int i = 0; i < s->n_rates; i++) {
        if (s->rates[i] == rate) {
            return true;
        }
    }
    return false;
}

const uac_stream_t *uac_pick(const uac_info_t *u, bool in, uint32_t rate)
{
    const uac_stream_t *best = NULL;
    for (int i = 0; i < u->n; i++) {
        const uac_stream_t *s = &u->s[i];
        if (!s->ep || s->in != in || s->bits != 16 || s->bytes != 2 || !uac_has_rate(s, rate)) {
            continue;
        }
        if (!best || (s->channels < best->channels && s->channels >= 1)) {
            best = s;  // fewer channels is less to move; 1 for the mic, 1 or 2 for the speaker
        }
    }
    return best;
}

unsigned uac_frame_bytes(const uac_stream_t *s, uint32_t rate)
{
    return (rate / 1000 + 1) * s->channels * s->bytes;
}
