/**
 * A bitmap font for the colour panels' text pass (panel-color.c).
 *
 * The UI draws in a 5x7 font sized for a 128x64 OLED. A big panel either
 * scales that font up, which on 480x320 gives 4-5 px strokes and 35 px
 * capitals, or redraws each character from a font made for its size. This is
 * the second: a monospace bitmap, one bit a pixel, drawn centred in each
 * character's cell. The layouts (21 columns, 8 rows) do not change.
 *
 * Characters 0x20-0x7E and Latin-1 0xA0-0xFF, in that order; anything else
 * draws as '?'.
 */
#ifndef LEEK_PANEL_FONT_H
#define LEEK_PANEL_FONT_H

#include <stddef.h>
#include <stdint.h>

typedef struct {
    uint8_t w, h;            /* cell size in pixels */
    uint8_t bytes_per_row;   /* (w + 7) / 8 */
    const unsigned char *bits;   /* h rows per glyph, MSB = leftmost pixel */
} PanelFont;

/** Row `y` (0..h-1) of character `c`'s bitmap. */
static inline const unsigned char *panel_font_row(const PanelFont *f, unsigned char c, int y)
{
    int idx;
    if (c >= 0x20 && c <= 0x7E) idx = c - 0x20;
    else if (c >= 0xA0) idx = 95 + (c - 0xA0);
    else idx = '?' - 0x20;
    return f->bits + ((size_t)idx * f->h + (size_t)y) * f->bytes_per_row;
}

/** Spleen 16x32 (BSD-2-Clause), for the 480x320 panel. */
extern const PanelFont panel_font_spleen16x32;
/** Spleen 12x24, for the narrow portrait panels (touch-panel.h), and 8x16
 *  for a button label too long for its key there. */
extern const PanelFont panel_font_spleen12x24;
extern const PanelFont panel_font_spleen8x16;

#endif
