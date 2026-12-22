#pragma once
// The phone's screen, laid out as fixed text slots, on one of two displays (Kconfig):
//   - 2.4" LCD, 240x320, used as 120x160 big pixels in two colours: 20 columns
//   - 0.96" OLED, 128x64: 21 columns
// The same screen is printed to the serial console when it changes, so QEMU (no display) shows
// the UI as text, in the OLED's format.

#include <stdbool.h>
#include "sdkconfig.h"

#if CONFIG_PHONE_DISPLAY_LCD
#define SCREEN_TALL 1    // room for more rows, and for marking text that had to be cut
#define SCREEN_COLS 20
#define SCREEN_BIG 47    // a whole SIP peer name: wrapped over up to three rows
#define SCREEN_LINES 4
#define SCREEN_ROWS 10
#else
#define SCREEN_TALL 0
#define SCREEN_COLS 21
#define SCREEN_BIG 21
#define SCREEN_LINES 2
#define SCREEN_ROWS 3
#endif

typedef struct {
    char status[SCREEN_COLS + 1];  // top bar: service state
    char title[SCREEN_COLS + 1];   // what is happening ("Calling", "Incoming call")
    // Either a number or name, double size when it fits, with small lines below it ...
    char big[SCREEN_BIG + 1];
    char lines[SCREEN_LINES][SCREEN_COLS + 1];
    // ... or, with "list" set, plain text rows (a message, the settings).
    bool list;
    char rows[SCREEN_ROWS][SCREEN_COLS + 1];
    int sel_row, sel_n;            // rows sel_row .. sel_row + sel_n - 1 are highlighted; sel_n 0 = none
    char left[8];                  // soft-key hints shown at the bottom
    char right[8];
} screen_t;

// Colours of the LCD (the OLED has only its own).
typedef enum { THEME_GREY_GREEN, THEME_WHITE, THEME_AMBER, THEME_GREEN, THEME_COUNT } theme_t;

#if CONFIG_PHONE_LCD_THEME_WHITE
#define THEME_DEFAULT THEME_WHITE
#elif CONFIG_PHONE_LCD_THEME_AMBER
#define THEME_DEFAULT THEME_AMBER
#elif CONFIG_PHONE_LCD_THEME_GREEN
#define THEME_DEFAULT THEME_GREEN
#else
#define THEME_DEFAULT THEME_GREY_GREEN
#endif

void display_init(theme_t theme);
void display_show(const screen_t *s);
void display_set_theme(theme_t theme);  // redraws in the new colours; no effect without the LCD
const char *display_theme_name(theme_t theme);
