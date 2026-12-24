#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "esp_check.h"
#include "esp_log.h"
#include "sdkconfig.h"
#include "display.h"
#include "render.h"

static screen_t s_last;
static SemaphoreHandle_t s_lock;

#if CONFIG_PHONE_DISPLAY_LCD

#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "esp_heap_caps.h"
#include "esp_lcd_ili9341.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "freertos/task.h"

static const char *TAG = "display";

// The LCD is sent in strips of 8 framebuffer rows, and of those only the columns that changed.
#define STRIP_ROWS 8
#define STRIP_BYTES (LCD_W * STRIP_ROWS * LCD_SCALE * 2)

static esp_lcd_panel_handle_t s_panel;
static uint8_t *s_strip;                  // pixels being sent (DMA memory)
static SemaphoreHandle_t s_sent;          // given when s_strip may be reused
static uint8_t s_shown[sizeof render_fb]; // what the LCD shows now
static bool s_shown_valid;                // false: send everything
static theme_t s_theme;

#if CONFIG_PHONE_LCD_INIT_WAVESHARE
// The register values of Waveshare's own driver for the 2.4" module (LCD_2inch4). B6 matters
// most: its A2 (the component's default is 82) reverses the source driver, which mirrors the
// picture, and Waveshare's memory access setting (36 = 08: BGR, not mirrored) relies on it.
static const ili9341_lcd_init_cmd_t WAVESHARE_INIT[] = {
#define CMD(c, ...) {c, (const uint8_t[]){__VA_ARGS__}, sizeof((const uint8_t[]){__VA_ARGS__}), 0}
    CMD(0xCF, 0x00, 0xC1, 0x30),
    CMD(0xED, 0x64, 0x03, 0x12, 0x81),
    CMD(0xE8, 0x85, 0x00, 0x79),
    CMD(0xCB, 0x39, 0x2C, 0x00, 0x34, 0x02),
    CMD(0xF7, 0x20),
    CMD(0xEA, 0x00, 0x00),
    CMD(0xC0, 0x1D),
    CMD(0xC1, 0x12),
    CMD(0xC5, 0x33, 0x3F),
    CMD(0xC7, 0x92),
    CMD(0xB1, 0x00, 0x12),
    CMD(0xB6, 0x0A, 0xA2),
    CMD(0x44, 0x02),
    CMD(0xF2, 0x00),
    CMD(0x26, 0x01),
    CMD(0xE0, 0x0F, 0x22, 0x1C, 0x1B, 0x08, 0x0F, 0x48, 0xB8, 0x34, 0x05, 0x0C, 0x09, 0x0F, 0x07, 0x00),
    CMD(0xE1, 0x00, 0x23, 0x24, 0x07, 0x10, 0x07, 0x38, 0x47, 0x4B, 0x0A, 0x13, 0x06, 0x30, 0x38, 0x0F),
};
#endif

static bool IRAM_ATTR strip_sent(esp_lcd_panel_io_handle_t io, esp_lcd_panel_io_event_data_t *ev, void *ctx)
{
    BaseType_t woken = pdFALSE;
    xSemaphoreGiveFromISR(s_sent, &woken);
    return woken == pdTRUE;
}

static void panel_update(void)
{
    if (!s_panel) {
        return;
    }
    for (int y = 0; y < FB_H; y += STRIP_ROWS) {
        int x = 0, w = FB_W;
        if (s_shown_valid && !render_changed(s_shown, y, &x, &w)) {
            continue;
        }
        if (xSemaphoreTake(s_sent, pdMS_TO_TICKS(500)) != pdTRUE) {
            ESP_LOGE(TAG, "LCD transfer did not finish");
            s_shown_valid = false;
            return;
        }
        render_rgb565(x, y, w, STRIP_ROWS, s_theme, s_strip);
        if (esp_lcd_panel_draw_bitmap(s_panel, x * LCD_SCALE, y * LCD_SCALE, (x + w) * LCD_SCALE,
                                      (y + STRIP_ROWS) * LCD_SCALE, s_strip) != ESP_OK) {
            ESP_LOGE(TAG, "LCD transfer failed");
            xSemaphoreGive(s_sent);
            s_shown_valid = false;
            return;
        }
    }
    memcpy(s_shown, render_fb, sizeof s_shown);
    s_shown_valid = true;
}

static esp_err_t panel_init(void)
{
    s_sent = xSemaphoreCreateBinary();
    s_strip = heap_caps_malloc(STRIP_BYTES, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    if (!s_sent || !s_strip) {
        return ESP_ERR_NO_MEM;
    }
    xSemaphoreGive(s_sent);
#if CONFIG_PHONE_LCD_BL >= 0
    gpio_config_t bl = {.pin_bit_mask = 1ULL << CONFIG_PHONE_LCD_BL, .mode = GPIO_MODE_OUTPUT};
    ESP_RETURN_ON_ERROR(gpio_config(&bl), TAG, "backlight pin");
    gpio_set_level(CONFIG_PHONE_LCD_BL, 0);
#endif
    const spi_bus_config_t bus = ILI9341_PANEL_BUS_SPI_CONFIG(CONFIG_PHONE_LCD_CLK, CONFIG_PHONE_LCD_DIN, STRIP_BYTES);
    ESP_RETURN_ON_ERROR(spi_bus_initialize(SPI2_HOST, &bus, SPI_DMA_CH_AUTO), TAG, "SPI bus");
    esp_lcd_panel_io_spi_config_t io_cfg = ILI9341_PANEL_IO_SPI_CONFIG(CONFIG_PHONE_LCD_CS, CONFIG_PHONE_LCD_DC, strip_sent, NULL);
    io_cfg.pclk_hz = CONFIG_PHONE_LCD_MHZ * 1000 * 1000;
    esp_lcd_panel_io_handle_t io;
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_io_spi(SPI2_HOST, &io_cfg, &io), TAG, "SPI device");
#if CONFIG_PHONE_LCD_INIT_WAVESHARE
    ili9341_vendor_config_t vendor = {
        .init_cmds = WAVESHARE_INIT,
        .init_cmds_size = sizeof WAVESHARE_INIT / sizeof WAVESHARE_INIT[0],
    };
#endif
    esp_lcd_panel_dev_config_t dev = {
        .reset_gpio_num = CONFIG_PHONE_LCD_RST,
        .rgb_ele_order = LCD_RGB_ELEMENT_ORDER_BGR,
        .bits_per_pixel = 16,
#if CONFIG_PHONE_LCD_INIT_WAVESHARE
        .vendor_config = &vendor,
#endif
    };
    esp_lcd_panel_handle_t p;
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_ili9341(io, &dev, &p), TAG, "panel");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_reset(p), TAG, "reset");
    // After a restart without power-off the LCD was awake, and then needs 120 ms from reset to
    // the "sleep out" that init begins with.
    vTaskDelay(pdMS_TO_TICKS(120));
    ESP_RETURN_ON_ERROR(esp_lcd_panel_init(p), TAG, "init");
    bool mirror_x = false, mirror_y = false, invert = false;
#if CONFIG_PHONE_LCD_MIRROR_X
    mirror_x = true;
#endif
#if CONFIG_PHONE_LCD_MIRROR_Y
    mirror_y = true;
#endif
#if CONFIG_PHONE_LCD_INVERT
    invert = true;
#endif
    ESP_RETURN_ON_ERROR(esp_lcd_panel_mirror(p, mirror_x, mirror_y), TAG, "mirror");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_invert_color(p, invert), TAG, "invert");
    s_panel = p;
    panel_update();  // an empty screen, before the LCD shows its random memory
    ESP_RETURN_ON_ERROR(esp_lcd_panel_disp_on_off(p, true), TAG, "display on");
#if CONFIG_PHONE_LCD_BL >= 0
    gpio_set_level(CONFIG_PHONE_LCD_BL, 1);
#endif
    return ESP_OK;
}

#elif CONFIG_PHONE_DISPLAY_OLED

#include "driver/i2c_master.h"
#include "esp_lcd_io_i2c.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_ssd1306.h"
#include "esp_lcd_panel_vendor.h"

static const char *TAG = "display";
static esp_lcd_panel_handle_t s_panel;
#if CONFIG_PHONE_OLED_ROTATE_180
#define IS_ROTATED true
#else
#define IS_ROTATED false
#endif

static void panel_update(void)
{
    if (s_panel) {
        esp_lcd_panel_draw_bitmap(s_panel, 0, 0, FB_W, FB_H, render_fb);
    }
}

static esp_err_t panel_init(void)
{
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
    esp_lcd_panel_ssd1306_config_t ssd_cfg = {.height = FB_H};
    esp_lcd_panel_dev_config_t panel_cfg = {
        .bits_per_pixel = 1,
        .reset_gpio_num = -1,
        .vendor_config = &ssd_cfg,
    };
    esp_lcd_panel_handle_t p;
    ESP_RETURN_ON_ERROR(i2c_new_master_bus(&bus_cfg, &bus), TAG, "I2C bus");
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_io_i2c(bus, &io_cfg, &io), TAG, "I2C device");
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_ssd1306(io, &panel_cfg, &p), TAG, "panel");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_reset(p), TAG, "reset");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_init(p), TAG, "init (check wiring and address 0x%02x)", CONFIG_PHONE_OLED_ADDR);
    ESP_RETURN_ON_ERROR(esp_lcd_panel_mirror(p, IS_ROTATED, IS_ROTATED), TAG, "mirror");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_disp_on_off(p, true), TAG, "display on");
    s_panel = p;
    return ESP_OK;
}

#endif

#if CONFIG_PHONE_CONSOLE_SCREEN
static void console_row(char border, const char *text)
{
    printf("%c%-21.21s|\n", border, text);
}

static void print_console(const screen_t *s)
{
    printf("\n+---------------------+\n");
    console_row('|', s->status);
    printf("|---------------------|\n");
    console_row('|', s->title);
    // Three rows, more on the LCD if they are used.
    if (s->list) {
        int n = SCREEN_ROWS;
        while (n > 3 && !s->rows[n - 1][0]) {
            n--;
        }
        for (int i = 0; i < n; i++) {
            // A highlighted row is marked with ">" in place of the left border.
            console_row(i >= s->sel_row && i < s->sel_row + s->sel_n ? '>' : '|', s->rows[i]);
        }
    } else {
        console_row('|', s->big);
        for (int i = 0; i < SCREEN_LINES && (i < 2 || s->lines[i][0]); i++) {
            console_row('|', s->lines[i]);
        }
    }
    printf("|%-10.10s %10.10s|\n", s->left, s->right);
    printf("+---------------------+\n");
    fflush(stdout);
}
#endif

void display_init(theme_t theme)
{
    s_lock = xSemaphoreCreateMutex();
#if CONFIG_PHONE_DISPLAY_LCD
    s_theme = theme;
#endif
#if !CONFIG_PHONE_DISPLAY_NONE
    if (panel_init() != ESP_OK) {
        ESP_LOGE(TAG, "display init failed, going on without it");
        s_panel = NULL;
    }
#endif
}

void display_show(const screen_t *s)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (memcmp(s, &s_last, sizeof *s) != 0) {
        s_last = *s;
#if !CONFIG_PHONE_DISPLAY_NONE
        render_screen(s);
        panel_update();
#endif
#if CONFIG_PHONE_CONSOLE_SCREEN
        print_console(s);
#endif
    }
    xSemaphoreGive(s_lock);
}

void display_set_theme(theme_t theme)
{
#if CONFIG_PHONE_DISPLAY_LCD
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (theme != s_theme) {
        s_theme = theme;
        s_shown_valid = false;
        panel_update();
    }
    xSemaphoreGive(s_lock);
#endif
}
