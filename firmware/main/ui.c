#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "display.h"
#include "keypad.h"
#include "ui.h"

static const char *TAG = "ui";

typedef enum { UI_IDLE, UI_DIAL, UI_OUT, UI_IN, UI_TALK, UI_ENDED, UI_MSG } ui_state_t;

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
    bool msg_unread;
    char msg_from[48];
    char msg_text[161];
    int msg_scroll;
} u;

static int64_t now_ms(void)
{
    return esp_timer_get_time() / 1000;
}

// ---------------------------------------------------------------- rendering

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
    snprintf(s.status, sizeof s.status, "%-16.16s%5s", svc, u.msg_unread ? "[msg]" : "");

    switch (u.st) {
    case UI_IDLE:
        set(s.title, sizeof s.title, u.registered ? "Ready" : "");
        set(s.big, sizeof s.big, "ESP Phone");
        set(s.lines[0], sizeof s.lines[0], u.net_up ? u.ip : "");
        if (u.msg_unread) {
            snprintf(s.lines[1], sizeof s.lines[1], "Msg: %s", u.msg_from);
        }
        set(s.left, sizeof s.left, u.last_number[0] ? "Redial" : "");
        set(s.right, sizeof s.right, u.msg_text[0] ? "Up:Msg" : "");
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
    case UI_MSG: {
        snprintf(s.title, sizeof s.title, "From %s", u.msg_from);
        size_t len = strlen(u.msg_text);
        for (int i = 0; i < 2; i++) {
            size_t off = (size_t)(u.msg_scroll + i) * SCREEN_COLS;
            if (off < len) {
                snprintf(s.lines[i], sizeof s.lines[i], "%.21s", u.msg_text + off);
            }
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
        } else if (k == KEY_UP && u.msg_text[0]) {
            u.st = UI_MSG;
            u.msg_scroll = 0;
            u.msg_unread = false;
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
    case UI_MSG:
        if (k == KEY_UP && u.msg_scroll > 0) {
            u.msg_scroll--;
        } else if (k == KEY_DOWN && (size_t)(u.msg_scroll + 2) * SCREEN_COLS < strlen(u.msg_text)) {
            u.msg_scroll++;
        } else if (k == KEY_CALL) {
            dial(u.msg_from);
        } else if (k == KEY_END) {
            u.st = UI_IDLE;
        }
        break;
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
    case SIP_EV_MESSAGE:
        set(u.msg_from, sizeof u.msg_from, e->peer);
        set(u.msg_text, sizeof u.msg_text, e->text);
        u.msg_unread = u.st != UI_MSG;
        u.msg_scroll = 0;
        break;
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
    s_q = xQueueCreate(8, sizeof(ui_ev_t));
    xTaskCreate(ui_task, "ui", 4096, NULL, 4, NULL);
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
