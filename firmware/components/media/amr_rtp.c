#include <string.h>
#include "amr_rtp.h"

// RFC 4867 / TS 26.201 frame sizes in bits; 14 = speech lost, 15 = no data.
static const int16_t s_wb_bits[16] = {132, 177, 253, 285, 317, 365, 397, 461, 477, 40, -1, -1, -1, -1, 0, 0};
static const int16_t s_nb_bits[16] = {95, 103, 118, 134, 148, 159, 204, 244, 39, -1, -1, -1, -1, -1, -1, 0};

int amr_frame_bits(bool wb, int ft)
{
    if (ft < 0 || ft > 15) {
        return -1;
    }
    return wb ? s_wb_bits[ft] : s_nb_bits[ft];
}

typedef struct {
    uint8_t *buf;
    size_t cap;
    size_t bit;
} bw_t;

static bool put_bits(bw_t *w, uint32_t v, int nbits)
{
    for (int i = nbits - 1; i >= 0; i--) {
        size_t byte = w->bit >> 3;
        if (byte >= w->cap) {
            return false;
        }
        if (((w->bit) & 7) == 0) {
            w->buf[byte] = 0;
        }
        if ((v >> i) & 1) {
            w->buf[byte] |= 0x80 >> (w->bit & 7);
        }
        w->bit++;
    }
    return true;
}

static int get_bit(const uint8_t *p, size_t len, size_t bit)
{
    if ((bit >> 3) >= len) {
        return -1;
    }
    return (p[bit >> 3] >> (7 - (bit & 7))) & 1;
}

static int get_bits(const uint8_t *p, size_t len, size_t *bit, int nbits)
{
    int v = 0;
    for (int i = 0; i < nbits; i++) {
        int b = get_bit(p, len, (*bit)++);
        if (b < 0) {
            return -1;
        }
        v = (v << 1) | b;
    }
    return v;
}

int amr_pack_be(bool wb, const uint8_t *storage, size_t len, uint8_t *out, size_t n)
{
    if (len < 1) {
        return -1;
    }
    int ft = (storage[0] >> 3) & 15;
    int q = (storage[0] >> 2) & 1;
    int bits = amr_frame_bits(wb, ft);
    if (bits < 0 || len < 1 + (size_t)((bits + 7) / 8)) {
        return -1;
    }
    bw_t w = {.buf = out, .cap = n};
    if (!put_bits(&w, 15, 4) || !put_bits(&w, 0, 1) || !put_bits(&w, ft, 4) || !put_bits(&w, q, 1)) {
        return -1;
    }
    for (int i = 0; i < bits; i++) {
        if (!put_bits(&w, get_bit(storage + 1, len - 1, i), 1)) {
            return -1;
        }
    }
    return (int)((w.bit + 7) / 8);
}

int amr_unpack_be(bool wb, const uint8_t *payload, size_t len, uint8_t *out, size_t n)
{
    size_t bit = 4;  // skip CMR
    int ft, q, f;
    // ToC: only the first frame is used; skip the ToC entries of any further frames.
    f = get_bits(payload, len, &bit, 1);
    ft = get_bits(payload, len, &bit, 4);
    q = get_bits(payload, len, &bit, 1);
    if (f < 0 || ft < 0 || q < 0) {
        return -1;
    }
    for (int more = f; more == 1;) {
        more = get_bits(payload, len, &bit, 1);
        if (more < 0 || get_bits(payload, len, &bit, 5) < 0) {
            return -1;
        }
    }
    int bits = amr_frame_bits(wb, ft);
    if (bits < 0) {
        return -1;
    }
    if (bits == 0) {
        return 0;  // NO_DATA / speech lost
    }
    size_t bytes = 1 + (size_t)(bits + 7) / 8;
    if (bytes > n) {
        return -1;
    }
    memset(out, 0, bytes);
    out[0] = (uint8_t)((ft << 3) | (q << 2));
    for (int i = 0; i < bits; i++) {
        int b = get_bit(payload, len, bit++);
        if (b < 0) {
            return -1;
        }
        if (b) {
            out[1 + (i >> 3)] |= 0x80 >> (i & 7);
        }
    }
    return (int)bytes;
}

int amr_pack_oa(bool wb, const uint8_t *storage, size_t len, uint8_t *out, size_t n)
{
    if (len < 1) {
        return -1;
    }
    int bits = amr_frame_bits(wb, (storage[0] >> 3) & 15);
    size_t bytes = 1 + (size_t)((bits + 7) / 8);
    if (bits < 0 || len < bytes || n < bytes + 1) {
        return -1;
    }
    out[0] = 0xF0;                             // CMR 15: no mode request
    out[1] = storage[0] & 0x7C;                // F=0, FT, Q
    memcpy(out + 2, storage + 1, bytes - 1);
    return (int)bytes + 1;
}

int amr_unpack_oa(bool wb, const uint8_t *payload, size_t len, uint8_t *out, size_t n)
{
    size_t toc = 1;
    while (toc < len && (payload[toc] & 0x80)) {  // skip ToC entries of further frames
        toc++;
    }
    if (toc >= len) {
        return -1;
    }
    size_t ntoc = toc;  // index of the last ToC entry; frames start after it
    int ft = (payload[1] >> 3) & 15;
    int bits = amr_frame_bits(wb, ft);
    if (bits < 0) {
        return -1;
    }
    if (bits == 0) {
        return 0;
    }
    size_t bytes = 1 + (size_t)((bits + 7) / 8);
    if (bytes > n || ntoc + bytes > len) {
        return -1;
    }
    out[0] = payload[1] & 0x7C;
    memcpy(out + 1, payload + ntoc + 1, bytes - 1);
    return (int)bytes;
}

int amr_split(bool wb, bool octet_align, const uint8_t *payload, size_t len, uint8_t out[][AMR_STORAGE_MAX],
              int *lens, int max)
{
    int ft[16], q[16], n = 0;
    size_t bit = 0;
    if (octet_align) {
        size_t i = 1;  // CMR byte
        for (bool more = true; more; i++) {
            if (i >= len || n >= 16) {
                return -1;
            }
            more = payload[i] & 0x80;
            ft[n] = (payload[i] >> 3) & 15;
            q[n++] = (payload[i] >> 2) & 1;
        }
        bit = i * 8;
    } else {
        bit = 4;
        for (int more = 1; more == 1;) {
            if (n >= 16) {
                return -1;
            }
            more = get_bits(payload, len, &bit, 1);
            ft[n] = get_bits(payload, len, &bit, 4);
            q[n] = get_bits(payload, len, &bit, 1);
            if (more < 0 || ft[n] < 0 || q[n] < 0) {
                return -1;
            }
            n++;
        }
    }
    int count = 0;
    for (int f = 0; f < n; f++) {
        int bits = amr_frame_bits(wb, ft[f]);
        if (bits < 0) {
            return -1;
        }
        size_t bytes = 1 + (size_t)(bits + 7) / 8;
        if (count < max) {
            lens[count] = 0;
            if (bits > 0 && bytes <= AMR_STORAGE_MAX) {
                memset(out[count], 0, bytes);
                out[count][0] = (uint8_t)((ft[f] << 3) | (q[f] << 2));
                for (int i = 0; i < bits; i++) {
                    int b = get_bit(payload, len, bit + i);
                    if (b < 0) {
                        return -1;
                    }
                    if (b) {
                        out[count][1 + (i >> 3)] |= 0x80 >> (i & 7);
                    }
                }
                lens[count] = (int)bytes;
            }
            count++;
        }
        bit += octet_align ? (size_t)(bytes - 1) * 8 : (size_t)bits;
    }
    return count;
}
