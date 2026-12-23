// Runs the real UI (ui.c, textedit.c, render.c) on the PC, without ESP-IDF, and writes its
// screens as images. Built and run by render_screens.py, which also makes the empty headers
// that stand in for ESP-IDF's.

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// ---------------------------------------------------------------- the ESP-IDF calls ui.c makes
typedef int esp_err_t;
typedef void *QueueHandle_t;
#define ESP_OK 0
#define pdTRUE 1
#define portMAX_DELAY 0
#define pdMS_TO_TICKS(ms) (ms)
#define ESP_LOGI(...) (void)TAG
#define ESP_LOGW(...) (void)TAG
#define ESP_LOGE(...) (void)TAG
#define xQueueCreate(n, size) NULL
#define xQueueSend(q, ev, wait) (void)(ev)
#define xQueueReceive(q, ev, wait) 0
#define xTaskCreate(...) (void)0
static int64_t s_now_us;
static int64_t esp_timer_get_time(void) { return s_now_us; }

#include "../main/ui.c"
#ifndef OLD_CODE  // set when comparing with a version from before render.c
#include "../main/render.h"
#endif

// ---------------------------------------------------------------- the rest of the phone
esp_err_t sip_ua_start(const sip_config_t *cfg, sip_event_cb_t cb) { return ESP_OK; }
void sip_ua_reconfigure(const sip_config_t *cfg) {}
void sip_ua_call(const char *number) {}
void sip_ua_answer(void) {}
void sip_ua_hangup(void) {}
void sip_ua_dtmf(char digit) {}
void net_set_wifi(const char *ssid, const char *password) {}
void settings_defaults(settings_t *s) {}
void settings_save(const settings_t *s) {}
void settings_reset(void) {}

static inbox_msg_t s_inbox[INBOX_MAX];
static int s_inbox_n;
void inbox_init(void) {}
int inbox_count(void) { return s_inbox_n; }
int inbox_unread(void)
{
    int n = 0;
    for (int i = 0; i < s_inbox_n; i++) {
        n += s_inbox[i].unread;
    }
    return n;
}
const inbox_msg_t *inbox_get(int i) { return i >= 0 && i < s_inbox_n ? &s_inbox[i] : NULL; }
void inbox_mark_read(int i) { s_inbox[i].unread = false; }
void inbox_delete(int i)
{
    if (i < s_inbox_n) {
        memmove(&s_inbox[i], &s_inbox[i + 1], (s_inbox_n - i - 1) * sizeof s_inbox[0]);
        s_inbox_n--;
    }
}
int inbox_add(const char *from, const char *text, const char *concat)
{
    memmove(&s_inbox[1], &s_inbox[0], (INBOX_MAX - 1) * sizeof s_inbox[0]);
    s_inbox_n += s_inbox_n < INBOX_MAX;
    s_inbox[0] = (inbox_msg_t){.seq = 1 + rand(), .unread = true};
    snprintf(s_inbox[0].from, sizeof s_inbox[0].from, "%s", from);
    snprintf(s_inbox[0].text, sizeof s_inbox[0].text, "%s", text);
    return 0;
}

// ---------------------------------------------------------------- the display
#ifndef CUSTOM_DISPLAY
static const char *s_dir;
static theme_t s_theme;
static screen_t s_screen;
void display_show(const screen_t *s) { s_screen = *s; }
void display_set_theme(theme_t theme) { s_theme = theme; }

// The current screen as <dir>/<name>.ppm, as the display would get it.
static void shot(const char *name)
{
    render();
    render_screen(&s_screen);
    char path[512];
    snprintf(path, sizeof path, "%s/%s.ppm", s_dir, name);
    FILE *f = fopen(path, "wb");
    if (!f) {
        perror(path);
        exit(1);
    }
#if CONFIG_PHONE_DISPLAY_LCD
    static uint8_t rgb565[LCD_W * LCD_H * 2];
    render_rgb565(0, 0, FB_W, FB_H, s_theme, rgb565);
    fprintf(f, "P6 %d %d 255\n", LCD_W, LCD_H);
    for (int i = 0; i < LCD_W * LCD_H; i++) {
        int c = rgb565[2 * i] << 8 | rgb565[2 * i + 1];
        fputc((c >> 11) * 255 / 31, f);
        fputc(((c >> 5) & 63) * 255 / 63, f);
        fputc((c & 31) * 255 / 31, f);
    }
#else
    fprintf(f, "P6 %d %d 255\n", FB_W, FB_H);
    for (int y = 0; y < FB_H; y++) {
        for (int x = 0; x < FB_W; x++) {
            int v = (render_fb[x + y / 8 * FB_W] >> (y & 7)) & 1 ? 255 : 0;
            fprintf(f, "%c%c%c", v, v, v);
        }
    }
#endif
    fclose(f);
}
#endif

// ---------------------------------------------------------------- the scenes
static void keys(const char *k)
{
    for (; *k; k++) {
        s_now_us += 100000;
        on_key(*k);
        render();
    }
}

static void sip(sip_ev_type_t type, int code, const char *peer, const char *text)
{
    sip_event_t e = {.type = type, .code = code, .registered = true, .codec = "AMR-WB"};
    snprintf(e.peer, sizeof e.peer, "%s", peer);
    snprintf(e.text, sizeof e.text, "%s", text);
    on_sip(&e);
}

static void scenes(void)
{
    s_now_us = 100000000;
    s_configured = true;
    s_set = (settings_t){.sip = {.server = "192.168.178.123", .port = 5060, .user = "phone", .password = "secret", .tcp = true},
                         .wifi_ssid = "A network with a name 32 letters", .wifi_pass = "secret"};
    shot("01-no-network");
    on_net(true, "192.168.178.45");
    shot("02-registering");
    sip(SIP_EV_REG, 200, "", "");
    shot("03-idle");

    keys("0301");
    shot("04-dial-short");
    keys("2345678");
    shot("05-dial-long");
    keys("901234567890123456789012345");
    shot("06-dial-longest");
    keys("EEEEEEEEEEEEEEEEEEEEEC");
    shot("07-calling");
    sip(SIP_EV_PROGRESS, 180, "", "");
    shot("08-ringing");
    sip(SIP_EV_ENDED, 404, "", "");
    shot("09-ended");
    keys("E");

    sip(SIP_EV_INCOMING, 0, "+4915112345678", "");
    shot("10-incoming-number");
    sip(SIP_EV_INCOMING, 0, "Anna Schmidt", "");
    shot("11-incoming-name");
    sip(SIP_EV_INCOMING, 0, "Praxis Dr. Christopher Mustermann-Beispielhaus", "");
    shot("12-incoming-long-name");
    sip(SIP_EV_ANSWERED, 0, "", "");
    s_now_us += 83000000;
    keys("12345678901234567890123");
    shot("13-in-call");
    sip(SIP_EV_ENDED, 0, "", "");
    keys("E");

    sip(SIP_EV_MESSAGE, 0, "+491511234567890", "Hello, are you coming tonight? We start at seven, bring something to drink. "
        "The address is Musterstrasse 12, second floor, ring at Schmidt. If you are late, call me: the bell "
        "does not always work. See you later, and drive carefully!");
    sip(SIP_EV_MESSAGE, 0, "Mailbox", "You have 1 new voice message.");
    shot("14-idle-messages");
    keys("U");
    shot("15-inbox-short");
    keys("D");
    shot("16-inbox-long");
    keys("O");
    shot("17-message");
    keys("DDDDDDDDDDDDDDDDDDDD");
    shot("18-message-end");
    keys("EE");

    keys("O");
    shot("19-settings");
    keys("DDDD");
    shot("20-settings-user");
    keys("DDDD");
    shot("21-settings-wifi");
    keys("UUUUUUUUO");
    shot("22-edit-server");
    keys("E");
    keys("*2**1112****3L");
    shot("23-edit-cursor");
    keys("O");
#if CONFIG_PHONE_DISPLAY_LCD
    keys("UUOOOU");  // the colours: once through all of them
    keys("D");
    static const char *const NAMES[] = {"30-green", "31-grey-green", "32-white", "33-amber"};
    for (int i = 0; i < 4; i++) {
        shot(NAMES[i]);
        keys("O");
    }
#endif
    keys("E");
    s_set.sip.user[0] = 0;
    snprintf(s_set.sip.user, sizeof s_set.sip.user, "a.very.long.user.name.for.sip");
    sip(SIP_EV_REG, 200, "", "");
    shot("24-long-user");
    s_inbox_n = 0;
    keys("U");
    shot("25-inbox-empty");
}

#ifndef CUSTOM_DISPLAY
int main(int argc, char **argv)
{
    s_dir = argv[1];
    scenes();
    return 0;
}
#endif
