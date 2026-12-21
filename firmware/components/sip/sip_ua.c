// One-line SIP user agent. Everything runs in one task: the transport, the client transactions
// (with UDP retransmission), the registration and one dialog.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "sdkconfig.h"
#include "lwip/netdb.h"
#include "lwip/sockets.h"
#include "media.h"
#include "sip_auth.h"
#include "sip_msg.h"
#include "sip_sdp.h"
#include "sip_ua.h"

static const char *TAG = "sip";

#define UA_NAME "esp-phone/0.1"
#define ALLOW "INVITE, ACK, CANCEL, BYE, OPTIONS, INFO, MESSAGE, NOTIFY, UPDATE"
#define RTP_PORT MEDIA_RTP_PORT
#define T1_MS 500
#define T2_MS 4000
#define TX_TIMEOUT_MS 32000
#define REG_RETRY_MS 30000
#define RECONNECT_MS 5000
#define KEEPALIVE_MS 30000
#define N_CTX 4

// ---------------------------------------------------------------- state

typedef enum { CS_IDLE, CS_OUT_CALLING, CS_OUT_RINGING, CS_IN_RINGING, CS_ACTIVE, CS_TERMINATING } call_state_t;

// A client transaction, kept as a recipe so it can be resent (UDP) or rebuilt with credentials.
typedef struct {
    bool used;
    bool auth_tried;
    bool got_provisional;
    char method[12];
    char branch[32];
    uint32_t cseq;
    int64_t t_start, t_next;
    int interval;
    char ruri[128];
    char from[192];
    char to[192];
    char call_id[64];
    char extra[320];
    char auth[640];
    char ctype[32];
    char body[1024];
} ctx_t;

typedef struct {
    call_state_t st;
    bool incoming;
    bool cancel_pending;
    char call_id[64];
    char ltag[16];
    char local[192];   // our From (UAC) / To (UAS) value, with tag
    char remote[192];  // their side, with tag once known
    char target[128];  // remote Contact URI
    char routes[384];  // prebuilt "Route: ...\r\n" lines
    uint32_t cseq;     // our in-dialog CSeq
    uint32_t inv_cseq; // CSeq of the INVITE we sent (for the 2xx ACK)
    ctx_t *inv;        // our INVITE transaction
    char peer[48];
    char codec[16];
    char sdp[1024];    // our current SDP (answer for incoming calls)
    uint32_t sdp_sess, sdp_ver;
    sdp_media_t offer;  // incoming call: the caller's SDP, for the media once we answer
    int offer_fmt;
    bool wait_ack;     // UAS: 200 OK sent, ACK not yet seen
    int64_t t_200, t_200_start;
    int iv_200;
    int64_t t_term;
} dialog_t;

typedef struct {
    char op;  // 'C' call, 'A' answer, 'H' hangup, 'D' dtmf, 'R' reconfigure
    char arg[40];
    sip_config_t *cfg;  // 'R': heap copy, freed by the SIP task
} cmd_t;

static sip_config_t s_cfg;
static sip_event_cb_t s_cb;
static QueueHandle_t s_cmdq;

static int s_sock = -1;
static char s_lip[16];
static uint16_t s_lport;
static char s_contact[128];
// Our address as the server sees it (Via received/rport). Behind NAT it differs from s_lip:s_lport,
// and the Contact must carry it, or requests to us (BYE, incoming INVITE) go to a private address.
static char s_pub_ip[16];
static uint16_t s_pub_port;
static char s_old_contact[128];  // private Contact to remove from the registrar (expires=0)
static int64_t s_next_connect;
static int64_t s_last_tx;
static char s_rx[2 * SIP_MSG_MAX];
static size_t s_rx_len;
static char s_tx[SIP_MSG_MAX + 1024];

static ctx_t s_ctx[N_CTX];
static ctx_t s_ack;  // scratch for ACKs (no transaction)

static bool s_registered;
static ctx_t *s_reg;
static int64_t s_reg_next;
static uint32_t s_reg_cseq;
static char s_reg_callid[48];
static char s_reg_tag[16];
static uint32_t s_nc;

static dialog_t s_dlg;
static sip_msg_t s_rxmsg;
static sip_msg_t s_invmsg;  // the incoming INVITE we are answering

static int64_t now_ms(void)
{
    return esp_timer_get_time() / 1000;
}

static const char *transport_name(void)
{
    return s_cfg.tcp ? "TCP" : "UDP";
}

static void rand_hex(char *out, int digits)
{
    static const char hex[] = "0123456789abcdef";
    for (int i = 0; i < digits; i++) {
        out[i] = hex[esp_random() & 15];
    }
    out[digits] = 0;
}

static void emit(sip_ev_type_t type, int code, const char *peer, const char *text)
{
    sip_event_t ev = {.type = type, .registered = s_registered, .code = code};
    if (peer) {
        snprintf(ev.peer, sizeof ev.peer, "%s", peer);
    }
    if (type == SIP_EV_ANSWERED) {
        snprintf(ev.codec, sizeof ev.codec, "%s", s_dlg.codec);
    }
    if (text) {
        snprintf(ev.text, sizeof ev.text, "%s", text);
    }
    if (s_cb) {
        s_cb(&ev);
    }
}

// ---------------------------------------------------------------- transport

static void log_msg(bool out, const char *buf, int len)
{
#if CONFIG_PHONE_SIP_TRACE
    printf("\n%s %d bytes\n%.*s\n", out ? "------------ sent" : "------------ received", len, len, buf);
#else
    const char *eol = memchr(buf, '\r', len);
    int fl = eol ? (int)(eol - buf) : len;
    ESP_LOGI(TAG, "%s %.*s", out ? "-->" : "<--", fl, buf);
#endif
}

static void transport_close(void);

static bool transmit(const char *buf, int len)
{
    if (s_sock < 0) {
        return false;
    }
    int off = 0;
    while (off < len) {
        int n = send(s_sock, buf + off, len - off, 0);
        if (n <= 0) {
            ESP_LOGW(TAG, "send failed: errno %d", errno);
            transport_close();
            return false;
        }
        off += n;
    }
    s_last_tx = now_ms();
    if (len > 4) {
        log_msg(true, buf, len);
    }
    return true;
}

static bool transport_open(void)
{
    struct addrinfo hints = {.ai_family = AF_INET, .ai_socktype = s_cfg.tcp ? SOCK_STREAM : SOCK_DGRAM};
    struct addrinfo *res = NULL;
    char port[8];
    snprintf(port, sizeof port, "%u", s_cfg.port);
    if (getaddrinfo(s_cfg.server, port, &hints, &res) != 0 || !res) {
        ESP_LOGW(TAG, "cannot resolve %s", s_cfg.server);
        return false;
    }
    int fd = socket(AF_INET, hints.ai_socktype, s_cfg.tcp ? IPPROTO_TCP : IPPROTO_UDP);
    if (fd < 0) {
        freeaddrinfo(res);
        return false;
    }
    if (connect(fd, res->ai_addr, res->ai_addrlen) != 0) {
        ESP_LOGW(TAG, "connect %s:%s/%s failed: errno %d", s_cfg.server, port, transport_name(), errno);
        freeaddrinfo(res);
        close(fd);
        return false;
    }
    freeaddrinfo(res);
    if (s_cfg.tcp) {
        int one = 1;
        setsockopt(fd, SOL_SOCKET, SO_KEEPALIVE, &one, sizeof one);
        setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
    }
    struct sockaddr_in local;
    socklen_t sl = sizeof local;
    getsockname(fd, (struct sockaddr *)&local, &sl);
    inet_ntoa_r(local.sin_addr, s_lip, sizeof s_lip);
    s_lport = ntohs(local.sin_port);
    snprintf(s_contact, sizeof s_contact, "<sip:%s@%s:%u;transport=%s>", s_cfg.user, s_lip, s_lport,
             s_cfg.tcp ? "tcp" : "udp");
    s_pub_ip[0] = 0;
    s_pub_port = 0;
    s_old_contact[0] = 0;
    s_sock = fd;
    s_rx_len = 0;
    s_last_tx = now_ms();
    ESP_LOGI(TAG, "connected to %s:%s/%s from %s:%u", s_cfg.server, port, transport_name(), s_lip, s_lport);
    return true;
}

static void transport_close(void)
{
    if (s_sock < 0) {
        return;
    }
    close(s_sock);
    s_sock = -1;
    s_next_connect = now_ms() + RECONNECT_MS;
    memset(s_ctx, 0, sizeof s_ctx);
    s_reg = NULL;
    s_reg_next = 0;
    bool was_registered = s_registered;
    s_registered = false;
    if (s_dlg.st != CS_IDLE) {
        bool tell = s_dlg.st != CS_TERMINATING;
        memset(&s_dlg, 0, sizeof s_dlg);
        if (tell) {
            emit(SIP_EV_ENDED, 503, NULL, NULL);
        }
    }
    if (was_registered) {
        emit(SIP_EV_REG, 503, NULL, NULL);
    }
    ESP_LOGW(TAG, "connection closed, retrying in %d s", RECONNECT_MS / 1000);
}

// ---------------------------------------------------------------- requests

static ctx_t *ctx_new(const char *method)
{
    for (int i = 0; i < N_CTX; i++) {
        ctx_t *c = &s_ctx[i];
        if (!c->used) {
            memset(c, 0, sizeof *c);
            c->used = true;
            snprintf(c->method, sizeof c->method, "%s", method);
            strcpy(c->branch, "z9hG4bK");
            rand_hex(c->branch + 7, 16);
            c->t_start = now_ms();
            c->interval = T1_MS;
            c->t_next = c->t_start + T1_MS;
            return c;
        }
    }
    ESP_LOGE(TAG, "no free transaction for %s", method);
    return NULL;
}

static void ctx_free(ctx_t *c)
{
    if (c == s_reg) {
        s_reg = NULL;
    }
    if (c == s_dlg.inv) {
        s_dlg.inv = NULL;
    }
    c->used = false;
}

static bool send_request(const ctx_t *c)
{
    int len = snprintf(s_tx, sizeof s_tx,
                       "%s %s SIP/2.0\r\n"
                       "Via: SIP/2.0/%s %s:%u;branch=%s;rport\r\n"
                       "Max-Forwards: 70\r\n"
                       "From: %s\r\n"
                       "To: %s\r\n"
                       "Call-ID: %s\r\n"
                       "CSeq: %lu %s\r\n"
                       "%s%s"
                       "User-Agent: " UA_NAME "\r\n",
                       c->method, c->ruri, transport_name(), s_lip, s_lport, c->branch, c->from, c->to,
                       c->call_id, (unsigned long)c->cseq, c->method, c->auth, c->extra);
    if (len > 0 && (size_t)len < sizeof s_tx) {
        if (c->body[0]) {
            len += snprintf(s_tx + len, sizeof s_tx - len, "Content-Type: %s\r\nContent-Length: %d\r\n\r\n%s",
                            c->ctype, (int)strlen(c->body), c->body);
        } else {
            len += snprintf(s_tx + len, sizeof s_tx - len, "Content-Length: 0\r\n\r\n");
        }
    }
    if (len <= 0 || (size_t)len >= sizeof s_tx) {
        ESP_LOGE(TAG, "%s too large", c->method);
        return false;
    }
    return transmit(s_tx, len);
}

static void send_register(void)
{
    ctx_t *c = ctx_new("REGISTER");
    if (!c) {
        return;
    }
    snprintf(c->ruri, sizeof c->ruri, "sip:%s", s_cfg.domain);
    snprintf(c->from, sizeof c->from, "<sip:%s@%s>;tag=%s", s_cfg.user, s_cfg.domain, s_reg_tag);
    snprintf(c->to, sizeof c->to, "<sip:%s@%s>", s_cfg.user, s_cfg.domain);
    snprintf(c->call_id, sizeof c->call_id, "%s", s_reg_callid);
    if (s_old_contact[0]) {
        // Replace the private binding learned before NAT detection.
        snprintf(c->extra, sizeof c->extra, "Contact: %s;expires=%d, %s;expires=0\r\nAllow: " ALLOW "\r\n",
                 s_contact, s_cfg.expires, s_old_contact);
        s_old_contact[0] = 0;
    } else {
        snprintf(c->extra, sizeof c->extra, "Contact: %s\r\nExpires: %d\r\nAllow: " ALLOW "\r\n", s_contact,
                 s_cfg.expires);
    }
    c->cseq = ++s_reg_cseq;
    s_reg = c;
    send_request(c);
}

// ACK for a non-2xx final response: same branch and Request-URI as the INVITE.
static void send_ack_non2xx(const ctx_t *inv, const sip_msg_t *resp)
{
    memset(&s_ack, 0, sizeof s_ack);
    strcpy(s_ack.method, "ACK");
    strcpy(s_ack.branch, inv->branch);
    strcpy(s_ack.ruri, inv->ruri);
    strcpy(s_ack.from, inv->from);
    snprintf(s_ack.to, sizeof s_ack.to, "%s", sip_msg_hdr(resp, "To") ? sip_msg_hdr(resp, "To") : inv->to);
    strcpy(s_ack.call_id, inv->call_id);
    s_ack.cseq = inv->cseq;
    send_request(&s_ack);
}

// ACK for a 2xx: its own transaction, sent to the remote target through the route set.
static void send_ack_2xx(void)
{
    memset(&s_ack, 0, sizeof s_ack);
    strcpy(s_ack.method, "ACK");
    strcpy(s_ack.branch, "z9hG4bK");
    rand_hex(s_ack.branch + 7, 16);
    strcpy(s_ack.ruri, s_dlg.target);
    strcpy(s_ack.from, s_dlg.local);
    strcpy(s_ack.to, s_dlg.remote);
    strcpy(s_ack.call_id, s_dlg.call_id);
    snprintf(s_ack.extra, sizeof s_ack.extra, "%s", s_dlg.routes);
    s_ack.cseq = s_dlg.inv_cseq;
    send_request(&s_ack);
}

static ctx_t *send_in_dialog(const char *method, const char *ctype, const char *body)
{
    ctx_t *c = ctx_new(method);
    if (!c) {
        return NULL;
    }
    strcpy(c->ruri, s_dlg.target);
    strcpy(c->from, s_dlg.local);
    strcpy(c->to, s_dlg.remote);
    strcpy(c->call_id, s_dlg.call_id);
    snprintf(c->extra, sizeof c->extra, "%s", s_dlg.routes);
    c->cseq = ++s_dlg.cseq;
    if (body) {
        snprintf(c->ctype, sizeof c->ctype, "%s", ctype);
        snprintf(c->body, sizeof c->body, "%s", body);
    }
    send_request(c);
    return c;
}

static void send_cancel(void)
{
    ctx_t *inv = s_dlg.inv;
    if (!inv) {
        return;
    }
    ctx_t *c = ctx_new("CANCEL");
    if (!c) {
        return;
    }
    strcpy(c->branch, inv->branch);
    strcpy(c->ruri, inv->ruri);
    strcpy(c->from, inv->from);
    strcpy(c->to, inv->to);
    strcpy(c->call_id, inv->call_id);
    c->cseq = inv->cseq;
    s_dlg.cancel_pending = false;
    send_request(c);
}

// ---------------------------------------------------------------- responses we send

static void send_response(const sip_msg_t *req, int code, const char *reason, const char *to_tag,
                          const char *extra, const char *ctype, const char *body)
{
    int len = snprintf(s_tx, sizeof s_tx, "SIP/2.0 %d %s\r\n", code, reason);
    for (int i = 0; i < req->n_hdrs && len > 0 && (size_t)len < sizeof s_tx; i++) {
        const char *name = req->hdrs[i].name;
        const char *v = req->hdrs[i].value;
        if (!strcasecmp(name, "Via") || !strcasecmp(name, "v") || !strcasecmp(name, "From") ||
            !strcasecmp(name, "f") || !strcasecmp(name, "Call-ID") || !strcasecmp(name, "i") ||
            !strcasecmp(name, "CSeq") || !strcasecmp(name, "Record-Route")) {
            len += snprintf(s_tx + len, sizeof s_tx - len, "%s: %s\r\n", name, v);
        } else if (!strcasecmp(name, "To") || !strcasecmp(name, "t")) {
            char tmp[8];
            bool tagged = sip_hdr_param(v, "tag", tmp, sizeof tmp);
            if (!tagged && to_tag && code > 100) {
                len += snprintf(s_tx + len, sizeof s_tx - len, "To: %s;tag=%s\r\n", v, to_tag);
            } else {
                len += snprintf(s_tx + len, sizeof s_tx - len, "To: %s\r\n", v);
            }
        }
    }
    if (len > 0 && (size_t)len < sizeof s_tx) {
        len += snprintf(s_tx + len, sizeof s_tx - len, "%sUser-Agent: " UA_NAME "\r\n", extra ? extra : "");
    }
    if (len > 0 && (size_t)len < sizeof s_tx) {
        if (body && body[0]) {
            len += snprintf(s_tx + len, sizeof s_tx - len, "Content-Type: %s\r\nContent-Length: %d\r\n\r\n%s",
                            ctype, (int)strlen(body), body);
        } else {
            len += snprintf(s_tx + len, sizeof s_tx - len, "Content-Length: 0\r\n\r\n");
        }
    }
    if (len <= 0 || (size_t)len >= sizeof s_tx) {
        ESP_LOGE(TAG, "response %d too large", code);
        return;
    }
    transmit(s_tx, len);
}

static void send_invite_200(void)
{
    char extra[200];
    snprintf(extra, sizeof extra, "Contact: %s\r\nAllow: " ALLOW "\r\n", s_contact);
    send_response(&s_invmsg, 200, "OK", s_dlg.ltag, extra, "application/sdp", s_dlg.sdp);
}

// ---------------------------------------------------------------- dialog helpers

// Address for RTP in our SDP. Behind NAT (QEMU) it is the address the server sees, where
// RTP_PORT is forwarded to us; on Wi-Fi it is our own.
static const char *media_ip(void)
{
    return s_pub_ip[0] ? s_pub_ip : s_lip;
}

static void start_media(const sdp_media_t *sdp, const sdp_fmt_t *f)
{
    media_params_t p = {.port = sdp->port, .pt = f->pt, .octet_align = f->octet_align, .mode_set = f->mode_set};
    snprintf(p.ip, sizeof p.ip, "%s", sdp->ip);
    snprintf(p.codec, sizeof p.codec, "%s", f->name);
    media_start(&p);
}

static void dialog_end(int code, bool tell)
{
    ESP_LOGI(TAG, "call ended (%d)", code);
    media_stop();
    if (s_dlg.inv) {
        ctx_free(s_dlg.inv);
    }
    memset(&s_dlg, 0, sizeof s_dlg);
    if (tell) {
        emit(SIP_EV_ENDED, code, NULL, NULL);
    }
}

static void build_routes(const sip_msg_t *m, bool reverse)
{
    const char *rr[8];
    int n = sip_msg_hdr_all(m, "Record-Route", rr, 8);
    int len = 0;
    s_dlg.routes[0] = 0;
    for (int i = 0; i < n; i++) {
        const char *r = rr[reverse ? n - 1 - i : i];
        int w = snprintf(s_dlg.routes + len, sizeof s_dlg.routes - len, "Route: %s\r\n", r);
        if (w < 0 || (size_t)(len + w) >= sizeof s_dlg.routes) {
            s_dlg.routes[len] = 0;
            break;
        }
        len += w;
    }
}

static void peer_name(const char *hval, char *out, size_t n)
{
    char user[48];
    sip_hdr_display(hval, out, n);
    if (!out[0] && sip_hdr_user(hval, user, sizeof user)) {
        snprintf(out, n, "%s", user);
    }
}

// ---------------------------------------------------------------- incoming responses

// Our binding's expiry in a REGISTER 200: the registrar lists every contact of the account
// (other phones too), so find ours by its host:port.
static int contact_expires(const sip_msg_t *m)
{
    char hostport[32];
    snprintf(hostport, sizeof hostport, "@%s:%u", s_pub_ip[0] ? s_pub_ip : s_lip,
             s_pub_ip[0] ? s_pub_port : s_lport);
    const char *vals[8];
    int n = sip_msg_hdr_all(m, "Contact", vals, 8);
    for (int i = 0; i < n; i++) {
        const char *p = strstr(vals[i], hostport);
        if (!p) {
            continue;
        }
        const char *end = strchr(p, ',');
        const char *ex = strstr(p, ";expires=");
        if (ex && (!end || ex < end)) {
            return atoi(ex + 9);
        }
    }
    const char *eh = sip_msg_hdr(m, "Expires");
    return eh ? atoi(eh) : s_cfg.expires;
}

// Learns our public address from the top Via of a response. Returns true when the Contact
// changed, so the caller re-registers.
static bool learn_public_addr(const sip_msg_t *m)
{
    const char *via = sip_msg_hdr(m, "Via");
    char rcv[16] = "", rport[8] = "";
    if (!via || !sip_hdr_param(via, "received", rcv, sizeof rcv)) {
        return false;
    }
    uint16_t port = sip_hdr_param(via, "rport", rport, sizeof rport) && rport[0] ? (uint16_t)atoi(rport) : s_lport;
    const char *cur_ip = s_pub_ip[0] ? s_pub_ip : s_lip;
    uint16_t cur_port = s_pub_ip[0] ? s_pub_port : s_lport;
    if (!strcmp(rcv, cur_ip) && port == cur_port) {
        return false;
    }
    snprintf(s_old_contact, sizeof s_old_contact, "%s", s_contact);
    snprintf(s_pub_ip, sizeof s_pub_ip, "%s", rcv);
    s_pub_port = port;
    snprintf(s_contact, sizeof s_contact, "<sip:%s@%s:%u;transport=%s>", s_cfg.user, s_pub_ip, s_pub_port,
             s_cfg.tcp ? "tcp" : "udp");
    ESP_LOGI(TAG, "behind NAT: server sees us as %s:%u, re-registering with that Contact", s_pub_ip, s_pub_port);
    return true;
}

static void on_register_final(const sip_msg_t *m)
{
    bool was = s_registered;
    if (m->status / 100 == 2) {
        int expires = contact_expires(m);
        if (expires < 30) {
            expires = 30;
        }
        s_registered = true;
        s_reg_next = now_ms() + (int64_t)expires * 750;
        if (learn_public_addr(m)) {
            s_reg_next = now_ms();  // register the reachable Contact right away
        }
        ESP_LOGI(TAG, "registered as %s@%s for %d s", s_cfg.user, s_cfg.domain, expires);
    } else {
        s_registered = false;
        s_reg_next = now_ms() + REG_RETRY_MS;
        ESP_LOGW(TAG, "registration failed: %d %s", m->status, m->reason);
    }
    if (was != s_registered || !s_registered) {
        emit(SIP_EV_REG, m->status, NULL, NULL);
    }
}

static void on_invite_final(ctx_t *c, const sip_msg_t *m)
{
    if (m->status / 100 != 2) {
        send_ack_non2xx(c, m);
        bool tell = s_dlg.st != CS_TERMINATING;
        int code = m->status == 487 ? 0 : m->status;
        ESP_LOGI(TAG, "call failed: %d %s", m->status, m->reason);
        dialog_end(code, tell);
        return;
    }
    snprintf(s_dlg.remote, sizeof s_dlg.remote, "%s", sip_msg_hdr(m, "To"));
    if (!sip_hdr_uri(sip_msg_hdr(m, "Contact"), s_dlg.target, sizeof s_dlg.target)) {
        snprintf(s_dlg.target, sizeof s_dlg.target, "%s", c->ruri);
    }
    build_routes(m, true);
    s_dlg.inv_cseq = c->cseq;
    send_ack_2xx();
    ctx_free(c);
    if (s_dlg.st == CS_TERMINATING) {  // hung up while the 200 was on its way
        send_in_dialog("BYE", NULL, NULL);
        dialog_end(0, false);
        return;
    }
    sdp_media_t sdp;
    const sdp_fmt_t *f = sdp_parse(m->body, &sdp) ? sdp_first_codec(&sdp) : NULL;
    snprintf(s_dlg.codec, sizeof s_dlg.codec, "%s", f ? f->name : "?");
    s_dlg.st = CS_ACTIVE;
    if (f) {
        ESP_LOGI(TAG, "answered: %s/%d, remote RTP %s:%u", f->name, f->rate, sdp.ip, sdp.port);
        start_media(&sdp, f);
    }
    emit(SIP_EV_ANSWERED, 200, s_dlg.peer, NULL);
}

static void handle_response(const sip_msg_t *m)
{
    char branch[40], method[16];
    uint32_t cseq;
    if (!sip_hdr_param(sip_msg_hdr(m, "Via"), "branch", branch, sizeof branch) ||
        !sip_cseq(sip_msg_hdr(m, "CSeq"), &cseq, method, sizeof method)) {
        return;
    }
    ctx_t *c = NULL;
    for (int i = 0; i < N_CTX; i++) {
        if (s_ctx[i].used && !strcmp(s_ctx[i].branch, branch) && !strcmp(s_ctx[i].method, method)) {
            c = &s_ctx[i];
        }
    }
    if (!c) {
        // A retransmitted 2xx to our INVITE: the ACK got lost (UDP).
        const char *cid = sip_msg_hdr(m, "Call-ID");
        if (!strcmp(method, "INVITE") && m->status / 100 == 2 && s_dlg.st == CS_ACTIVE && cid &&
            !strcmp(cid, s_dlg.call_id)) {
            send_ack_2xx();
        }
        return;
    }

    if (m->status < 200) {
        if (!strcmp(method, "INVITE")) {
            c->got_provisional = true;
            if (s_dlg.cancel_pending) {
                send_cancel();
            } else if ((m->status == 180 || m->status == 183) && s_dlg.st == CS_OUT_CALLING) {
                s_dlg.st = CS_OUT_RINGING;
                emit(SIP_EV_PROGRESS, m->status, s_dlg.peer, NULL);
            }
        }
        return;
    }

    if ((m->status == 401 || m->status == 407) && !c->auth_tried && strcmp(method, "CANCEL") != 0) {
        const char *chal = sip_msg_hdr(m, m->status == 401 ? "WWW-Authenticate" : "Proxy-Authenticate");
        char value[600];
        if (chal && sip_digest_response(chal, c->method, c->ruri, s_cfg.auth_user, s_cfg.password, ++s_nc, value,
                                        sizeof value)) {
            if (!strcmp(method, "INVITE")) {
                send_ack_non2xx(c, m);
                if (s_dlg.st == CS_TERMINATING) {  // hung up before the challenge came back
                    dialog_end(0, false);
                    return;
                }
            }
            snprintf(c->auth, sizeof c->auth, "%s: %s\r\n",
                     m->status == 401 ? "Authorization" : "Proxy-Authorization", value);
            c->cseq = !strcmp(method, "REGISTER") ? ++s_reg_cseq : ++s_dlg.cseq;
            rand_hex(c->branch + 7, 16);
            c->auth_tried = true;
            c->t_start = now_ms();
            c->interval = T1_MS;
            c->t_next = c->t_start + T1_MS;
            send_request(c);
            return;
        }
    }

    if (!strcmp(method, "REGISTER")) {
        on_register_final(m);
        ctx_free(c);
    } else if (!strcmp(method, "INVITE")) {
        on_invite_final(c, m);
    } else {
        if (m->status >= 300) {
            ESP_LOGW(TAG, "%s rejected: %d %s", method, m->status, m->reason);
        }
        ctx_free(c);
    }
}

// ---------------------------------------------------------------- incoming requests

static bool same_call(const sip_msg_t *m)
{
    const char *cid = sip_msg_hdr(m, "Call-ID");
    return s_dlg.st != CS_IDLE && cid && !strcmp(cid, s_dlg.call_id);
}

static void on_new_invite(const sip_msg_t *m, const char *raw, size_t len)
{
    if (s_dlg.st != CS_IDLE) {
        send_response(m, 486, "Busy Here", NULL, NULL, NULL, NULL);
        return;
    }
    sdp_media_t offer;
    const sdp_fmt_t *dtmf = NULL;
    const sdp_fmt_t *codec = sdp_parse(m->body, &offer) ? sdp_choose(&offer, &dtmf) : NULL;
    char tag[16];
    rand_hex(tag, 10);
    if (!codec) {
        ESP_LOGW(TAG, "incoming call without a codec we support");
        send_response(m, 488, "Not Acceptable Here", tag, NULL, NULL, NULL);
        return;
    }
    if (sip_msg_parse(&s_invmsg, raw, len) != 0) {
        return;
    }
    memset(&s_dlg, 0, sizeof s_dlg);
    s_dlg.st = CS_IN_RINGING;
    s_dlg.incoming = true;
    strcpy(s_dlg.ltag, tag);
    snprintf(s_dlg.call_id, sizeof s_dlg.call_id, "%s", sip_msg_hdr(m, "Call-ID"));
    snprintf(s_dlg.remote, sizeof s_dlg.remote, "%s", sip_msg_hdr(m, "From"));
    snprintf(s_dlg.local, sizeof s_dlg.local, "%s;tag=%s", sip_msg_hdr(m, "To"), tag);
    if (!sip_hdr_uri(sip_msg_hdr(m, "Contact"), s_dlg.target, sizeof s_dlg.target)) {
        sip_hdr_uri(sip_msg_hdr(m, "From"), s_dlg.target, sizeof s_dlg.target);
    }
    build_routes(m, false);
    s_dlg.cseq = 1;
    s_dlg.offer = offer;
    s_dlg.offer_fmt = (int)(codec - offer.fmt);
    snprintf(s_dlg.codec, sizeof s_dlg.codec, "%s", codec->name);
    peer_name(sip_msg_hdr(m, "From"), s_dlg.peer, sizeof s_dlg.peer);
    s_dlg.sdp_sess = esp_random() >> 1;
    s_dlg.sdp_ver = 1;
    // telephone-event is not answered yet: without it the gateway takes DTMF as SIP INFO,
    // which is what we send until there is an RTP audio path.
    sdp_build_answer(s_dlg.sdp, sizeof s_dlg.sdp, media_ip(), RTP_PORT, s_dlg.sdp_sess, s_dlg.sdp_ver, codec, NULL);
    ESP_LOGI(TAG, "incoming call from %s, codec %s/%d", s_dlg.peer, codec->name, codec->rate);

    char extra[160];
    snprintf(extra, sizeof extra, "Contact: %s\r\n", s_contact);
    send_response(m, 180, "Ringing", s_dlg.ltag, extra, NULL, NULL);
    emit(SIP_EV_INCOMING, 0, s_dlg.peer, NULL);
}

static void handle_request(const sip_msg_t *m, const char *raw, size_t len)
{
    const char *meth = m->method;
    char tag[24];
    bool has_to_tag = sip_hdr_param(sip_msg_hdr(m, "To"), "tag", tag, sizeof tag);

    if (!strcmp(meth, "ACK")) {
        if (same_call(m)) {
            s_dlg.wait_ack = false;
        }
    } else if (!strcmp(meth, "INVITE")) {
        if (!has_to_tag) {
            if (same_call(m)) {  // retransmission
                return;
            }
            on_new_invite(m, raw, len);
        } else if (same_call(m) && s_dlg.st == CS_ACTIVE) {
            // re-INVITE (session refresh, hold): answer with our current SDP, new version
            char extra[200];
            snprintf(extra, sizeof extra, "Contact: %s\r\nAllow: " ALLOW "\r\n", s_contact);
            char *v = strstr(s_dlg.sdp, "o=- ");
            if (v) {
                s_dlg.sdp_ver++;
                char *line_end = strstr(v, "\r\n");
                char rest[1024];
                snprintf(rest, sizeof rest, "%s", line_end ? line_end : "");
                snprintf(v, sizeof s_dlg.sdp - (size_t)(v - s_dlg.sdp), "o=- %lu %lu IN IP4 %s%s",
                         (unsigned long)s_dlg.sdp_sess, (unsigned long)s_dlg.sdp_ver, media_ip(), rest);
            }
            send_response(m, 200, "OK", NULL, extra, "application/sdp", s_dlg.sdp[0] ? s_dlg.sdp : NULL);
        } else {
            send_response(m, 481, "Call/Transaction Does Not Exist", NULL, NULL, NULL, NULL);
        }
    } else if (!strcmp(meth, "CANCEL")) {
        if (same_call(m) && s_dlg.st == CS_IN_RINGING) {
            send_response(m, 200, "OK", NULL, NULL, NULL, NULL);
            send_response(&s_invmsg, 487, "Request Terminated", s_dlg.ltag, NULL, NULL, NULL);
            dialog_end(487, true);
        } else {
            send_response(m, 481, "Call/Transaction Does Not Exist", NULL, NULL, NULL, NULL);
        }
    } else if (!strcmp(meth, "BYE")) {
        if (same_call(m)) {
            send_response(m, 200, "OK", NULL, NULL, NULL, NULL);
            dialog_end(0, s_dlg.st != CS_TERMINATING);
        } else {
            send_response(m, 481, "Call/Transaction Does Not Exist", NULL, NULL, NULL, NULL);
        }
    } else if (!strcmp(meth, "OPTIONS")) {
        send_response(m, 200, "OK", NULL, "Allow: " ALLOW "\r\nAccept: application/sdp\r\n", NULL, NULL);
    } else if (!strcmp(meth, "MESSAGE")) {
        char from[48] = "";  // the number, so the message can be answered with a call
        if (!sip_hdr_user(sip_msg_hdr(m, "From"), from, sizeof from)) {
            peer_name(sip_msg_hdr(m, "From"), from, sizeof from);
        }
        send_response(m, 200, "OK", NULL, NULL, NULL, NULL);
        ESP_LOGI(TAG, "message from %s: %s", from, m->body);
        sip_event_t ev = {.type = SIP_EV_MESSAGE, .registered = s_registered};
        snprintf(ev.peer, sizeof ev.peer, "%s", from);
        snprintf(ev.text, sizeof ev.text, "%s", m->body);
        // Part of a long SMS: the gateway's SMS_CONCAT ("ref:total:seq"), when it passes it on.
        const char *cc = sip_msg_hdr(m, "SMS_CONCAT");
        if (!cc) {
            cc = sip_msg_hdr(m, "X-SMS-Concat");
        }
        snprintf(ev.concat, sizeof ev.concat, "%s", cc ? cc : "");
        if (s_cb) {
            s_cb(&ev);
        }
    } else if (!strcmp(meth, "UPDATE") && same_call(m) && m->body_len > 0) {
        send_response(m, 200, "OK", NULL, NULL, "application/sdp", s_dlg.sdp);
    } else if (!strcmp(meth, "INFO") || !strcmp(meth, "NOTIFY") || !strcmp(meth, "UPDATE")) {
        send_response(m, 200, "OK", NULL, NULL, NULL, NULL);
    } else {
        send_response(m, 501, "Not Implemented", NULL, "Allow: " ALLOW "\r\n", NULL, NULL);
    }
}

static void process(const char *raw, size_t len)
{
    if (sip_msg_parse(&s_rxmsg, raw, len) != 0) {
        ESP_LOGW(TAG, "unparsable message (%u bytes)", (unsigned)len);
        return;
    }
    log_msg(false, raw, (int)len);
    if (s_rxmsg.is_request) {
        handle_request(&s_rxmsg, raw, len);
    } else {
        handle_response(&s_rxmsg);
    }
}

static void receive(void)
{
    if (!s_cfg.tcp) {
        int n = recv(s_sock, s_rx, sizeof s_rx - 1, 0);
        if (n > 4) {
            process(s_rx, (size_t)n);
        }
        return;
    }
    int n = recv(s_sock, s_rx + s_rx_len, sizeof s_rx - s_rx_len, 0);
    if (n <= 0) {
        transport_close();
        return;
    }
    s_rx_len += (size_t)n;
    for (;;) {
        size_t skip = 0;
        int f = sip_msg_frame(s_rx, s_rx_len, &skip);
        if (f < 0) {
            ESP_LOGW(TAG, "bad stream data, reconnecting");
            transport_close();
            return;
        }
        if (f > 0) {
            process(s_rx + skip, (size_t)f);
        }
        size_t used = skip + (size_t)f;
        memmove(s_rx, s_rx + used, s_rx_len - used);
        s_rx_len -= used;
        if (f == 0) {
            return;
        }
    }
}

// ---------------------------------------------------------------- commands and timers

static void start_call(const char *number)
{
    if (s_dlg.st != CS_IDLE || s_sock < 0 || !number[0]) {
        return;
    }
    memset(&s_dlg, 0, sizeof s_dlg);
    s_dlg.st = CS_OUT_CALLING;
    char rnd[17];
    rand_hex(rnd, 16);
    snprintf(s_dlg.call_id, sizeof s_dlg.call_id, "%s@%s", rnd, s_lip);
    rand_hex(s_dlg.ltag, 10);
    snprintf(s_dlg.local, sizeof s_dlg.local, "<sip:%s@%s>;tag=%s", s_cfg.user, s_cfg.domain, s_dlg.ltag);
    snprintf(s_dlg.remote, sizeof s_dlg.remote, "<sip:%s@%s>", number, s_cfg.domain);
    snprintf(s_dlg.target, sizeof s_dlg.target, "sip:%s@%s", number, s_cfg.domain);
    snprintf(s_dlg.peer, sizeof s_dlg.peer, "%s", number);
    s_dlg.cseq = 1;
    s_dlg.sdp_sess = esp_random() >> 1;
    s_dlg.sdp_ver = 1;
    sdp_build_offer(s_dlg.sdp, sizeof s_dlg.sdp, media_ip(), RTP_PORT, s_dlg.sdp_sess, s_dlg.sdp_ver);

    ctx_t *c = ctx_new("INVITE");
    if (!c) {
        memset(&s_dlg, 0, sizeof s_dlg);
        return;
    }
    strcpy(c->ruri, s_dlg.target);
    strcpy(c->from, s_dlg.local);
    strcpy(c->to, s_dlg.remote);
    strcpy(c->call_id, s_dlg.call_id);
    snprintf(c->extra, sizeof c->extra, "Contact: %s\r\nAllow: " ALLOW "\r\n", s_contact);
    strcpy(c->ctype, "application/sdp");
    snprintf(c->body, sizeof c->body, "%s", s_dlg.sdp);
    c->cseq = s_dlg.cseq;
    s_dlg.inv = c;
    ESP_LOGI(TAG, "calling %s", number);
    send_request(c);
}

static void hangup(void)
{
    switch (s_dlg.st) {
    case CS_OUT_CALLING:
    case CS_OUT_RINGING:
        s_dlg.st = CS_TERMINATING;
        s_dlg.t_term = now_ms();
        if (s_dlg.inv && s_dlg.inv->got_provisional) {
            send_cancel();
        } else {
            s_dlg.cancel_pending = true;
        }
        emit(SIP_EV_ENDED, 0, NULL, NULL);
        break;
    case CS_IN_RINGING:
        send_response(&s_invmsg, 486, "Busy Here", s_dlg.ltag, NULL, NULL, NULL);
        dialog_end(0, true);
        break;
    case CS_ACTIVE:
        send_in_dialog("BYE", NULL, NULL);
        dialog_end(0, true);
        break;
    default:
        break;
    }
}

static void reconfigure(const sip_config_t *cfg);

static void handle_cmd(const cmd_t *c)
{
    switch (c->op) {
    case 'R':
        reconfigure(c->cfg);
        free(c->cfg);
        break;
    case 'C':
        start_call(c->arg);
        break;
    case 'A':
        if (s_dlg.st == CS_IN_RINGING) {
            send_invite_200();
            s_dlg.st = CS_ACTIVE;
            s_dlg.wait_ack = true;
            s_dlg.t_200_start = now_ms();
            s_dlg.iv_200 = T1_MS;
            s_dlg.t_200 = s_dlg.t_200_start + T1_MS;
            start_media(&s_dlg.offer, &s_dlg.offer.fmt[s_dlg.offer_fmt]);
            emit(SIP_EV_ANSWERED, 200, s_dlg.peer, NULL);
        }
        break;
    case 'H':
        hangup();
        break;
    case 'D':
        if (s_dlg.st == CS_ACTIVE) {
            char body[48];
            snprintf(body, sizeof body, "Signal=%c\r\nDuration=160\r\n", c->arg[0]);
            send_in_dialog("INFO", "application/dtmf-relay", body);
        }
        break;
    default:
        break;
    }
}

static void timers(void)
{
    int64_t t = now_ms();
    for (int i = 0; i < N_CTX; i++) {
        ctx_t *c = &s_ctx[i];
        if (!c->used) {
            continue;
        }
        bool invite = !strcmp(c->method, "INVITE");
        if (!(invite && c->got_provisional) && t - c->t_start > TX_TIMEOUT_MS) {
            ESP_LOGW(TAG, "%s timed out", c->method);
            if (c == s_reg) {
                s_registered = false;
                s_reg_next = t + REG_RETRY_MS;
                emit(SIP_EV_REG, 408, NULL, NULL);
            } else if (c == s_dlg.inv) {
                dialog_end(408, s_dlg.st != CS_TERMINATING);
            }
            ctx_free(c);
            continue;
        }
        if (!s_cfg.tcp && t >= c->t_next && !(invite && c->got_provisional)) {
            send_request(c);
            c->interval = invite ? c->interval * 2 : (c->interval * 2 > T2_MS ? T2_MS : c->interval * 2);
            c->t_next = t + c->interval;
        }
    }
    // UAS 200 OK retransmission until the ACK arrives (UDP only).
    if (s_dlg.wait_ack && !s_cfg.tcp && t >= s_dlg.t_200) {
        if (t - s_dlg.t_200_start > TX_TIMEOUT_MS) {
            s_dlg.wait_ack = false;
        } else {
            send_invite_200();
            s_dlg.iv_200 = s_dlg.iv_200 * 2 > T2_MS ? T2_MS : s_dlg.iv_200 * 2;
            s_dlg.t_200 = t + s_dlg.iv_200;
        }
    }
    if (s_dlg.st == CS_TERMINATING && t - s_dlg.t_term > TX_TIMEOUT_MS) {
        dialog_end(0, false);
    }
    if (s_sock >= 0 && !s_reg && t >= s_reg_next) {
        send_register();
    }
    if (s_sock >= 0 && t - s_last_tx > KEEPALIVE_MS) {
        transmit("\r\n\r\n", 4);  // RFC 5626 keepalive; also keeps NAT bindings open
    }
}

// A new registration identity: a fresh Call-ID and tag, and nothing learned about NAT yet.
static void reg_identity(void)
{
    snprintf(s_reg_callid, sizeof s_reg_callid, "reg-");
    rand_hex(s_reg_callid + 4, 20);
    rand_hex(s_reg_tag, 10);
    s_reg_cseq = 0;
    s_nc = 0;
    s_pub_ip[0] = 0;
    s_pub_port = 0;
    s_old_contact[0] = 0;
}

static void set_cfg(const sip_config_t *cfg)
{
    s_cfg = *cfg;
    if (!s_cfg.domain[0]) {
        snprintf(s_cfg.domain, sizeof s_cfg.domain, "%s", s_cfg.server);
    }
    if (!s_cfg.auth_user[0]) {
        snprintf(s_cfg.auth_user, sizeof s_cfg.auth_user, "%s", s_cfg.user);
    }
    if (s_cfg.expires <= 0) {
        s_cfg.expires = 600;
    }
}

static void reconfigure(const sip_config_t *cfg)
{
    ESP_LOGI(TAG, "account changed: %s@%s:%u", cfg->user, cfg->server, cfg->port);
    if (s_dlg.st != CS_IDLE) {
        dialog_end(0, true);
    }
    bool was_registered = s_registered;
    transport_close();  // tells the UI when it was registered
    if (!was_registered) {
        emit(SIP_EV_REG, 0, NULL, NULL);  // clears an old "Reg failed" on the screen
    }
    s_rx_len = 0;
    set_cfg(cfg);
    reg_identity();
    s_next_connect = now_ms();
}

static void sip_task(void *arg)
{
    reg_identity();

    for (;;) {
        if (s_sock < 0 && s_cfg.server[0] && s_cfg.user[0] && now_ms() >= s_next_connect) {
            if (!transport_open()) {
                s_next_connect = now_ms() + RECONNECT_MS;
            }
        }
        fd_set rfds;
        FD_ZERO(&rfds);
        int maxfd = -1;
        if (s_sock >= 0) {
            FD_SET(s_sock, &rfds);
            maxfd = s_sock;
        }
        struct timeval tv = {.tv_sec = 0, .tv_usec = 20000};
        int n = maxfd >= 0 ? select(maxfd + 1, &rfds, NULL, NULL, &tv) : (vTaskDelay(pdMS_TO_TICKS(20)), 0);
        if (n > 0) {
            if (s_sock >= 0 && FD_ISSET(s_sock, &rfds)) {
                receive();
            }
        }
        cmd_t cmd;
        while (xQueueReceive(s_cmdq, &cmd, 0) == pdTRUE) {
            handle_cmd(&cmd);
        }
        timers();
    }
}

// ---------------------------------------------------------------- API

esp_err_t sip_ua_start(const sip_config_t *cfg, sip_event_cb_t cb)
{
    static bool media_ready;
    if (!media_ready && media_init() == ESP_OK) {
        media_ready = true;
    }
    if (!cfg->server[0] || !cfg->user[0]) {
        return ESP_ERR_INVALID_ARG;
    }
    set_cfg(cfg);
    s_cb = cb;
    s_cmdq = xQueueCreate(8, sizeof(cmd_t));
    if (!s_cmdq) {
        return ESP_ERR_NO_MEM;
    }
    BaseType_t ok = xTaskCreate(sip_task, "sip", 8192, NULL, 5, NULL);
    return ok == pdPASS ? ESP_OK : ESP_ERR_NO_MEM;
}

static void post(char op, const char *arg)
{
    if (!s_cmdq) {
        return;
    }
    cmd_t c = {.op = op};
    if (arg) {
        snprintf(c.arg, sizeof c.arg, "%s", arg);
    }
    xQueueSend(s_cmdq, &c, 0);
}

void sip_ua_reconfigure(const sip_config_t *cfg)
{
    if (!s_cmdq) {
        return;
    }
    cmd_t c = {.op = 'R', .cfg = malloc(sizeof *cfg)};
    if (!c.cfg) {
        return;
    }
    *c.cfg = *cfg;
    if (xQueueSend(s_cmdq, &c, pdMS_TO_TICKS(200)) != pdTRUE) {
        free(c.cfg);
    }
}

void sip_ua_call(const char *number) { post('C', number); }
void sip_ua_answer(void) { post('A', NULL); }
void sip_ua_hangup(void) { post('H', NULL); }
void sip_ua_dtmf(char digit)
{
    char d[2] = {digit, 0};
    post('D', d);
}
