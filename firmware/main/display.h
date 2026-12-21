#pragma once
// 128x64 monochrome screen, laid out as fixed text slots. The same screen is printed to the
// serial console when it changes, so QEMU (no OLED) shows the UI as text.

#define SCREEN_COLS 21

typedef struct {
    char status[SCREEN_COLS + 1];  // top bar: service state
    char title[SCREEN_COLS + 1];   // what is happening ("Calling", "Incoming call")
    char big[SCREEN_COLS + 1];     // number or name, double size when it fits
    bool big_plain;                // draw "big" as one more normal text line (message text)
    int sel_row;                   // list: 1-3 highlights big (needs big_plain) / lines[0] / lines[1]; 0 = none
    char lines[2][SCREEN_COLS + 1];
    char left[8];                  // soft-key hints shown at the bottom
    char right[8];
} screen_t;

void display_init(void);
void display_show(const screen_t *s);
