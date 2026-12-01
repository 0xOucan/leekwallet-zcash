/**
 * The touch board's panel size, in pixels, as the UI draws it (after any
 * rotation): one place for every touch layout and the renderer to read.
 *
 *   480 x 320  landscape: the RP2350 and ESP32-S3 3.5" boards (the default)
 *   240 x 284  portrait: the ELECROW AI Camera's 1.83" panel
 *
 * A board sets LEEK_PANEL_W and LEEK_PANEL_H on the command line. Layouts
 * test TOUCH_PANEL_SMALL to choose between the wide 3.5" arrangement and
 * the narrow portrait one; everything else scales from the two numbers.
 */
#ifndef LEEK_TOUCH_PANEL_H
#define LEEK_TOUCH_PANEL_H

#ifndef LEEK_PANEL_W
#  define LEEK_PANEL_W 480
#endif
#ifndef LEEK_PANEL_H
#  define LEEK_PANEL_H 320
#endif

#define TOUCH_PANEL_W LEEK_PANEL_W
#define TOUCH_PANEL_H LEEK_PANEL_H

/* Narrow: the portrait boards, about half the 3.5" width. */
#define TOUCH_PANEL_SMALL (TOUCH_PANEL_W < 400)

#endif
