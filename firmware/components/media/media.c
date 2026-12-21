// Media task: every 20 ms (paced by the sound device) it encodes one microphone frame and sends
// it as RTP, then plays one received frame from a small jitter buffer.
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "lwip/sockets.h"
#include "encoder/impl/esp_amrnb_enc.h"
#include "encoder/impl/esp_amrwb_enc.h"
#include "decoder/impl/esp_amrnb_dec.h"
#include "decoder/impl/esp_amrwb_dec.h"
#include "amr_rtp.h"
#include "audio_io.h"
#include "media.h"

static const char *TAG = "media";

typedef enum { C_NONE, C_AMRWB, C_AMRNB, C_PCMU, C_PCMA } codec_t;

#define JB_SLOTS 32      // 20 ms frames
#define JB_START 3       // frames buffered before playout starts (60 ms)
#define SLOT_BYTES 200   // one RTP payload we send / one G.711 frame we keep
#define FRAME_BYTES 160  // largest frame kept in the jitter buffer (G.711, 20 ms)

typedef struct {
    bool valid;
    uint32_t fn;         // frame number: RTP timestamp / samples per frame
    uint16_t len;        // 0 = no data (conceal)
    uint8_t data[FRAME_BYTES];
} jb_slot_t;

typedef struct {
    bool active;
    media_params_t p;
    codec_t codec;
    struct sockaddr_in remote;
    void *enc, *dec;
    uint16_t seq;
    uint32_t ts, ssrc;
    // jitter buffer
    jb_slot_t jb[JB_SLOTS];
    bool jb_started;
    uint32_t jb_next;    // frame number to play next
    int jb_count;
    int late_run;        // consecutive late frames (stream jumped back: resync)
    int16_t last[AUDIO_FRAME];  // last frame played, for concealment
    int dbg;             // packets logged
    // stats
    uint32_t tx, rx, lost, late, gaps;
    uint16_t rx_seq;     // last RTP sequence number received
    int64_t enc_us, dec_us;
    uint32_t enc_n, dec_n;
    int64_t t_stats;
} media_t;

static media_t s_m;
static int s_sock = -1;
static SemaphoreHandle_t s_lock;
static TaskHandle_t s_task;

// ---------------------------------------------------------------- G.711 (ITU-T reference algorithm)

static uint8_t lin2ulaw(int16_t pcm)
{
    const int BIAS = 0x84, CLIP = 32635;
    int sign = (pcm >> 8) & 0x80;
    int s = sign ? -pcm : pcm;
    if (s > CLIP) {
        s = CLIP;
    }
    s += BIAS;
    int exp = 7;
    for (int mask = 0x4000; (s & mask) == 0 && exp > 0; mask >>= 1) {
        exp--;
    }
    int mant = (s >> (exp + 3)) & 0x0F;
    return (uint8_t)~(sign | (exp << 4) | mant);
}

static int16_t ulaw2lin(uint8_t u)
{
    u = ~u;
    int t = ((u & 0x0F) << 3) + 0x84;
    t <<= (u & 0x70) >> 4;
    return (int16_t)((u & 0x80) ? (0x84 - t) : (t - 0x84));
}

static uint8_t lin2alaw(int16_t pcm)
{
    int sign = pcm >= 0 ? 0x80 : 0;
    int s = pcm >= 0 ? pcm : -pcm - 1;
    if (s > 32767) {
        s = 32767;
    }
    int exp, mant;
    if (s < 256) {
        exp = 0;
        mant = s >> 4;
    } else {
        exp = 1;
        while (s >= (512 << (exp - 1)) && exp < 7) {
            exp++;
        }
        mant = (s >> (exp + 3)) & 0x0F;
    }
    return (uint8_t)((sign | (exp << 4) | mant) ^ 0x55);
}

static int16_t alaw2lin(uint8_t a)
{
    a ^= 0x55;
    int t = (a & 0x0F) << 4;
    int seg = (a & 0x70) >> 4;
    if (seg == 0) {
        t += 8;
    } else {
        t = (t + 0x108) << (seg - 1);
    }
    return (int16_t)((a & 0x80) ? t : -t);
}

// 16 kHz <-> 8 kHz for the narrowband codecs (simple averaging / linear interpolation).
static void down2(const int16_t *in, int16_t *out, int n_out)
{
    for (int i = 0; i < n_out; i++) {
        out[i] = (int16_t)((in[2 * i] + in[2 * i + 1]) / 2);
    }
}

static void up2(const int16_t *in, int16_t *out, int n_in)
{
    for (int i = 0; i < n_in; i++) {
        int next = i + 1 < n_in ? in[i + 1] : in[i];
        out[2 * i] = in[i];
        out[2 * i + 1] = (int16_t)((in[i] + next) / 2);
    }
}

// ---------------------------------------------------------------- codecs

static codec_t codec_of(const char *name)
{
    if (!strcasecmp(name, "AMR-WB")) return C_AMRWB;
    if (!strcasecmp(name, "AMR")) return C_AMRNB;
    if (!strcasecmp(name, "PCMU")) return C_PCMU;
    if (!strcasecmp(name, "PCMA")) return C_PCMA;
    return C_NONE;
}

static uint32_t ts_step(codec_t c)
{
    return c == C_AMRWB ? 320 : 160;  // RTP clock 16 kHz for AMR-WB, 8 kHz otherwise
}

static const esp_amrwb_enc_bitrate_t s_wb_rates[9] = {
    ESP_AMRWB_ENC_BITRATE_MD66,   ESP_AMRWB_ENC_BITRATE_MD885,  ESP_AMRWB_ENC_BITRATE_MD1265,
    ESP_AMRWB_ENC_BITRATE_MD1425, ESP_AMRWB_ENC_BITRATE_MD1585, ESP_AMRWB_ENC_BITRATE_MD1825,
    ESP_AMRWB_ENC_BITRATE_MD1985, ESP_AMRWB_ENC_BITRATE_MD2305, ESP_AMRWB_ENC_BITRATE_MD2385};
static const esp_amrnb_enc_bitrate_t s_nb_rates[8] = {
    ESP_AMRNB_ENC_BITRATE_MR475, ESP_AMRNB_ENC_BITRATE_MR515, ESP_AMRNB_ENC_BITRATE_MR59,
    ESP_AMRNB_ENC_BITRATE_MR67,  ESP_AMRNB_ENC_BITRATE_MR74,  ESP_AMRNB_ENC_BITRATE_MR795,
    ESP_AMRNB_ENC_BITRATE_MR102, ESP_AMRNB_ENC_BITRATE_MR122};

// Mode to encode with: `want` if the far end allows it, else the highest allowed below it,
// else the lowest allowed.
static int pick_mode(uint16_t set, int want, int max)
{
    if (set == 0) {
        return want;
    }
    for (int m = want; m >= 0; m--) {
        if (set & (1u << m)) {
            return m;
        }
    }
    for (int m = want + 1; m <= max; m++) {
        if (set & (1u << m)) {
            return m;
        }
    }
    return want;
}

static bool codec_open(void)
{
    s_m.enc = s_m.dec = NULL;
    if (s_m.codec == C_AMRWB) {
        esp_amrwb_enc_config_t cfg = ESP_AMRWB_ENC_CONFIG_DEFAULT();
        cfg.bitrate_mode = s_wb_rates[pick_mode(s_m.p.mode_set, 2, 8)];  // 12.65 kbit/s unless restricted
        cfg.no_file_header = true;
        return esp_amrwb_enc_open(&cfg, sizeof cfg, &s_m.enc) == ESP_AUDIO_ERR_OK &&
               esp_amrwb_dec_open(NULL, 0, &s_m.dec) == ESP_AUDIO_ERR_OK;
    }
    if (s_m.codec == C_AMRNB) {
        esp_amrnb_enc_config_t cfg = ESP_AMRNB_ENC_CONFIG_DEFAULT();
        cfg.bitrate_mode = s_nb_rates[pick_mode(s_m.p.mode_set, 7, 7)];
        cfg.no_file_header = true;
        return esp_amrnb_enc_open(&cfg, sizeof cfg, &s_m.enc) == ESP_AUDIO_ERR_OK &&
               esp_amrnb_dec_open(NULL, 0, &s_m.dec) == ESP_AUDIO_ERR_OK;
    }
    return true;  // G.711 needs no state
}

static void codec_close(void)
{
    if (s_m.codec == C_AMRWB) {
        if (s_m.enc) esp_amrwb_enc_close(s_m.enc);
        if (s_m.dec) esp_amrwb_dec_close(s_m.dec);
    } else if (s_m.codec == C_AMRNB) {
        if (s_m.enc) esp_amrnb_enc_close(s_m.enc);
        if (s_m.dec) esp_amrnb_dec_close(s_m.dec);
    }
    s_m.enc = s_m.dec = NULL;
}

static int amr_pack(bool wb, const uint8_t *storage, size_t len, uint8_t *out, size_t n)
{
    return s_m.p.octet_align ? amr_pack_oa(wb, storage, len, out, n) : amr_pack_be(wb, storage, len, out, n);
}

// One 20 ms frame at 16 kHz -> RTP payload. Returns the payload length or -1.
static int encode(const int16_t *pcm, uint8_t *out, size_t n)
{
    int16_t nb[AUDIO_FRAME / 2];
    uint8_t storage[64];
    esp_audio_enc_in_frame_t in;
    esp_audio_enc_out_frame_t o = {.buffer = storage, .len = sizeof storage};
    esp_audio_err_t err;
    switch (s_m.codec) {
    case C_AMRWB:
        in = (esp_audio_enc_in_frame_t){.buffer = (uint8_t *)pcm, .len = AUDIO_FRAME * 2};
        err = esp_amrwb_enc_process(s_m.enc, &in, &o);
        return err == ESP_AUDIO_ERR_OK ? amr_pack(true, storage, o.encoded_bytes, out, n) : -1;
    case C_AMRNB:
        down2(pcm, nb, AUDIO_FRAME / 2);
        in = (esp_audio_enc_in_frame_t){.buffer = (uint8_t *)nb, .len = sizeof nb};
        err = esp_amrnb_enc_process(s_m.enc, &in, &o);
        return err == ESP_AUDIO_ERR_OK ? amr_pack(false, storage, o.encoded_bytes, out, n) : -1;
    case C_PCMU:
    case C_PCMA:
        down2(pcm, nb, AUDIO_FRAME / 2);
        for (int i = 0; i < AUDIO_FRAME / 2; i++) {
            out[i] = s_m.codec == C_PCMU ? lin2ulaw(nb[i]) : lin2alaw(nb[i]);
        }
        return AUDIO_FRAME / 2;
    default:
        return -1;
    }
}

static void conceal(int16_t *pcm)
{
    for (int i = 0; i < AUDIO_FRAME; i++) {
        s_m.last[i] = (int16_t)(s_m.last[i] / 2);  // repeat the last frame, fading out
    }
    memcpy(pcm, s_m.last, sizeof s_m.last);
}

// One jitter-buffer frame (AMR storage frame, or 160 G.711 bytes; NULL/0 = lost) -> 20 ms at 16 kHz.
static void decode(const uint8_t *frame, size_t len, int16_t *pcm)
{
    int16_t nb[AUDIO_FRAME / 2];
    bool wb = s_m.codec == C_AMRWB;
    if (!frame || len == 0) {
        conceal(pcm);
        return;
    }
    switch (s_m.codec) {
    case C_AMRWB:
    case C_AMRNB: {
        int16_t *dst = wb ? pcm : nb;
        esp_audio_dec_in_raw_t raw = {.buffer = (uint8_t *)frame, .len = (uint32_t)len};
        esp_audio_dec_out_frame_t o = {.buffer = (uint8_t *)dst, .len = wb ? AUDIO_FRAME * 2 : sizeof nb};
        esp_audio_dec_info_t info;
        esp_audio_err_t err = wb ? esp_amrwb_dec_decode(s_m.dec, &raw, &o, &info)
                                 : esp_amrnb_dec_decode(s_m.dec, &raw, &o, &info);
        if (err != ESP_AUDIO_ERR_OK || o.decoded_size == 0) {
            conceal(pcm);
            return;
        }
        if (!wb) {
            up2(nb, pcm, AUDIO_FRAME / 2);
        }
        break;
    }
    case C_PCMU:
    case C_PCMA:
        for (int i = 0; i < AUDIO_FRAME / 2; i++) {
            nb[i] = i < (int)len ? (s_m.codec == C_PCMU ? ulaw2lin(frame[i]) : alaw2lin(frame[i])) : 0;
        }
        up2(nb, pcm, AUDIO_FRAME / 2);
        break;
    default:
        memset(pcm, 0, AUDIO_FRAME * 2);
    }
    memcpy(s_m.last, pcm, sizeof s_m.last);
}

// ---------------------------------------------------------------- RTP + jitter buffer

static void rtp_send(const uint8_t *payload, int len)
{
    uint8_t pkt[12 + SLOT_BYTES];
    if (len <= 0 || len > SLOT_BYTES) {
        return;
    }
    pkt[0] = 0x80;
    pkt[1] = (uint8_t)(s_m.p.pt & 0x7F) | (s_m.tx == 0 ? 0x80 : 0);  // marker on the first packet
    pkt[2] = s_m.seq >> 8;
    pkt[3] = s_m.seq & 0xFF;
    pkt[4] = s_m.ts >> 24;
    pkt[5] = s_m.ts >> 16;
    pkt[6] = s_m.ts >> 8;
    pkt[7] = s_m.ts & 0xFF;
    pkt[8] = s_m.ssrc >> 24;
    pkt[9] = s_m.ssrc >> 16;
    pkt[10] = s_m.ssrc >> 8;
    pkt[11] = s_m.ssrc & 0xFF;
    memcpy(pkt + 12, payload, len);
    if (sendto(s_sock, pkt, 12 + len, 0, (struct sockaddr *)&s_m.remote, sizeof s_m.remote) > 0) {
        s_m.tx++;
    }
    s_m.seq++;
    s_m.ts += ts_step(s_m.codec);
}

static void rtp_receive_all(void)
{
    static uint8_t pkt[1500];
    for (;;) {
        int n = recv(s_sock, pkt, sizeof pkt, MSG_DONTWAIT);
        if (n < 12) {
            return;
        }
        if (!s_m.active || (pkt[0] >> 6) != 2 || (pkt[1] & 0x7F) != (s_m.p.pt & 0x7F)) {
            continue;  // not ours: telephone-event, comfort noise, or a stale stream
        }
        int hdr = 12 + 4 * (pkt[0] & 0x0F);
        if (pkt[0] & 0x10) {  // header extension
            if (n < hdr + 4) {
                continue;
            }
            hdr += 4 + 4 * ((pkt[hdr + 2] << 8) | pkt[hdr + 3]);
        }
        int plen = n - hdr;
        if ((pkt[0] & 0x20) && plen > 0) {  // padding
            plen -= pkt[n - 1];
        }
        if (plen <= 0) {
            continue;
        }
        uint16_t seq = (uint16_t)((pkt[2] << 8) | pkt[3]);
        uint32_t ts = ((uint32_t)pkt[4] << 24) | ((uint32_t)pkt[5] << 16) | ((uint32_t)pkt[6] << 8) | pkt[7];
        const uint8_t *pl = pkt + hdr;
        if (s_m.dbg < 3) {
            s_m.dbg++;
            ESP_LOGI(TAG, "rx RTP seq %u ts %lu, %d bytes: %02x %02x %02x %02x", seq, (unsigned long)ts, plen,
                     pl[0], plen > 1 ? pl[1] : 0, plen > 2 ? pl[2] : 0, plen > 3 ? pl[3] : 0);
        }
        if (s_m.rx && (int16_t)(seq - s_m.rx_seq) > 1) {
            s_m.gaps += (uint16_t)(seq - s_m.rx_seq - 1);  // never arrived (network / buffers)
        }
        if (!s_m.rx || (int16_t)(seq - s_m.rx_seq) > 0) {
            s_m.rx_seq = seq;
        }
        s_m.rx++;
        static uint8_t frames[8][AMR_STORAGE_MAX];
        int lens[8], nf;
        if (s_m.codec == C_AMRWB || s_m.codec == C_AMRNB) {
            nf = amr_split(s_m.codec == C_AMRWB, s_m.p.octet_align, pl, plen, frames, lens, 8);
        } else {
            nf = 0;  // G.711: 160-byte chunks, stored below directly
        }
        if (nf < 0) {
            continue;
        }
        int count = (s_m.codec == C_PCMU || s_m.codec == C_PCMA) ? plen / FRAME_BYTES : nf;
        uint32_t fn0 = ts / ts_step(s_m.codec);
        for (int k = 0; k < count; k++) {
            uint32_t fn = fn0 + (uint32_t)k;
            if (s_m.jb_started) {
                int32_t d = (int32_t)(fn - s_m.jb_next);
                if (d < 0) {
                    s_m.late++;
                    if (++s_m.late_run < 10) {
                        continue;
                    }
                    d = JB_SLOTS;  // stuck behind: the stream jumped back, resync below
                }
                s_m.late_run = 0;
                if (d >= JB_SLOTS) {  // far ahead (stream jumped, or we fell behind): resync
                    memset(s_m.jb, 0, sizeof s_m.jb);
                    s_m.jb_next = fn - (JB_START - 1);
                }
            }
            jb_slot_t *sl = &s_m.jb[fn % JB_SLOTS];
            sl->valid = true;
            sl->fn = fn;
            if (nf > 0) {
                sl->len = (uint16_t)lens[k];
                memcpy(sl->data, frames[k], lens[k]);
            } else {
                sl->len = FRAME_BYTES;
                memcpy(sl->data, pl + k * FRAME_BYTES, FRAME_BYTES);
            }
            if (!s_m.jb_started && ++s_m.jb_count >= JB_START) {
                s_m.jb_started = true;
                s_m.jb_next = fn - (JB_START - 1);
            }
        }
    }
}

static void play_one(int16_t *pcm)
{
    if (!s_m.jb_started) {
        memset(pcm, 0, AUDIO_FRAME * 2);
        return;
    }
    jb_slot_t *sl = &s_m.jb[s_m.jb_next % JB_SLOTS];
    int64_t t0 = esp_timer_get_time();
    if (sl->valid && sl->fn == s_m.jb_next) {
        decode(sl->data, sl->len, pcm);
        sl->valid = false;
    } else {
        s_m.lost++;
        decode(NULL, 0, pcm);
    }
    s_m.dec_us += esp_timer_get_time() - t0;
    s_m.dec_n++;
    s_m.jb_next++;
}

static void stats(void)
{
    int64_t now = esp_timer_get_time();
    if (now - s_m.t_stats < 5000000) {
        return;
    }
    s_m.t_stats = now;
    ESP_LOGI(TAG, "%s: sent %lu, received %lu (missing in sequence %lu), lost %lu, late %lu | encode %lld us, decode %lld us per 20 ms frame",
             s_m.p.codec, (unsigned long)s_m.tx, (unsigned long)s_m.rx, (unsigned long)s_m.gaps, (unsigned long)s_m.lost,
             (unsigned long)s_m.late, s_m.enc_n ? s_m.enc_us / s_m.enc_n : 0LL,
             s_m.dec_n ? s_m.dec_us / s_m.dec_n : 0LL);
    s_m.enc_us = s_m.dec_us = 0;
    s_m.enc_n = s_m.dec_n = 0;
}

// ---------------------------------------------------------------- task
// Only the media task touches the codec, the RTP state and the sound device. media_start /
// media_stop just post a request and (for stop) wait until the task has let go of everything,
// so no socket is ever closed under another task's feet.

static volatile bool s_want;          // a call wants media
static volatile uint32_t s_gen;       // bumped by every media_start
static media_params_t s_req;          // parameters of the latest media_start (under s_lock)
static SemaphoreHandle_t s_idle;      // given by the task whenever it has stopped a session

static bool session_start(uint32_t gen)
{
    memset(&s_m, 0, sizeof s_m);
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_m.p = s_req;
    xSemaphoreGive(s_lock);
    s_m.codec = codec_of(s_m.p.codec);
    s_m.remote.sin_family = AF_INET;
    s_m.remote.sin_port = htons(s_m.p.port);
    if (s_m.codec == C_NONE || !inet_aton(s_m.p.ip, &s_m.remote.sin_addr) || !codec_open()) {
        ESP_LOGE(TAG, "cannot start media: codec %s, remote %s:%u", s_m.p.codec, s_m.p.ip, s_m.p.port);
        codec_close();
        return false;
    }
    s_m.ssrc = esp_random();
    s_m.seq = (uint16_t)esp_random();
    s_m.ts = esp_random();
    s_m.t_stats = esp_timer_get_time();
    audio_io_open();
    s_m.active = true;
    ESP_LOGI(TAG, "media started: %s pt %d to %s:%u%s", s_m.p.codec, s_m.p.pt, s_m.p.ip, s_m.p.port,
             s_m.p.octet_align ? " (octet-aligned)" : "");
    (void)gen;
    return true;
}

static void session_stop(void)
{
    if (!s_m.active) {
        return;
    }
    s_m.active = false;
    codec_close();
    audio_io_close();
    ESP_LOGI(TAG, "media stopped: sent %lu, received %lu, lost %lu, stack left %u bytes", (unsigned long)s_m.tx,
             (unsigned long)s_m.rx, (unsigned long)s_m.lost, (unsigned)uxTaskGetStackHighWaterMark(NULL));
}

static void media_task(void *arg)
{
    static int16_t mic[AUDIO_FRAME], spk[AUDIO_FRAME];
    uint8_t payload[SLOT_BYTES];
    uint32_t gen = 0;
    bool failed = false;  // start failed for this gen: wait for the next request
    for (;;) {
        if (s_m.active && (!s_want || gen != s_gen)) {
            session_stop();
        }
        if (!s_m.active) {
            xSemaphoreGive(s_idle);
            if (s_want && (gen != s_gen || !failed)) {
                gen = s_gen;
                failed = !session_start(gen);
            }
            if (!s_m.active) {
                ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(100));
                rtp_receive_all();  // discard anything arriving between calls
                continue;
            }
            xSemaphoreTake(s_idle, 0);
        }
        audio_io_read(mic);  // paces the loop at 20 ms
        int64_t t0 = esp_timer_get_time();
        int len = encode(mic, payload, sizeof payload);
        s_m.enc_us += esp_timer_get_time() - t0;
        s_m.enc_n++;
        rtp_send(payload, len);
        rtp_receive_all();
        play_one(spk);
        audio_io_write(spk);
        stats();
    }
}

esp_err_t media_init(void)
{
    s_lock = xSemaphoreCreateMutex();
    s_idle = xSemaphoreCreateBinary();
    s_sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons(MEDIA_RTP_PORT), .sin_addr.s_addr = htonl(INADDR_ANY)};
    if (s_sock < 0 || bind(s_sock, (struct sockaddr *)&a, sizeof a) != 0) {
        ESP_LOGE(TAG, "cannot bind RTP port %d", MEDIA_RTP_PORT);
        return ESP_FAIL;
    }
    // Codec work needs a big stack; pinned to core 1, away from Wi-Fi and SIP.
    BaseType_t ok = xTaskCreatePinnedToCore(media_task, "media", 24 * 1024, NULL, 10, &s_task, 1);
    return ok == pdPASS ? ESP_OK : ESP_ERR_NO_MEM;
}

void media_start(const media_params_t *p)
{
    if (!s_task) {
        return;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_req = *p;
    xSemaphoreGive(s_lock);
    s_gen++;
    s_want = true;
    xTaskNotifyGive(s_task);
}

void media_stop(void)
{
    if (!s_task || !s_want) {
        return;
    }
    s_want = false;
    xSemaphoreTake(s_idle, 0);  // forget an old "idle"; wait for the task to confirm this stop
    xTaskNotifyGive(s_task);
    if (xSemaphoreTake(s_idle, pdMS_TO_TICKS(1000)) != pdTRUE) {
        ESP_LOGW(TAG, "media task slow to stop");
    }
}
