/**
 * The RP2350 touch board's look: the project website's colours, its boot
 * screen and pixel icons, for the 480x320 ST7796 (oled-st7796.c).
 *
 * Only this board uses it. The ESP32 panels keep panel_color_palette() and
 * draw nothing from here, so they stay byte for byte as they were.
 *
 * Colours (leekwallet-zcash-web src/styles.css, and the text research in
 * research-rp2350-text-and-touch.md): the website's dark panel green behind
 * everything, off-white body text (green is for accents only), leek green
 * for titles, accents and the selection, Zcash yellow for amounts and
 * warnings, a soft red for danger, a muted grey-green for secondary text.
 * WCAG contrast against the background is in look.c, and checked by
 * tools/look/check_contrast.py.
 */
#ifndef LEEK_RP2350_LOOK_H
#define LEEK_RP2350_LOOK_H

#include <stdbool.h>
#include <stdint.h>

#include "look-art.h"
#include "panel-color.h"

/** The palette for panel_color_render(), native RGB565. */
const PanelPalette *look_palette(void);

/** The colours the touch widgets use beyond PanelPalette, native RGB565. */
typedef struct {
    uint16_t face;       /* a plain button or key (website .btn background) */
    uint16_t edge;       /* its border (--green-2) */
    uint16_t line;       /* rules, the scrollbar's track (--line) */
    uint16_t pressed;    /* a primary key under the finger (--green-2) */
    uint16_t glow;       /* the logo's and the wordmark's glow */
    uint16_t key;        /* the key in the logo */
    uint16_t spark;      /* the key spark (website .key-spark, #ffeb96) */
} LookColors;

const LookColors *look_colors(void);

/**
 * The icon for a menu item or a title, from its text ("Receive", "Sign a
 * send", "Settings"...), or LOOK_ICON_NONE. Matched on whole words at the
 * start, case-insensitive, so "Receive" and "Receive (demo)" match and
 * "Received 3" does not.
 */
LookIcon look_icon_for(const char *label);

/** Whether `icon` is drawn in the danger colour (WIPE). */
bool look_icon_danger(LookIcon icon);

/* -------------------------------------------------------- boot screen */

/** One "label ..... OK" line of the boot screen. */
typedef struct {
    const char *label;     /* at most LOOK_BOOT_LABEL_MAX characters */
    const char *status;    /* "OK", "FAIL"...: at most 4 */
    oled_role_t role;      /* its colour: OLED_ROLE_OK, OLED_ROLE_DANGER... */
} LookBootLine;

#define LOOK_BOOT_LABEL_MAX 11
#define LOOK_BOOT_LINES_MAX 6

/** One step of the boot sequence: a line every LOOK_BOOT_STEP_MS, the bar
 *  full after the last, then LOOK_BOOT_HOLD_MS before the first screen. */
#define LOOK_BOOT_STEP_MS 220
#define LOOK_BOOT_HOLD_MS 300

/* ---------------------------------------------------------- key spark */

/** The key spark: LOOK_SPARK_STEPS frames of LOOK_SPARK_STEP_MS (the
 *  website's 0.45 s steps(4)). */
#define LOOK_SPARK_STEPS   4
#define LOOK_SPARK_STEP_MS 100

#endif /* LEEK_RP2350_LOOK_H */
