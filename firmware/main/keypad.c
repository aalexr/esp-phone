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
// One button per GPIO, wired between the pin and GND (internal pull-up, pressed = low).
// DevKitC-1 N16R8: avoids strapping pins (0, 3, 45, 46), USB (19, 20), flash/PSRAM (26-37),
// the console UART (43, 44), the RGB LED (48 on board rev 1.0, 38 on rev 1.1) and the
// display's pins (8, 9, 42, 47). 39-42 are the JTAG pins, free while debugging goes over the
// USB port.
static const struct {
    char key;
    gpio_num_t pin;
} s_map[] = {
    {'1', GPIO_NUM_4},  {'2', GPIO_NUM_5},  {'3', GPIO_NUM_6},  {'4', GPIO_NUM_7},
    {'5', GPIO_NUM_15}, {'6', GPIO_NUM_16}, {'7', GPIO_NUM_17}, {'8', GPIO_NUM_18},
    {'9', GPIO_NUM_10}, {'*', GPIO_NUM_11}, {'0', GPIO_NUM_12}, {'#', GPIO_NUM_13},
    {KEY_CALL, GPIO_NUM_14}, {KEY_END, GPIO_NUM_21}, {KEY_UP, GPIO_NUM_1}, {KEY_DOWN, GPIO_NUM_2},
    {KEY_LEFT, GPIO_NUM_41}, {KEY_RIGHT, GPIO_NUM_39}, {KEY_OK, GPIO_NUM_40},
};
#define N_KEYS (sizeof s_map / sizeof s_map[0])

static void scan_task(void *arg)
{
    uint8_t count[N_KEYS] = {0};
    bool down[N_KEYS] = {false};
    for (;;) {
        for (size_t i = 0; i < N_KEYS; i++) {
            bool pressed = gpio_get_level(s_map[i].pin) == 0;
            // Debounce: the level must hold for 3 scans (30 ms) before it counts.
            if (pressed != down[i]) {
                if (++count[i] >= 3) {
                    down[i] = pressed;
                    count[i] = 0;
                    if (pressed) {
                        s_cb(s_map[i].key);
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
    uint64_t mask = 0;
    for (size_t i = 0; i < N_KEYS; i++) {
        mask |= 1ULL << s_map[i].pin;
    }
    gpio_config_t cfg = {
        .pin_bit_mask = mask,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&cfg));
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
