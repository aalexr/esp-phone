#include <string.h>
#include "render.h"

extern const uint8_t font5x7[95][5];

uint8_t render_fb[FB_W * FB_H / 8];

static void px(int x, int y, bool on)
{
    if (x < 0 || x >= FB_W || y < 0 || y >= FB_H) {
        return;
    }
    uint8_t *b = &render_fb[x + (y / 8) * FB_W];
    if (on) {
        *b |= 1 << (y & 7);
    } else {
        *b &= ~(1 << (y & 7));
    }
}

static void fill(int x0, int y0, int w, int h, bool on)
{
    for (int y = y0; y < y0 + h; y++) {
        for (int x = x0; x < x0 + w; x++) {
            px(x, y, on);
        }
    }
}

// Draws up to n characters with the 5x7 font at scale 1 or 2. Only the letters' own pixels: the
// background is empty already, or filled where "invert" is set.
static void text_n(int x, int y, const char *s, int n, int scale, bool invert)
{
    for (; *s && n > 0; s++, n--) {
        unsigned char c = (unsigned char)*s;
        if (c < 0x20 || c > 0x7E) {
            c = '?';
        }
        const uint8_t *g = font5x7[c - 0x20];
        for (int col = 0; col < 5; col++) {
            for (int row = 0; row < 8; row++) {
                if ((g[col] >> row) & 1) {
                    fill(x + col * scale, y + row * scale, scale, scale, !invert);
                }
            }
        }
        x += 6 * scale;
    }
}

static void text(int x, int y, const char *s, int scale, bool invert)
{
    text_n(x, y, s, (int)strlen(s), scale, invert);
}

static int text_width(const char *s, int scale)
{
    return (int)strlen(s) * 6 * scale;
}

static void text_centred(int y, const char *s, int scale)
{
    text((FB_W - text_width(s, scale)) / 2, y, s, scale, false);
}

static bool selected(const screen_t *s, int row)
{
    return row >= s->sel_row && row < s->sel_row + s->sel_n;
}

// Text rows from y0 on, "step" pixels apart; the selected ones as a bar with inverted text.
static void rows(const screen_t *s, int y0, int step)
{
    for (int i = 0; i < SCREEN_ROWS; i++) {
        int y = y0 + i * step;
        if (selected(s, i)) {
            fill(0, y - (step - 8) / 2, FB_W, step, true);
        }
        text(0, y, s->rows[i], 1, selected(s, i));
    }
}

// Soft-key hints: inverted boxes in the bottom corners, "pad" pixels higher than the text on
// both sides.
static void soft_keys(const screen_t *s, int pad)
{
    int h = 8 + 2 * pad, y = FB_H - h;
    if (s->left[0]) {
        fill(0, y, text_width(s->left, 1) + 2 + 2 * pad, h, true);
        text(1 + pad, y + pad, s->left, 1, true);
    }
    if (s->right[0]) {
        int w = text_width(s->right, 1) + 2 + 2 * pad;
        fill(FB_W - w, y, w, h, true);
        text(FB_W - w + 1 + pad, y + pad, s->right, 1, true);
    }
}

#if CONFIG_PHONE_DISPLAY_LCD

#define BIG_ROWS 3

typedef struct {
    int start[BIG_ROWS], len[BIG_ROWS];
    int n;
} layout_t;

// Breaks s into rows of up to cols characters: at spaces, or anywhere if "anywhere" is set.
// Returns false if that takes more than BIG_ROWS rows.
static bool lay_out(const char *s, int cols, bool anywhere, layout_t *l)
{
    int pos = 0, len = (int)strlen(s);
    l->n = 0;
    while (pos < len) {
        int n = len - pos;
        if (n > cols) {
            n = cols;
            if (!anywhere) {
                while (n > 0 && s[pos + n] != ' ') {
                    n--;
                }
            }
        }
        if (n == 0 || l->n == BIG_ROWS) {
            return false;
        }
        l->start[l->n] = pos;
        l->len[l->n++] = n;
        pos += n;
        while (s[pos] == ' ') {
            pos++;
        }
    }
    return true;
}

// The number or name: double size over up to three rows, else single size. Numbers fill their
// rows from the left (digits already typed stay where they are); names break between words.
static void big(const char *s)
{
    layout_t l;
    bool number = s[strspn(s, "0123456789+*#")] == 0;
    int scale = 2;
    if (!lay_out(s, FB_W / 12, number, &l)) {
        scale = 1;
        if (!lay_out(s, FB_W / 6, false, &l)) {
            lay_out(s, FB_W / 6, true, &l);  // always fits: 47 characters, 60 places
        }
    }
    int step = scale == 2 ? 19 : 12;
    int y = 57 - (l.n * step) / 2;
    for (int i = 0; i < l.n; i++) {
        int x = number && l.n > 1 ? 0 : (FB_W - l.len[i] * 6 * scale) / 2;
        text_n(x, y + i * step, s + l.start[i], l.len[i], scale, false);
    }
}

void render_screen(const screen_t *s)
{
    memset(render_fb, 0, sizeof render_fb);
    text(0, 1, s->status, 1, false);
    fill(0, 10, FB_W, 1, true);
    if (s->list) {
        text_centred(14, s->title, 1);
        rows(s, 28, 12);
    } else {
        if (s->big[0]) {
            text_centred(16, s->title, 1);
            big(s->big);
        } else {
            big(s->title);  // nothing else to show: idle, empty inbox
        }
        for (int i = 0; i < SCREEN_LINES; i++) {
            text(0, 92 + i * 12, s->lines[i], 1, false);
        }
    }
    soft_keys(s, 2);
}

// The framebuffer's set pixels are the text.
static const struct {
    uint16_t text, back;
} COLOURS[THEME_COUNT] = {
#define RGB(r, g, b) (uint16_t)(((r) >> 3) << 11 | ((g) >> 2) << 5 | (b) >> 3)
    [THEME_GREY_GREEN] = {RGB(0x20, 0x2C, 0x1C), RGB(0xA4, 0xB4, 0x8C)},
    [THEME_WHITE] = {RGB(0x00, 0x00, 0x00), RGB(0xFF, 0xFF, 0xFF)},
    [THEME_AMBER] = {RGB(0xFF, 0xB0, 0x00), RGB(0x00, 0x00, 0x00)},
    [THEME_GREEN] = {RGB(0x40, 0xFF, 0x40), RGB(0x00, 0x00, 0x00)},
};

bool render_changed(const uint8_t *shown, int y, int *x, int *w)
{
    const uint8_t *now = &render_fb[y / 8 * FB_W], *old = &shown[y / 8 * FB_W];
    int a = 0, b = FB_W;
    while (a < b && now[a] == old[a]) {
        a++;
    }
    while (b > a && now[b - 1] == old[b - 1]) {
        b--;
    }
    *x = a;
    *w = b - a;
    return b > a;
}

void render_rgb565(int x0, int y, int w, int h, theme_t theme, uint8_t *out)
{
    for (int ly = y * LCD_SCALE; ly < (y + h) * LCD_SCALE; ly++) {
        int fy = ly / LCD_SCALE;
        const uint8_t *page = &render_fb[(fy / 8) * FB_W];
        for (int x = x0; x < x0 + w; x++) {
            uint16_t c = (page[x] >> (fy & 7)) & 1 ? COLOURS[theme].text : COLOURS[theme].back;
            for (int i = 0; i < LCD_SCALE; i++) {
                *out++ = c >> 8;
                *out++ = c & 0xFF;
            }
        }
    }
}

#else  // 128x64

void render_screen(const screen_t *s)
{
    memset(render_fb, 0, sizeof render_fb);
    text(0, 0, s->status, 1, false);
    fill(0, 9, FB_W, 1, true);
    text_centred(12, s->title, 1);
    if (s->list) {
        rows(s, 32, 8);
    } else {
        if (strlen(s->big) <= 10) {
            text_centred(22, s->big, 2);
        } else {
            text_centred(26, s->big, 1);
        }
        text(0, 40, s->lines[0], 1, false);
        text(0, 48, s->lines[1], 1, false);
    }
    soft_keys(s, 0);
}

#endif

const char *display_theme_name(theme_t theme)
{
    static const char *const NAMES[THEME_COUNT] = {
        [THEME_GREY_GREEN] = "Grey-green",
        [THEME_WHITE] = "Black on white",
        [THEME_AMBER] = "Amber on black",
        [THEME_GREEN] = "Green on black",
    };
    return NAMES[theme];
}
