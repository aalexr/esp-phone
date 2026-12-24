#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "driver/uart.h"
#include "esp_log.h"
#include "sdkconfig.h"
#include "keypad.h"

static const char *TAG = "keypad";
static key_cb_t s_cb;

#if CONFIG_PHONE_KEYPAD_GPIO
#include "esp_rom_sys.h"

// Pins (DevKitC-1 N16R8), all on the board's right header; the display has the left one (4-7).
// Avoided: strapping pins (0, 3, 45, 46), USB (19, 20), flash/PSRAM (26-37) and the console
// UART (43, 44). One of 38 and 48 also feeds the RGB LED (48 on rev 1.0, 38 on 1.1), so both
// are rows: a row is only ever pulled low for some microseconds per scan, far too few pulses
// for the LED to take as a colour. Do not make them columns.
//
// All 19 keys form one matrix laid out like the phone's face: each button joins one column to
// one row. A scan pulls one column low at a time (the others float) and reads the rows, which
// have pull-ups: a low row is a pressed button. Without diodes three keys held together can
// show a fourth (ghosting); a phone never needs that.
#define N_COLS 3
#define N_ROWS 7
#define N_KEYS (N_ROWS * N_COLS)
static const gpio_num_t s_cols[N_COLS] = {GPIO_NUM_1, GPIO_NUM_2, GPIO_NUM_42};
static const gpio_num_t s_rows[N_ROWS] = {GPIO_NUM_41, GPIO_NUM_40, GPIO_NUM_39, GPIO_NUM_38,
                                          GPIO_NUM_48, GPIO_NUM_47, GPIO_NUM_21};
static const char s_matrix[N_ROWS][N_COLS] = {
    {KEY_CALL, KEY_UP, KEY_END},
    {KEY_LEFT, KEY_OK, KEY_RIGHT},
    {0, KEY_DOWN, 0},  // 0: no button there
    {'1', '2', '3'},
    {'4', '5', '6'},
    {'7', '8', '9'},
    {'*', '0', '#'},
};

// Reads every key into pressed[], in matrix order.
static void read_keys(bool *pressed)
{
    for (int c = 0; c < N_COLS; c++) {
        gpio_set_direction(s_cols[c], GPIO_MODE_OUTPUT);  // level preset to 0
        esp_rom_delay_us(10);                             // let the rows settle
        for (int r = 0; r < N_ROWS; r++) {
            pressed[r * N_COLS + c] = gpio_get_level(s_rows[r]) == 0;
        }
        gpio_set_direction(s_cols[c], GPIO_MODE_INPUT);   // float again
    }
}

static void scan_task(void *arg)
{
    uint8_t count[N_KEYS] = {0};
    bool down[N_KEYS] = {false};
    bool now[N_KEYS];
    for (;;) {
        read_keys(now);
        for (size_t i = 0; i < N_KEYS; i++) {
            // Debounce: the level must hold for 3 scans (30 ms) before it counts.
            if (now[i] != down[i]) {
                if (++count[i] >= 3) {
                    down[i] = now[i];
                    count[i] = 0;
                    char key = s_matrix[i / N_COLS][i % N_COLS];
                    if (now[i] && key) {
                        s_cb(key);
                    }
                }
            } else {
                count[i] = 0;
            }
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}

static void gpio_keys_start(void)
{
    uint64_t rows = 0, cols = 0;
    for (int r = 0; r < N_ROWS; r++) {
        rows |= 1ULL << s_rows[r];
    }
    for (int c = 0; c < N_COLS; c++) {
        cols |= 1ULL << s_cols[c];
    }
    gpio_config_t cfg = {
        .pin_bit_mask = rows,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&cfg));
    // Columns: floating inputs, driven low one at a time by the scan.
    cfg.pin_bit_mask = cols;
    cfg.pull_up_en = GPIO_PULLUP_DISABLE;
    ESP_ERROR_CHECK(gpio_config(&cfg));
    for (int c = 0; c < N_COLS; c++) {
        gpio_set_level(s_cols[c], 0);
    }
    xTaskCreate(scan_task, "keys", 3072, NULL, 6, NULL);
}
#endif

static void console_task(void *arg)
{
    const uart_port_t port = CONFIG_ESP_CONSOLE_UART_NUM;
    if (uart_driver_install(port, 256, 0, 0, NULL, 0) != ESP_OK) {
        ESP_LOGW(TAG, "no console UART, serial keys disabled");
        vTaskDelete(NULL);
    }
    int esc = 0;  // progress through an escape sequence
    for (;;) {
        uint8_t ch;
        if (uart_read_bytes(port, &ch, 1, portMAX_DELAY) != 1) {
            continue;
        }
        char key = 0;
        // Arrow keys arrive as ESC [ A/B/C/D.
        if (esc == 1) {
            esc = ch == '[' ? 2 : 0;
            continue;
        }
        if (esc == 2) {
            esc = 0;
            key = ch == 'A' ? KEY_UP : ch == 'B' ? KEY_DOWN : ch == 'C' ? KEY_RIGHT : ch == 'D' ? KEY_LEFT : 0;
        } else if (ch == 0x1B) {
            esc = 1;
            continue;
        } else if ((ch >= '0' && ch <= '9') || ch == '*' || ch == '#') {
            key = (char)ch;
        } else if (ch == '\r' || ch == '\n' || ch == 'c' || ch == 'C') {
            key = KEY_CALL;
        } else if (ch == 'x' || ch == 'X' || ch == 'e' || ch == 'E' || ch == 0x7F || ch == 0x08) {
            key = KEY_END;
        } else if (ch == 'u' || ch == 'U') {
            key = KEY_UP;
        } else if (ch == 'd' || ch == 'D') {
            key = KEY_DOWN;
        } else if (ch == 'l' || ch == 'L') {
            key = KEY_LEFT;
        } else if (ch == 'r' || ch == 'R') {
            key = KEY_RIGHT;
        } else if (ch == 'o' || ch == 'O' || ch == ' ') {
            key = KEY_OK;
        }
        if (key) {
            s_cb(key);
        }
    }
}

void keypad_start(key_cb_t cb)
{
    s_cb = cb;
#if CONFIG_PHONE_KEYPAD_GPIO
    gpio_keys_start();
#endif
#if CONFIG_ESP_CONSOLE_UART
    xTaskCreate(console_task, "conkeys", 3072, NULL, 4, NULL);
#else
    (void)console_task;
#endif
}
