#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "esp_log.h"
#include "sdkconfig.h"
#include "display.h"

#if CONFIG_PHONE_DISPLAY_OLED
#include "driver/i2c_master.h"
#include "esp_lcd_io_i2c.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_ssd1306.h"
#include "esp_lcd_panel_vendor.h"
#endif

#define W 128
#define H 64

#if CONFIG_PHONE_DISPLAY_OLED
static const char *TAG = "display";
#endif
extern const uint8_t font5x7[95][5];

static uint8_t s_fb[W * H / 8];  // SSD1306 page layout: byte = 8 vertical pixels
static screen_t s_last;
static SemaphoreHandle_t s_lock;

#if CONFIG_PHONE_DISPLAY_OLED
static esp_lcd_panel_handle_t s_panel;
#if CONFIG_PHONE_OLED_ROTATE_180
#define IS_ROTATED true
#else
#define IS_ROTATED false
#endif
#endif

static void px(int x, int y, bool on)
{
    if (x < 0 || x >= W || y < 0 || y >= H) {
        return;
    }
    uint8_t *b = &s_fb[x + (y / 8) * W];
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

// Draws text with the 5x7 font at scale 1 or 2. Returns the width in pixels.
static int text(int x, int y, const char *s, int scale, bool invert)
{
    int x0 = x;
    for (; *s; s++) {
        unsigned char c = (unsigned char)*s;
        if (c < 0x20 || c > 0x7E) {
            c = '?';
        }
        const uint8_t *g = font5x7[c - 0x20];
        for (int col = 0; col < 6; col++) {
            uint8_t bits = col < 5 ? g[col] : 0;
            for (int row = 0; row < 8; row++) {
                bool on = ((bits >> row) & 1) != invert;
                for (int dx = 0; dx < scale; dx++) {
                    for (int dy = 0; dy < scale; dy++) {
                        px(x + col * scale + dx, y + row * scale + dy, on);
                    }
                }
            }
        }
        x += 6 * scale;
    }
    return x - x0;
}

static int text_width(const char *s, int scale)
{
    return (int)strlen(s) * 6 * scale;
}

static void render(const screen_t *s)
{
    memset(s_fb, 0, sizeof s_fb);
    text(0, 0, s->status, 1, false);
    fill(0, 9, W, 1, true);
    text((W - text_width(s->title, 1)) / 2, 12, s->title, 1, false);

    size_t bl = strlen(s->big);
    if (s->sel_row) {
        fill(0, 32 + 8 * (s->sel_row - 1), W, 8, true);  // the selected row: white bar, dark text
    }
    if (s->big_plain) {
        text(0, 32, s->big, 1, s->sel_row == 1);  // directly above lines[0]: three text lines in a row
    } else if (bl <= 10) {
        text((W - text_width(s->big, 2)) / 2, 22, s->big, 2, false);
    } else {
        // Too long for double size: single size, showing the end (the digits just typed).
        const char *tail = bl > SCREEN_COLS ? s->big + bl - SCREEN_COLS : s->big;
        text((W - text_width(tail, 1)) / 2, 26, tail, 1, false);
    }
    text(0, 40, s->lines[0], 1, s->sel_row == 2);
    text(0, 48, s->lines[1], 1, s->sel_row == 3);
    if (s->left[0]) {
        fill(0, 56, text_width(s->left, 1) + 2, 8, true);
        text(1, 56, s->left, 1, true);
    }
    if (s->right[0]) {
        int w = text_width(s->right, 1) + 2;
        fill(W - w, 56, w, 8, true);
        text(W - w + 1, 56, s->right, 1, true);
    }
}

static void print_console(const screen_t *s)
{
    printf("\n+---------------------+\n");
    printf("|%-21.21s|\n", s->status);
    printf("|---------------------|\n");
    printf("|%-21.21s|\n", s->title);
    // The highlighted row is marked with ">" in place of the left border.
    printf("%c%-21.21s|\n", s->sel_row == 1 ? '>' : '|', s->big);
    printf("%c%-21.21s|\n", s->sel_row == 2 ? '>' : '|', s->lines[0]);
    printf("%c%-21.21s|\n", s->sel_row == 3 ? '>' : '|', s->lines[1]);
    printf("|%-10.10s %10.10s|\n", s->left, s->right);
    printf("+---------------------+\n");
    fflush(stdout);
}

void display_init(void)
{
    s_lock = xSemaphoreCreateMutex();
#if CONFIG_PHONE_DISPLAY_OLED
    i2c_master_bus_handle_t bus;
    i2c_master_bus_config_t bus_cfg = {
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .i2c_port = 0,
        .sda_io_num = CONFIG_PHONE_OLED_SDA,
        .scl_io_num = CONFIG_PHONE_OLED_SCL,
        .flags.enable_internal_pullup = true,
    };
    esp_lcd_panel_io_handle_t io;
    esp_lcd_panel_io_i2c_config_t io_cfg = {
        .dev_addr = CONFIG_PHONE_OLED_ADDR,
        .scl_speed_hz = 400000,
        .control_phase_bytes = 1,
        .lcd_cmd_bits = 8,
        .lcd_param_bits = 8,
        .dc_bit_offset = 6,
    };
    esp_lcd_panel_ssd1306_config_t ssd_cfg = {.height = H};
    esp_lcd_panel_dev_config_t panel_cfg = {
        .bits_per_pixel = 1,
        .reset_gpio_num = -1,
        .vendor_config = &ssd_cfg,
    };
    if (i2c_new_master_bus(&bus_cfg, &bus) != ESP_OK ||
        esp_lcd_new_panel_io_i2c(bus, &io_cfg, &io) != ESP_OK ||
        esp_lcd_new_panel_ssd1306(io, &panel_cfg, &s_panel) != ESP_OK ||
        esp_lcd_panel_reset(s_panel) != ESP_OK || esp_lcd_panel_init(s_panel) != ESP_OK ||
        esp_lcd_panel_mirror(s_panel, IS_ROTATED, IS_ROTATED) != ESP_OK ||
        esp_lcd_panel_disp_on_off(s_panel, true) != ESP_OK) {
        ESP_LOGE(TAG, "OLED init failed (check wiring and address 0x%02x)", CONFIG_PHONE_OLED_ADDR);
        s_panel = NULL;
    }
#endif
}

void display_show(const screen_t *s)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (memcmp(s, &s_last, sizeof *s) != 0) {
        s_last = *s;
        render(s);
#if CONFIG_PHONE_DISPLAY_OLED
        if (s_panel) {
            esp_lcd_panel_draw_bitmap(s_panel, 0, 0, W, H, s_fb);
        }
#endif
        print_console(s);
    }
    xSemaphoreGive(s_lock);
}
