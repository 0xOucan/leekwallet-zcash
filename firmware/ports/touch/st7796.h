/*
 * ST7796 on the RP2350 touch board: SPI0, write-only, 480x320 landscape.
 *
 * The bring-up probe (ports/rp2350/probe2) found three things this panel
 * needs, all kept here:
 *   - the vendor's power, VCOM and gamma settings;
 *   - command parameters one byte per chip-select frame;
 *   - a gap of ~40 cycles at every CS and DC edge (without it, row addresses
 *     from 256 up were lost and every write wrapped to the top band).
 * Pixel data after RAMWR streams in one frame.
 */
#ifndef LEEK_RP2350_ST7796_H
#define LEEK_RP2350_ST7796_H

#include <stdbool.h>
#include <stdint.h>

#include "touch-panel.h"

/* The panel as the UI draws it (touch-panel.h): 480x320 unless the board
   says otherwise. The driver behind this header need not be an ST7796. */
#define ST7796_WIDTH   TOUCH_PANEL_W
#define ST7796_HEIGHT  TOUCH_PANEL_H

/* Landscape: MV swaps the axes, BGR as the probe found the colours right.
   0x28 or, turned the other way up, 0xE8 (MY | MX | MV | BGR). */
#ifndef LEEK_ST7796_MADCTL
#  define LEEK_ST7796_MADCTL 0x28
#endif

/* 75 MHz: clk_peri / 2 at 150 MHz, the fastest the SPI block gives, and
   about what Waveshare's own demo drives this panel at. A full frame is then
   ~33 ms instead of ~123 at 20 MHz, which is what lets a list follow a drag. */
#ifndef LEEK_ST7796_SPI_HZ
#  define LEEK_ST7796_SPI_HZ (75 * 1000 * 1000)
#endif

bool st7796_init(void);
bool st7796_ready(void);
/** Write `rows` panel rows from `y`, `ST7796_WIDTH` pixels each, already in
 *  wire order (big-endian RGB565). Blocks until they are on the glass. */
void st7796_write_rows(uint16_t y, uint16_t rows, const uint16_t *px);
/** Write a w x h rectangle at (x, y), `w` pixels a row, wire order. Blocks
 *  until it is on the glass. */
void st7796_write_rect(uint16_t x, uint16_t y, uint16_t w, uint16_t h, const uint16_t *px);
/** Backlight, 0..1000 (per mille). */
void st7796_backlight(uint16_t permille);

#endif
