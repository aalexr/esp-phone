#pragma once
// Draws a screen_t into a 1-bit framebuffer. Plain C without ESP-IDF calls, so that
// test/render_screens.py can run it on a PC.

#include <stdint.h>
#include "display.h"

#if CONFIG_PHONE_DISPLAY_LCD
#define FB_W 120
#define FB_H 160
#define LCD_SCALE 2  // every framebuffer pixel is a block of 2x2 on the LCD
#else
#define FB_W 128
#define FB_H 64
#endif

// SSD1306 page layout: one byte = 8 pixels below each other, lowest bit on top.
extern uint8_t render_fb[FB_W * FB_H / 8];

void render_screen(const screen_t *s);

#if CONFIG_PHONE_DISPLAY_LCD
#define LCD_W (FB_W * LCD_SCALE)
#define LCD_H (FB_H * LCD_SCALE)
// Framebuffer rows y .. y + h - 1 as the LCD wants them: LCD_W * h * LCD_SCALE pixels, RGB565,
// high byte first.
void render_rgb565(int y, int h, theme_t theme, uint8_t *out);
#endif
