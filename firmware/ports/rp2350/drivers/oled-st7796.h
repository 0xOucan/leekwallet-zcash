/**
 * What the RP2350 touch board's panel backend (oled-st7796.c) draws beyond
 * oled.h: the touch layer's feedback, and the native widgets that replace a
 * knob screen on glass.
 *
 *   - Hold progress (touch-ui.h): the protected OK button fills from the left
 *     while it is held; the padlock fills from the bottom while it is held.
 *     Set it before a flush; oled_st7796_flush_hold() then redraws only the
 *     rows that changed (the footer, or the title row's corner), so the fill
 *     can follow the finger at the loop's rate on a 20 MHz bus.
 *   - The scrollbar (oled_set_scroll()) and the padlock (touch_ui_lock_icon())
 *     are drawn by every oled_flush() on their own.
 *   - The shuffled PIN pad (pin-pad.h) and the seed keyboard (seed-keys.h),
 *     drawn whole, or only the rows [y0, y1) when one key changed.
 *
 * Nothing here logs: the PIN pad's layout and digits never reach the serial
 * port from this file.
 */
#ifndef LEEK_OLED_ST7796_H
#define LEEK_OLED_ST7796_H

#include "esp_err.h"
#include "look.h"
#include "pin-pad.h"
#include "seed-flow.h"
#include "seed-keys.h"
#include "touch-list.h"
#include "touch-ui.h"

/** The hold in progress (touch_ui_hold_target(), touch_ui_hold_progress()),
 *  or TOUCH_HOLD_NONE. Kept until changed. */
void oled_st7796_set_hold(TouchHoldTarget target, int permille);

/** Where a full-screen QR's side buttons come from (touch-board.c sets
 *  ui_touch_qr_keys(); unset, a QR is drawn with none). */
typedef void (*OledQrKeysFn)(const char **back, const char **ok, bool *steps);
void oled_st7796_set_qr_keys(OledQrKeysFn fn);

/** Redraw only the rows the hold's fill is in. */
esp_err_t oled_st7796_flush_hold(void);

/** Redraw panel rows [y0, y1) of the oled-core screen. */
esp_err_t oled_st7796_flush_rows(int y0, int y1);

/** Redraw only the lock screen's big padlock (oled_set_lock_hold()): 128
 *  rows, ~50 ms at 20 MHz, so it can follow the 3 s hold smoothly. */
esp_err_t oled_st7796_flush_lock_hold(void);

/** The PIN pad, rows [y0, y1) (0, ST7796_HEIGHT for all). `status` is the
 *  line under the dots ("Tries: 3"), may be NULL; `pressed` the key under the
 *  finger, drawn lit, or -1. */
esp_err_t oled_st7796_draw_pin_pad(const PinPad *p, const char *title, const char *status,
                                   int pressed, int y0, int y1);

/** The seed keyboard, rows [y0, y1). `title` is the info box's first line
 *  ("Word 3/24"); the typed prefix is the second. */
esp_err_t oled_st7796_draw_seed_keys(const SeedKeys *k, const char *title, int pressed,
                                     int y0, int y1);

/** The touch seed flow (seed-flow.h), rows [y0, y1): the count buttons, the
 *  keyboard under "Word N of M", or the review with its checksum line, the
 *  marked words, the scrollbar and HOLD IMPORT filling to `permille`
 *  (seed_flow_hold_progress(), -1 for none). Words are drawn, never logged. */
esp_err_t oled_st7796_draw_seed_flow(const SeedFlow *f, int permille, int y0, int y1);

/* ------------------------------------------ phone-style lists (touch-list.h) */

/** A list, rows [y0, y1) of the panel: the header (back arrow, title,
 *  padlock), the rows at `scroll`, `pressed` (a row, or TOUCH_LIST_HIT_BACK)
 *  lit, and the scrollbar while `scrolling`. A drag redraws from
 *  TOUCH_LIST_HEADER_H down: the header does not move. */
esp_err_t oled_st7796_draw_list(const TouchList *l, int scroll, int pressed, bool scrolling,
                                int y0, int y1);

/* --------------------------------------------- the Scan screen (camera) */

/** What the touch Scan screen shows besides the picture and the status
 *  lines, which come from the screen ui.c drew (the gray layer, rows 7 and
 *  6). Layout in scan-keys.h. */
typedef struct {
    int pressed;              /* the key under the finger, lit, or -1 */
    const char *zoom;         /* "1x", "2x", "3x" */
    bool mirrored;            /* scan_keys_mirrored(): MIRROR shows amber */
    bool upside_down;         /* scan_keys_upside_down() */
    int quarter;              /* the preview turned 0..3 quarters clockwise */
} OledScanView;

/** The whole Scan screen: picture, status lines and the four buttons. */
esp_err_t oled_st7796_draw_scan(const OledScanView *v);

/** Only the picture and the status lines, as small rectangles: what changes
 *  every camera frame (~70 ms at 20 MHz, where the whole screen takes 120). */
esp_err_t oled_st7796_draw_scan_live(void);

/** One button, as a rectangle: a press lighting or going out. */
esp_err_t oled_st7796_draw_scan_key(const OledScanView *v, int key);

/* ------------------------------------------------- the look (look.h) */

/** The boot screen, whole: the logo, the first `shown` of `n` lines
 *  (LOOK_BOOT_LINES_MAX at most), the bar at `permille`, and `note` (may be
 *  NULL) in the bottom right corner, right-aligned. */
esp_err_t oled_st7796_draw_boot(const LookBootLine *lines, int n, int shown, int permille,
                                const char *note);

/** The same, redrawing only line `shown - 1` and the bar: one step. */
esp_err_t oled_st7796_draw_boot_step(const LookBootLine *lines, int n, int shown, int permille,
                                     const char *note);

/** The key spark around the title row's padlock: step 0..LOOK_SPARK_STEPS-1,
 *  or -1 for none. Kept until changed; drawn by every flush that shows the
 *  padlock on a screen that is not touch_ui_protected(). */
void oled_st7796_set_spark(int step);

/** Redraw only the title row, where the spark is. */
esp_err_t oled_st7796_flush_spark(void);

#endif /* LEEK_OLED_ST7796_H */
