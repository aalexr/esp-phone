#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "display.h"
#include "inbox.h"
#include "keypad.h"
#include "ui.h"

static const char *TAG = "ui";

typedef enum { UI_IDLE, UI_DIAL, UI_OUT, UI_IN, UI_TALK, UI_ENDED, UI_INBOX, UI_MSG } ui_state_t;

typedef struct {
    char kind;  // 'k' key, 'n' network, 's' sip
    char key;
    bool up;
    char ip[16];
    sip_event_t sip;
} ui_ev_t;

static QueueHandle_t s_q;
static sip_config_t s_cfg;
static bool s_configured, s_sip_started;

static struct {
    ui_state_t st;
    bool net_up;
    char ip[16];
    bool registered;
    int reg_code;
    char number[32];
    char last_number[32];
    char peer[48];
    bool ringing;
    char codec[16];
    int64_t talk_start;
    char dtmf[SCREEN_COLS + 1];
    char end_reason[SCREEN_COLS + 1];
    int64_t ended_at;
    int msg_sel;     // inbox: selected message (0 = newest)
    int msg_scroll;  // message view: first line shown
} u;

static int64_t now_ms(void)
{
    return esp_timer_get_time() / 1000;
}

// ---------------------------------------------------------------- rendering

#define MSG_LINES 64
#define MSG_ROWS 3  // text lines shown at once in an open message

// Word-wraps text into SCREEN_COLS-wide lines; stores up to max line start offsets.
static int wrap(const char *text, int *starts, int max)
{
    int n = 0;
    int pos = 0, len = (int)strlen(text);
    while (pos < len && n < max) {
        while (pos < len && (text[pos] == ' ' || text[pos] == '\n')) {
            pos++;  // no blank lines at the top of a screen line
        }
        if (pos >= len) {
            break;
        }
        starts[n++] = pos;
        int end = pos, brk = -1;
        while (end < len && end - pos < SCREEN_COLS && text[end] != '\n') {
            if (text[end] == ' ') {
                brk = end;
            }
            end++;
        }
        if (end < len && end - pos == SCREEN_COLS && text[end] != ' ' && text[end] != '\n' && brk > pos) {
            end = brk;  // break at the last space instead of inside a word
        }
        pos = end;
    }
    return n;
}

// The screen line starting at text[start]: up to SCREEN_COLS characters, ending at the same
// place wrap() ends it.
static void line_at(const char *text, int start, char *out)
{
    int starts[2];
    int n = wrap(text + start, starts, 2);
    int end = n > 1 ? starts[1] : (int)strlen(text + start);
    if (end > SCREEN_COLS) {
        end = SCREEN_COLS;
    }
    int k = 0;
    for (int i = 0; i < end; i++) {
        char c = text[start + i];
        if (c == '\n') {
            break;
        }
        out[k++] = (c >= 32 && c < 127) ? c : '?';  // the font is ASCII only
    }
    while (k > 0 && out[k - 1] == ' ') {
        k--;
    }
    out[k] = 0;
}

static void set(char *dst, size_t n, const char *s)
{
    snprintf(dst, n, "%s", s ? s : "");
}

static void render(void)
{
    screen_t s;
    memset(&s, 0, sizeof s);

    const char *svc;
    char tmp[32];
    if (!u.net_up) {
        svc = "No network";
    } else if (!s_configured) {
        svc = "No SIP account";
    } else if (u.registered) {
        svc = s_cfg.user;
    } else if (u.reg_code && u.reg_code != 503) {
        snprintf(tmp, sizeof tmp, "Reg failed %d", u.reg_code);
        svc = tmp;
    } else {
        svc = "Registering...";
    }
    snprintf(s.status, sizeof s.status, "%-16.16s%5s", svc, inbox_unread() ? "[msg]" : "");

    switch (u.st) {
    case UI_IDLE:
        set(s.title, sizeof s.title, u.registered ? "Ready" : "");
        set(s.big, sizeof s.big, "ESP Phone");
        set(s.lines[0], sizeof s.lines[0], u.net_up ? u.ip : "");
        if (inbox_unread()) {
            snprintf(s.lines[1], sizeof s.lines[1], "%d new message%s", inbox_unread(), inbox_unread() > 1 ? "s" : "");
        }
        set(s.left, sizeof s.left, u.last_number[0] ? "Redial" : "");
        set(s.right, sizeof s.right, inbox_count() ? "Up:Msgs" : "");
        break;
    case UI_DIAL:
        set(s.title, sizeof s.title, "Dial");
        set(s.big, sizeof s.big, u.number);
        set(s.left, sizeof s.left, "Call");
        set(s.right, sizeof s.right, "Del");
        break;
    case UI_OUT:
        set(s.title, sizeof s.title, u.ringing ? "Ringing..." : "Calling...");
        set(s.big, sizeof s.big, u.peer);
        set(s.right, sizeof s.right, "End");
        break;
    case UI_IN:
        set(s.title, sizeof s.title, "Incoming call");
        set(s.big, sizeof s.big, u.peer);
        set(s.left, sizeof s.left, "Answer");
        set(s.right, sizeof s.right, "Reject");
        break;
    case UI_TALK: {
        int secs = (int)((now_ms() - u.talk_start) / 1000);
        snprintf(s.title, sizeof s.title, "In call  %02d:%02d", secs / 60, secs % 60);
        set(s.big, sizeof s.big, u.peer);
        snprintf(s.lines[0], sizeof s.lines[0], "Codec %s", u.codec);
        set(s.lines[1], sizeof s.lines[1], u.dtmf);
        set(s.right, sizeof s.right, "End");
        break;
    }
    case UI_ENDED:
        set(s.title, sizeof s.title, "Call ended");
        set(s.big, sizeof s.big, u.peer);
        set(s.lines[0], sizeof s.lines[0], u.end_reason);
        break;
    case UI_INBOX: {
        const inbox_msg_t *m = inbox_get(u.msg_sel);
        if (!m) {
            set(s.title, sizeof s.title, "Inbox");
            set(s.lines[0], sizeof s.lines[0], "No messages");
            set(s.right, sizeof s.right, "Back");
            break;
        }
        snprintf(s.title, sizeof s.title, "Inbox %d/%d%s", u.msg_sel + 1, inbox_count(), m->unread ? "  new" : "");
        set(s.big, sizeof s.big, m->from);
        int starts[2];
        if (wrap(m->text, starts, 1) > 0) {
            line_at(m->text, starts[0], s.lines[0]);
        }
        set(s.left, sizeof s.left, "Open");
        set(s.right, sizeof s.right, "Back");
        break;
    }
    case UI_MSG: {
        const inbox_msg_t *m = inbox_get(u.msg_sel);
        if (!m) {
            break;
        }
        snprintf(s.title, sizeof s.title, "From %s", m->from);
        int starts[MSG_LINES];
        int n = wrap(m->text, starts, MSG_LINES);
        // Three text lines: the "big" slot drawn as a plain line, then lines[0] and lines[1].
        char *rows[MSG_ROWS] = {s.big, s.lines[0], s.lines[1]};
        s.big_plain = true;
        for (int i = 0; i < MSG_ROWS && u.msg_scroll + i < n; i++) {
            line_at(m->text, starts[u.msg_scroll + i], rows[i]);
        }
        set(s.left, sizeof s.left, "Call");
        set(s.right, sizeof s.right, "Back");
        break;
    }
    }
    display_show(&s);
}

// ---------------------------------------------------------------- actions

static void dial(const char *number)
{
    if (!number[0]) {
        return;
    }
    set(u.last_number, sizeof u.last_number, number);
    set(u.peer, sizeof u.peer, number);
    u.ringing = false;
    u.st = UI_OUT;
    sip_ua_call(number);
}

static const char *reason_text(int code, bool was_incoming)
{
    switch (code) {
    case 0: return "";
    case 404: return "Number not found";
    case 408: return "No answer";
    case 480: return "Not available";
    case 486: return "Busy";
    case 487: return was_incoming ? "Missed call" : "";
    case 488: return "No common codec";
    case 503: return "No service";
    case 603: return "Declined";
    default: return NULL;
    }
}

static void delete_selected(void)
{
    inbox_delete(u.msg_sel);
    if (u.msg_sel >= inbox_count() && u.msg_sel > 0) {
        u.msg_sel--;
    }
}

static void on_key(char k)
{
    bool digit = (k >= '0' && k <= '9') || k == '*' || k == '#';
    switch (u.st) {
    case UI_ENDED:
        u.st = UI_IDLE;
        /* fall through */
    case UI_IDLE:
        if (digit) {
            u.number[0] = k;
            u.number[1] = 0;
            u.st = UI_DIAL;
        } else if (k == KEY_CALL) {
            dial(u.last_number);
        } else if (k == KEY_UP || k == KEY_DOWN) {
            u.st = UI_INBOX;
            u.msg_sel = 0;
        }
        break;
    case UI_DIAL: {
        size_t len = strlen(u.number);
        if (digit && len + 1 < sizeof u.number) {
            u.number[len] = k;
            u.number[len + 1] = 0;
        } else if (k == KEY_END) {
            if (len > 0) {
                u.number[len - 1] = 0;
            }
            if (len <= 1) {
                u.st = UI_IDLE;
            }
        } else if (k == KEY_CALL) {
            dial(u.number);
        }
        break;
    }
    case UI_OUT:
        if (k == KEY_END) {
            sip_ua_hangup();
        }
        break;
    case UI_IN:
        if (k == KEY_CALL) {
            sip_ua_answer();
        } else if (k == KEY_END) {
            sip_ua_hangup();
        }
        break;
    case UI_TALK:
        if (digit) {
            sip_ua_dtmf(k);
            size_t len = strlen(u.dtmf);
            if (len >= SCREEN_COLS) {
                memmove(u.dtmf, u.dtmf + 1, len);
                len--;
            }
            u.dtmf[len] = k;
            u.dtmf[len + 1] = 0;
        } else if (k == KEY_END) {
            sip_ua_hangup();
        }
        break;
    case UI_INBOX:
        if (k == KEY_UP && u.msg_sel > 0) {
            u.msg_sel--;
        } else if (k == KEY_DOWN && u.msg_sel + 1 < inbox_count()) {
            u.msg_sel++;
        } else if (k == KEY_CALL && inbox_get(u.msg_sel)) {
            inbox_mark_read(u.msg_sel);
            u.msg_scroll = 0;
            u.st = UI_MSG;
        } else if (k == '#' && inbox_get(u.msg_sel)) {
            delete_selected();
        } else if (k == KEY_END) {
            u.st = UI_IDLE;
        }
        break;
    case UI_MSG: {
        const inbox_msg_t *m = inbox_get(u.msg_sel);
        int starts[MSG_LINES];
        int n = m ? wrap(m->text, starts, MSG_LINES) : 0;
        if (k == KEY_UP && u.msg_scroll > 0) {
            u.msg_scroll--;
        } else if (k == KEY_DOWN && u.msg_scroll + MSG_ROWS < n) {
            u.msg_scroll++;
        } else if (k == KEY_CALL && m) {
            dial(m->from);
        } else if (k == '#' && m) {
            delete_selected();
            u.st = UI_INBOX;
        } else if (k == KEY_END) {
            u.st = UI_INBOX;
        }
        break;
    }
    }
}

static void on_sip(const sip_event_t *e)
{
    switch (e->type) {
    case SIP_EV_REG:
        u.registered = e->registered;
        u.reg_code = e->code;
        break;
    case SIP_EV_INCOMING:
        set(u.peer, sizeof u.peer, e->peer[0] ? e->peer : "Unknown");
        u.st = UI_IN;
        break;
    case SIP_EV_PROGRESS:
        u.ringing = true;
        break;
    case SIP_EV_ANSWERED:
        set(u.codec, sizeof u.codec, e->codec);
        u.talk_start = now_ms();
        u.dtmf[0] = 0;
        u.st = UI_TALK;
        break;
    case SIP_EV_ENDED: {
        bool incoming = u.st == UI_IN;
        const char *r = reason_text(e->code, incoming);
        if (r) {
            set(u.end_reason, sizeof u.end_reason, r);
        } else {
            snprintf(u.end_reason, sizeof u.end_reason, "Error %d", e->code);
        }
        u.ended_at = now_ms();
        u.st = UI_ENDED;
        break;
    }
    case SIP_EV_MESSAGE: {
        int before = inbox_count();
        const inbox_msg_t *open = (u.st == UI_INBOX || u.st == UI_MSG) ? inbox_get(u.msg_sel) : NULL;
        uint32_t open_seq = open ? open->seq : 0;
        int idx = inbox_add(e->peer, e->text, e->concat);
        if (open_seq) {  // keep the selection on the message the user is looking at
            for (int i = 0; i < inbox_count(); i++) {
                if (inbox_get(i)->seq == open_seq) {
                    u.msg_sel = i;
                }
            }
            if (u.st == UI_MSG && idx == u.msg_sel) {
                inbox_mark_read(idx);  // more parts of the message being read
            }
        }
        ESP_LOGI(TAG, "message stored (%d in inbox, was %d)", inbox_count(), before);
        break;
    }
    }
}

static void on_net(bool up, const char *ip)
{
    u.net_up = up;
    set(u.ip, sizeof u.ip, up ? ip : "");
    if (up && s_configured && !s_sip_started) {
        s_sip_started = true;
        if (sip_ua_start(&s_cfg, ui_post_sip) != ESP_OK) {
            ESP_LOGE(TAG, "SIP start failed");
        }
    }
}

static void ui_task(void *arg)
{
    render();
    for (;;) {
        ui_ev_t ev;
        if (xQueueReceive(s_q, &ev, pdMS_TO_TICKS(500)) == pdTRUE) {
            if (ev.kind == 'k') {
                on_key(ev.key);
            } else if (ev.kind == 'n') {
                on_net(ev.up, ev.ip);
            } else if (ev.kind == 's') {
                on_sip(&ev.sip);
            }
        }
        if (u.st == UI_ENDED && now_ms() - u.ended_at > 2500) {
            u.st = UI_IDLE;
        }
        render();
    }
}

// ---------------------------------------------------------------- API

void ui_start(const sip_config_t *cfg)
{
    s_cfg = *cfg;
    s_configured = cfg->server[0] && cfg->user[0];
    if (!s_configured) {
        ESP_LOGW(TAG, "no SIP account: set it in sdkconfig.local (see sdkconfig.local.example)");
    }
    inbox_init();
    s_q = xQueueCreate(8, sizeof(ui_ev_t));
    xTaskCreate(ui_task, "ui", 6144, NULL, 4, NULL);
}

void ui_post_key(char key)
{
    ui_ev_t ev = {.kind = 'k', .key = key};
    xQueueSend(s_q, &ev, 0);
}

void ui_post_net(bool up, const char *ip)
{
    ui_ev_t ev = {.kind = 'n', .up = up};
    if (ip) {
        snprintf(ev.ip, sizeof ev.ip, "%s", ip);
    }
    xQueueSend(s_q, &ev, portMAX_DELAY);
}

void ui_post_sip(const sip_event_t *e)
{
    ui_ev_t ev = {.kind = 's', .sip = *e};
    xQueueSend(s_q, &ev, pdMS_TO_TICKS(100));
}
