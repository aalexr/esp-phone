#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "display.h"
#include "inbox.h"
#include "keypad.h"
#include "net.h"
#include "sdkconfig.h"
#include "textedit.h"
#include "ui.h"

static const char *TAG = "ui";

typedef enum { UI_IDLE, UI_DIAL, UI_OUT, UI_IN, UI_TALK, UI_ENDED, UI_INBOX, UI_MSG, UI_SET, UI_EDIT } ui_state_t;

typedef struct {
    char kind;  // 'k' key, 'n' network, 's' sip
    char key;
    bool up;
    char ip[16];
    sip_event_t sip;
} ui_ev_t;

static QueueHandle_t s_q;
static settings_t s_set;
static bool s_configured, s_sip_started;

// ---------------------------------------------------------------- settings menu

typedef enum { IT_TEXT, IT_SECRET, IT_PORT, IT_TRANSPORT, IT_THEME, IT_RESET } item_kind_t;

typedef struct {
    const char *name;
    item_kind_t kind;
    size_t off, size;   // the text field inside settings_t
    const char *empty;  // what an empty value means
    te_mode_t mode;     // how the keypad starts when editing it
    bool wifi;          // a change means joining another Wi-Fi, not registering again
} item_t;

#define FIELD(m) .off = offsetof(settings_t, m), .size = sizeof(((settings_t *)0)->m)

// Names are short: in the list a row is the name, then the value in what is left of 21 columns
// (on the LCD the value has a row of its own).
static const item_t ITEMS[] = {
    {.name = "Server", .kind = IT_TEXT, FIELD(sip.server), .empty = "(not set)", .mode = TE_NUM},
    {.name = "Port", .kind = IT_PORT},
    {.name = "Transport", .kind = IT_TRANSPORT},
    {.name = "User", .kind = IT_TEXT, FIELD(sip.user), .empty = "(not set)", .mode = TE_NUM},
    {.name = "Auth name", .kind = IT_TEXT, FIELD(sip.auth_user), .empty = "(as user)"},
    {.name = "Password", .kind = IT_SECRET, FIELD(sip.password), .empty = "(not set)"},
    {.name = "Domain", .kind = IT_TEXT, FIELD(sip.domain), .empty = "(as server)"},
#if CONFIG_PHONE_NET_WIFI
    {.name = "Wi-Fi", .kind = IT_TEXT, FIELD(wifi_ssid), .empty = "(not set)", .wifi = true},
    {.name = "Wi-Fi pass", .kind = IT_SECRET, FIELD(wifi_pass), .empty = "(open)", .wifi = true},
#endif
#if CONFIG_PHONE_DISPLAY_LCD
    {.name = "Colours", .kind = IT_THEME},
#endif
    {.name = "Factory reset", .kind = IT_RESET},
};
#define N_ITEMS ((int)(sizeof ITEMS / sizeof ITEMS[0]))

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
    int set_sel;     // settings: selected item
    int set_top;     // settings: first item on screen
    bool reset_ask;  // settings: Factory reset waits for a second Call
    bool sip_dirty, wifi_dirty;  // changed, to apply when back on the idle screen
    textedit_t te;
} u;

static int64_t now_ms(void)
{
    return esp_timer_get_time() / 1000;
}

// ---------------------------------------------------------------- rendering

#define MSG_LINES 64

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

// Copies s into dst (n + 1 bytes), cut to n characters. The LCD marks cut text with "..".
static void fit(char *dst, int n, const char *s)
{
    if (SCREEN_TALL && (int)strlen(s) > n) {
        snprintf(dst, n + 1, "%.*s..", n - 2, s);
    } else {
        snprintf(dst, n + 1, "%s", s);
    }
}

// Settings list: on the LCD an item is two rows, its name and below it the value, so that an
// IP address or a server name is shown whole.
#define ITEM_ROWS (SCREEN_TALL ? 2 : 1)
#define SET_ITEMS (SCREEN_ROWS / ITEM_ROWS)

// Text editor: rows for the text. On the LCD the longest one fits (64 characters + cursor).
#define EDIT_ROWS (SCREEN_TALL ? 4 : 1)

// What the settings list shows for an item. Passwords are never shown.
static void item_value(int idx, char *out, size_t n)
{
    const item_t *it = &ITEMS[idx];
    const char *val = (const char *)&s_set + it->off;
    switch (it->kind) {
    case IT_TEXT:
        snprintf(out, n, "%s", val[0] ? val : it->empty);
        break;
    case IT_SECRET:
        snprintf(out, n, "%s", val[0] ? "********" : it->empty);
        break;
    case IT_PORT:
        snprintf(out, n, "%u", s_set.sip.port);
        break;
    case IT_TRANSPORT:
        snprintf(out, n, "%s", s_set.sip.tcp ? "TCP" : "UDP");
        break;
    case IT_THEME:
        snprintf(out, n, "%s", display_theme_name(s_set.theme));
        break;
    case IT_RESET:
        snprintf(out, n, "%s", idx == u.set_sel && u.reset_ask ? "sure?" : "");
        break;
    }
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
        svc = s_set.sip.user;
    } else if (u.reg_code && u.reg_code != 503) {
        snprintf(tmp, sizeof tmp, "Reg failed %d", u.reg_code);
        svc = tmp;
    } else {
        svc = "Registering...";
    }
    const char *mark = inbox_unread() ? "[msg]" : "";
    int room = SCREEN_COLS - (SCREEN_TALL ? (int)strlen(mark) : 5);
    char name[SCREEN_COLS + 1];
    fit(name, room, svc);
    snprintf(s.status, sizeof s.status, "%-*s%s", room, name, mark);

    switch (u.st) {
    case UI_IDLE:
        set(s.title, sizeof s.title, u.registered ? "Ready" : "");
        set(s.lines[0], sizeof s.lines[0], u.net_up ? u.ip : "");
        if (inbox_unread()) {
            snprintf(s.lines[1], sizeof s.lines[1], "%d new message%s", inbox_unread(), inbox_unread() > 1 ? "s" : "");
        }
        set(s.left, sizeof s.left, u.last_number[0] ? "Redial" : "");
        set(s.right, sizeof s.right, inbox_count() ? "Inbox" : "Settings");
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
        snprintf(s.title, sizeof s.title, "%02d:%02d", secs / 60, secs % 60);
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
        // The beginning of the text: one line, on the LCD as many as there are.
        int starts[SCREEN_LINES];
        int n = wrap(m->text, starts, SCREEN_TALL ? SCREEN_LINES : 1);
        for (int i = 0; i < n; i++) {
            line_at(m->text, starts[i], s.lines[i]);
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
        char from[sizeof m->from + 5];
        snprintf(from, sizeof from, "From %s", m->from);
        // On the LCD a long number is shown without "From" rather than cut.
        fit(s.title, SCREEN_COLS, SCREEN_TALL && strlen(from) > SCREEN_COLS ? m->from : from);
        int starts[MSG_LINES];
        int n = wrap(m->text, starts, MSG_LINES);
        s.list = true;
        for (int i = 0; i < SCREEN_ROWS && u.msg_scroll + i < n; i++) {
            line_at(m->text, starts[u.msg_scroll + i], s.rows[i]);
        }
        set(s.left, sizeof s.left, "Call");
        set(s.right, sizeof s.right, "Back");
        break;
    }
    case UI_SET: {
        // A list, a few items at a time, the selected one highlighted.
        if (u.set_sel < u.set_top) {
            u.set_top = u.set_sel;
        } else if (u.set_sel >= u.set_top + SET_ITEMS) {
            u.set_top = u.set_sel - SET_ITEMS + 1;
        }
        snprintf(s.title, sizeof s.title, "Settings %d/%d", u.set_sel + 1, N_ITEMS);
        s.list = true;
        for (int i = 0; i < SET_ITEMS && u.set_top + i < N_ITEMS; i++) {
            const char *item = ITEMS[u.set_top + i].name;
            char *row = s.rows[i * ITEM_ROWS];
            char val[TE_MAX + 1];
            item_value(u.set_top + i, val, sizeof val);
#if SCREEN_TALL
            char shown[SCREEN_COLS + 1];
            fit(shown, SCREEN_COLS, val);
            snprintf(row, SCREEN_COLS + 1, "%s", item);
            snprintf(s.rows[i * ITEM_ROWS + 1], SCREEN_COLS + 1, "%*s", SCREEN_COLS, shown);
#else
            int left = SCREEN_COLS - (int)strlen(item) - 1;  // the value, right-aligned
            snprintf(row, SCREEN_COLS + 1, "%s %*.*s", item, left, left, val);
#endif
        }
        s.sel_row = (u.set_sel - u.set_top) * ITEM_ROWS;
        s.sel_n = ITEM_ROWS;
        item_kind_t kind = ITEMS[u.set_sel].kind;
        set(s.left, sizeof s.left, kind == IT_TRANSPORT || kind == IT_THEME ? "Change" : kind == IT_RESET ? "Reset" : "Edit");
        set(s.right, sizeof s.right, "Back");
        break;
    }
    case UI_EDIT: {
        const item_t *it = &ITEMS[u.set_sel];
        snprintf(s.title, sizeof s.title, "%-*s %3s", SCREEN_COLS - 4, it->name, te_mode_name(&u.te));
        // The text with the cursor in it ("_" at the end, "|" inside). A password shows only
        // the character just typed. When the text is too long, the part around the cursor.
        char shown[TE_MAX + 2];
        size_t len = strlen(u.te.buf), cur = u.te.cur;
        memcpy(shown, u.te.buf, cur);
        shown[cur] = cur == len ? '_' : '|';
        memcpy(shown + cur + 1, u.te.buf + cur, len - cur + 1);
        if (it->kind == IT_SECRET) {
            for (size_t i = 0; i <= len; i++) {
                bool fresh = i + 1 == cur && te_just_typed(&u.te, now_ms());
                if (i != cur && !fresh) {
                    shown[i] = '*';
                }
            }
        }
        const size_t cap = EDIT_ROWS * SCREEN_COLS;
        size_t from = cur + 1 > cap ? cur + 1 - cap : 0;
        s.list = true;
        for (size_t i = 0; i < EDIT_ROWS && from + i * SCREEN_COLS <= len; i++) {
            snprintf(s.rows[i], SCREEN_COLS + 1, "%s", shown + from + i * SCREEN_COLS);
        }
        if (!u.te.digits_only) {
            set(s.rows[SCREEN_ROWS - 1], SCREEN_COLS + 1, "*:abc/123  #:symbols");
        }
        set(s.left, sizeof s.left, "OK");
        set(s.right, sizeof s.right, "Del");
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

static void changed(const item_t *it)
{
    settings_save(&s_set);
    if (it->wifi) {
        u.wifi_dirty = true;
    } else {
        u.sip_dirty = true;
    }
}

static void settings_key(char k)
{
    const item_t *it = &ITEMS[u.set_sel];
    char *val = (char *)&s_set + it->off;
    bool ask = u.reset_ask;
    u.reset_ask = false;
    if (k == KEY_UP) {
        u.set_sel = (u.set_sel + N_ITEMS - 1) % N_ITEMS;
    } else if (k == KEY_DOWN) {
        u.set_sel = (u.set_sel + 1) % N_ITEMS;
    } else if (k == KEY_END) {
        u.st = UI_IDLE;  // changes are applied there (ui_task)
    } else if (k == KEY_CALL) {
        char port[8];
        switch (it->kind) {
        case IT_TEXT:
            te_begin(&u.te, val, it->size - 1, it->mode, false);
            u.st = UI_EDIT;
            break;
        case IT_SECRET:  // typed anew: the old one is never shown
            te_begin(&u.te, "", it->size - 1, it->mode, false);
            u.st = UI_EDIT;
            break;
        case IT_PORT:
            snprintf(port, sizeof port, "%u", s_set.sip.port);
            te_begin(&u.te, port, 5, TE_NUM, true);
            u.st = UI_EDIT;
            break;
        case IT_TRANSPORT:
            s_set.sip.tcp = !s_set.sip.tcp;
            changed(it);
            break;
        case IT_THEME:  // at once; nothing to register or join again
            s_set.theme = (s_set.theme + 1) % THEME_COUNT;
            settings_save(&s_set);
            display_set_theme(s_set.theme);
            break;
        case IT_RESET:
            if (!ask) {
                u.reset_ask = true;
                break;
            }
            settings_reset();
            settings_defaults(&s_set);
            display_set_theme(s_set.theme);
            u.sip_dirty = u.wifi_dirty = true;
            u.set_sel = 0;
            break;
        }
    }
}

static void edit_key(char k)
{
    const item_t *it = &ITEMS[u.set_sel];
    char *val = (char *)&s_set + it->off;
    te_result_t r = te_key(&u.te, k, now_ms());
    if (r == TE_EDITING) {
        return;
    }
    u.st = UI_SET;
    if (r == TE_CANCEL) {
        return;
    }
    if (it->kind == IT_PORT) {
        int port = atoi(u.te.buf);
        if (port >= 1 && port <= 65535 && port != s_set.sip.port) {
            s_set.sip.port = (uint16_t)port;
            changed(it);
        }
    } else if (it->kind == IT_SECRET && !u.te.buf[0]) {
        // nothing typed: keep the old one (an accidental Call must not wipe a password)
    } else if (strcmp(val, u.te.buf)) {
        snprintf(val, it->size, "%s", u.te.buf);
        changed(it);
    }
}

// Puts changed settings to work: register with the new account, join the new Wi-Fi.
static void apply_settings(void)
{
    s_configured = s_set.sip.server[0] && s_set.sip.user[0];
    if (u.wifi_dirty) {
        net_set_wifi(s_set.wifi_ssid, s_set.wifi_pass);
    }
    if (u.sip_dirty) {
        u.registered = false;
        u.reg_code = 0;
        if (s_sip_started) {
            sip_ua_reconfigure(&s_set.sip);
        } else if (u.net_up && s_configured) {
            s_sip_started = sip_ua_start(&s_set.sip, ui_post_sip) == ESP_OK;
        }
    }
    u.sip_dirty = u.wifi_dirty = false;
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
    // Navigation keys double the Call / End keys where the meaning is the same: in lists OK and
    // Right open and Left goes back; while dialling OK calls and Left deletes a digit. (Text
    // entry handles them itself, and OK never answers or ends a call.)
    if (u.st == UI_INBOX || u.st == UI_SET) {
        k = (k == KEY_OK || k == KEY_RIGHT) ? KEY_CALL : k == KEY_LEFT ? KEY_END : k;
    } else if (u.st == UI_MSG) {
        k = k == KEY_LEFT ? KEY_END : k;
    } else if (u.st == UI_DIAL) {
        k = k == KEY_OK ? KEY_CALL : k == KEY_LEFT ? KEY_END : k;
    }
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
        } else if (k == KEY_UP) {
            u.st = UI_INBOX;
            u.msg_sel = 0;
        } else if (k == KEY_DOWN || k == KEY_OK) {
            u.st = UI_SET;
            u.set_sel = 0;
            u.set_top = 0;
            u.reset_ask = false;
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
    case UI_SET:
        settings_key(k);
        break;
    case UI_EDIT:
        edit_key(k);
        break;
    case UI_MSG: {
        const inbox_msg_t *m = inbox_get(u.msg_sel);
        int starts[MSG_LINES];
        int n = m ? wrap(m->text, starts, MSG_LINES) : 0;
        if (k == KEY_UP && u.msg_scroll > 0) {
            u.msg_scroll--;
        } else if (k == KEY_DOWN && u.msg_scroll + SCREEN_ROWS < n) {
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
        s_sip_started = sip_ua_start(&s_set.sip, ui_post_sip) == ESP_OK;
        if (!s_sip_started) {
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
        if (u.st == UI_IDLE && (u.sip_dirty || u.wifi_dirty)) {
            apply_settings();
        }
        render();
    }
}

// ---------------------------------------------------------------- API

void ui_start(const settings_t *set)
{
    s_set = *set;
    s_configured = s_set.sip.server[0] && s_set.sip.user[0];
    if (!s_configured) {
        ESP_LOGW(TAG, "no SIP account: set it in the settings menu (Down) or in sdkconfig.local");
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
