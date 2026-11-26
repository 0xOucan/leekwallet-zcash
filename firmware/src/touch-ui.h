/**
 * Touch input for the knob-driven UI.
 *
 * ---------------------------------------------------------------------------
 * Why a translator and not new screens
 *
 * Every screen in ui.c is written once, for a knob and a Cancel key: turn
 * moves the selection or changes a value, press accepts, Cancel goes back.
 * A touch-only board (the Waveshare RP2350 3.5") can drive all of them at
 * once if a touch is turned into those same events, so no screen has to be
 * written twice and the knob boards keep exactly the code they have.
 *
 * What the screen shows is known: oled-core keeps which character starts at
 * each column of each of the eight rows, and a row that starts with '>' is
 * the selected item (the same rule panel-color.c uses to paint the bar).
 * That is enough to turn a tap on a row into "move the selection there".
 *
 * ---------------------------------------------------------------------------
 * The gestures
 *
 *   - Tap a list row: the selection moves there (UP/DOWN steps), and once the
 *     redrawn screen shows that row selected, it is opened (ACCEPT). Tapping
 *     the row that is already selected opens it.
 *   - Swipe up or down: DOWN or UP, one step per row of travel, the way a
 *     list scrolls under a finger. On a value screen this is the knob.
 *   - Swipe right: CANCEL (back).
 *   - The hint row at the bottom is drawn as buttons, labelled from the hint
 *     itself: "X:REJECT  OK:SIGN" gives REJECT on the left (CANCEL) and SIGN
 *     on the right (ACCEPT). A missing button's half does nothing. Buttons a
 *     touch makes redundant are left out:
 *       - OK on a list that is not protected: tapping the row opens it, so
 *         "X:BACK  TURN  OK:SEL" on a menu shows BACK only;
 *       - LOCK when the board has a lock key (TouchScreen.lock_key), the
 *         way a phone locks from its side key.
 *     So a plain menu shows BACK, or nothing at all on the main menu, and
 *     both buttons appear only where a decision has to be confirmed.
 *
 * ---------------------------------------------------------------------------
 * Deliberate approvals
 *
 * A knob press is a deliberate act; a tap can be a pocket or a sleeve. So on
 * a protected screen (one whose title asks to sign, send, approve, confirm,
 * wipe, erase or reveal), a tap on a row only moves the selection, never
 * opens it, and the only ACCEPT is the OK button. Elsewhere a tap on a row
 * opens it, which is what makes menus quick.
 *
 * Pure: samples and screen snapshots in, button ids out. No I/O, no clock of
 * its own (times are passed in), so the host suite drives it directly.
 */
#ifndef LEEK_TOUCH_UI_H
#define LEEK_TOUCH_UI_H

#include <stdbool.h>
#include <stdint.h>

#include "button.h"

/** What the translator needs to know about the screen right now. */
typedef struct {
    const uint8_t *glyphs;   /* oled_core_glyphs(): [8][128], char at column, or 0 */
    bool qr_shown;           /* a QR code fills the panel: rows mean nothing */
    bool lock_key;           /* the board locks from a hardware key, so no LOCK button */
} TouchScreen;

/** Panel geometry: the UI's eight rows spread over `height` panel rows. */
typedef struct {
    int width, height;
} TouchPanel;

/** Up to this many events come out of one gesture. */
#define TOUCH_UI_MAX_EVENTS 16

typedef struct {
    button_id_t ev[TOUCH_UI_MAX_EVENTS];
    int n;
} TouchEvents;

/** Thresholds, in panel pixels and microseconds. */
#define TOUCH_UI_TAP_SLOP      24      /* a tap moves less than this */
#define TOUCH_UI_TAP_MAX_US    700000  /* and lasts less than this */
#define TOUCH_UI_SWIPE_MIN     40      /* a swipe travels at least this */
#define TOUCH_UI_PENDING_US    600000  /* how long a tap waits for its row */

typedef struct {
    TouchPanel panel;
    /* the gesture in progress */
    bool down;
    int x0, y0, x, y;
    int64_t t0;
    /* a tapped row waiting to become the selection, then be opened */
    int pending_page;      /* -1: none */
    int64_t pending_until;
} TouchUi;

void touch_ui_init(TouchUi *t, int width, int height);

/** Panel row y -> UI row (page) 0..7, as panel-color.c lays them out. */
int touch_ui_page_at(const TouchUi *t, int y);

/** The UI row currently selected ('>' in column 0), or -1. */
int touch_ui_selected_page(const TouchScreen *s);

/** True if the screen's title asks for a deliberate approval (see above). */
bool touch_ui_protected(const TouchScreen *s);

/** Longest footer button label, without the terminator. */
#define TOUCH_UI_LABEL_MAX 8

/**
 * Row 7 as buttons: true if it is a hint line ("X:..." and/or "OK:..."),
 * with the labels copied out (upper case, "" for a button the hint does not
 * offer or that is left out, see "The gestures"). A hint line with both left
 * out is still a hint line: true, drawn as an empty row. Either pointer may
 * be NULL.
 */
bool touch_ui_footer(const TouchScreen *s, char left[TOUCH_UI_LABEL_MAX + 1],
                     char right[TOUCH_UI_LABEL_MAX + 1]);

/** True if row 7 holds a hint line, drawn as buttons. */
bool touch_ui_has_footer(const TouchScreen *s);

/**
 * Feed one touch sample: `pressed` with a position, or released (x, y are
 * ignored then). Events, if the sample ended a gesture, are appended to
 * `out`. `now_us` is a monotonic clock.
 */
void touch_ui_sample(TouchUi *t, const TouchScreen *s, bool pressed, int x, int y,
                     int64_t now_us, TouchEvents *out);

/**
 * Call after every redraw. If a tapped row has become the selection, appends
 * the ACCEPT that opens it; if it did not within TOUCH_UI_PENDING_US, or the
 * screen became protected, the tap is dropped.
 */
void touch_ui_on_frame(TouchUi *t, const TouchScreen *s, int64_t now_us, TouchEvents *out);

#endif /* LEEK_TOUCH_UI_H */
