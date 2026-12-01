/*
 * The ST7796 on the host: rows land in a 480x320 frame (look_preview.c
 * writes it out as a picture), the backlight is a number.
 */
#include "st7796.h"

#include <string.h>

uint16_t fake_st7796_fb[ST7796_HEIGHT][ST7796_WIDTH];   /* native RGB565 */
unsigned fake_st7796_rows_written;
uint16_t fake_st7796_backlight;

bool st7796_init(void) { return true; }
bool st7796_ready(void) { return true; }

void st7796_write_rows(uint16_t y, uint16_t rows, const uint16_t *px)
{
    for (unsigned r = 0; r < rows && y + r < ST7796_HEIGHT; r++) {
        for (unsigned x = 0; x < ST7796_WIDTH; x++) {
            const uint16_t w = px[r * ST7796_WIDTH + x];
            fake_st7796_fb[y + r][x] = (uint16_t)((w >> 8) | (w << 8));   /* wire is big-endian */
        }
    }
    fake_st7796_rows_written += rows;
}

void st7796_write_rect(uint16_t x, uint16_t y, uint16_t w, uint16_t h, const uint16_t *px)
{
    for (unsigned r = 0; r < h && y + r < ST7796_HEIGHT; r++) {
        for (unsigned c = 0; c < w && x + c < ST7796_WIDTH; c++) {
            const uint16_t v = px[r * w + c];
            fake_st7796_fb[y + r][x + c] = (uint16_t)((v >> 8) | (v << 8));
        }
    }
    fake_st7796_rows_written += h;
}

void st7796_backlight(uint16_t permille) { fake_st7796_backlight = permille; }
