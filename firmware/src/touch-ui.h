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
 *   - No sideways swipe does anything: going back is the BACK button, going
 *     forward a row or the OK button, never a gesture a sleeve can make
 *     (the user's decision, 2026-11-26).
 *   - The hint row at the bottom is drawn as buttons, labelled from the hint
 *     itself: "X:REJECT  OK:SIGN" gives REJECT on the left (CANCEL) and SIGN
 *     on the right (ACCEPT). A missing button's half does nothing. Buttons a
 *     touch makes redundant are left out:
 *       - OK on a list that is not protected: tapping the row opens it, so
 *         "X:BACK  TURN  OK:SEL" on a menu shows BACK only;
 *       - LOCK when the board locks from a screen icon
 *         (TouchScreen.lock_icon): a padlock in the title row's right
 *         corner (TOUCH_UI_LOCK_W x TOUCH_UI_LOCK_H) takes its place, and
 *         it is the knob's X:LOCK exactly: held for LOCK_HOLD_US
 *         (lock-hold.h), the same hold and the same lock_device() path.
 *         Touching it sends the CANCEL that opens ui.c's SCREEN_LOCK_HOLD;
 *         while the finger stays on it touch_ui_cancel_held() is true, which
 *         the board reports as the Cancel key held down (button_is_pressed),
 *         so the lock screen locks once the hold is long enough and goes
 *         back to the menu if the finger lifts or slides off first. One
 *         gesture is one hold: it survives the lock screen appearing (the
 *         only screen change it is allowed), and nothing is added up across
 *         two touches. touch_ui_hold_progress() fills the padlock's ring.
 *     So a plain menu shows BACK, or nothing at all on the main menu, and
 *     both buttons appear only where a decision has to be confirmed.
 *
 * ---------------------------------------------------------------------------
 * Deliberate approvals
 *
 * A knob press is a deliberate act; a tap can be a pocket or a sleeve. So on
 * a protected screen (one whose title asks to sign, send, approve, confirm,
 * wipe, erase or reveal), a tap on a row only moves the selection, never
 * opens it, and the only ACCEPT is the OK button - held, not tapped: the
 * finger has to stay on it for TOUCH_UI_HOLD_US while a bar fills inside it
 * (touch_ui_hold_progress()), and ACCEPT fires once, the moment it is full,
 * with the finger still down. Lifting or sliding off before then cancels
 * with no event. Elsewhere a tap on a row opens it, which is what makes
 * menus quick.
 *
 * Two more guards, against a tap meant for the previous screen (a double
 * tap, or a finger still down when a confirmation replaces the review):
 * call touch_ui_screen_changed() whenever a different screen is drawn, and
 *   - a touch that began before that is ignored until it is lifted;
 *   - a touch that begins within TOUCH_UI_SETTLE_US after it is ignored.
 *
 * Pure: samples and screen snapshots in, button ids out. No I/O, no clock of
 * its own (times are passed in), so the host suite drives it directly.
 */
#ifndef LEEK_TOUCH_UI_H
#define LEEK_TOUCH_UI_H

#include <stdbool.h>
#include <stdint.h>

#include "button.h"
#include "lock-hold.h"

/**
 * The buttons beside a full-screen QR, in the light strips left and right of
 * the code (touch_ui_qr_bar() wide): `back` on the left posts CANCEL; on the
 * right `ok` posts ACCEPT and, with `steps`, a triangle above posts UP and
 * one below DOWN (the knob turned back and on). A NULL label is no button.
 */
typedef struct {
    const char *back;
    const char *ok;
    bool steps;
} TouchQrKeys;

/** What the translator needs to know about the screen right now. */
typedef struct {
    const uint8_t *glyphs;   /* oled_core_glyphs(): [8][128], char at column, or 0 */
    bool qr_shown;           /* a QR code fills the panel: rows mean nothing */
    bool lock_icon;          /* LOCK is a padlock icon in the title row, not a footer button */
    TouchQrKeys qr;          /* with qr_shown: the buttons beside the code */
} TouchScreen;

/** Width of each strip beside a full-screen QR: the panel's landscape
 *  margin, (width - height) / 2, or a quarter of the width on a square one. */
int touch_ui_qr_bar(int width, int height);

/** On a portrait panel (taller than wide) the code is a square at the top
 *  and the buttons are in the strip under it, this tall: height - width.
 *  0 on a landscape or square panel, where they go beside it. */
int touch_ui_qr_strip(int width, int height);

/**
 * The QR button at (x, y): BUTTON_CANCEL, BUTTON_ACCEPT, BUTTON_UP,
 * BUTTON_DOWN, or BUTTON_NONE on the code itself or where `s->qr` has no
 * button. The right strip with steps is in thirds: UP, ACCEPT, DOWN.
 */
button_id_t touch_ui_qr_key(const TouchScreen *s, int width, int height, int x, int y);

/** What a hold is on. */
typedef enum {
    TOUCH_HOLD_NONE,
    TOUCH_HOLD_OK,     /* the right footer button: ACCEPT, TOUCH_UI_HOLD_US */
    TOUCH_HOLD_LOCK,   /* the lock icon: CANCEL at once, then held, LOCK_HOLD_US */
} TouchHoldTarget;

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
#define TOUCH_UI_HOLD_US       1500000 /* hold OK this long on a protected screen */
#define TOUCH_UI_SETTLE_US     300000  /* touches ignored after a screen change */

/* The lock icon's touch target, at the top right of the panel. */
#define TOUCH_UI_LOCK_W        64
#define TOUCH_UI_LOCK_H        48
/* The back arrow's touch target, at the top left. */
#define TOUCH_UI_BACK_W        64

typedef struct {
    TouchPanel panel;
    /* the gesture in progress */
    bool down;
    int x0, y0, x, y;
    int64_t t0;
    /* a tapped row waiting to become the selection, then be opened */
    int pending_page;      /* -1: none */
    int64_t pending_until;
    /* the screen-change guards */
    bool have_screen;
    int64_t screen_at;     /* when the current screen appeared */
    bool ignore;           /* this gesture is ignored until it is lifted */
    /* hold to confirm: the gesture began on a protected screen's OK, or on
       the lock icon */
    bool hold;             /* this gesture is a hold (no tap at release) */
    int hold_target;       /* TouchHoldTarget */
    bool hold_live;        /* still on the button, not yet fired */
    bool hold_fired;
    bool lock_handed_off;  /* the lock screen has appeared under this hold */
    int hold_x0;           /* the held OK button's left edge, this gesture */
    int64_t hold_t0;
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

/** True if the right footer button must be held (a protected screen's OK). */
bool touch_ui_hold_button(const TouchScreen *s);

/**
 * True if the screen's BACK is a "<" at the left of the title row, the way a
 * phone goes back, instead of a footer button: whenever the hint offers
 * X:BACK. The footer then leaves it out (so a screen whose only key was
 * BACK has no buttons at all), and a tap in the arrow's corner
 * (TOUCH_UI_BACK_W x TOUCH_UI_LOCK_H) is CANCEL. Other left keys (REJECT,
 * NO, DENY, DEL, PREV, UNDO) stay buttons: they are part of a decision.
 */
bool touch_ui_back_arrow(const TouchScreen *s);

/**
 * True if the screen is turned, not tapped: its hint offers TURN and no row
 * is selected (a value, a page, a die). Then the footer has two step
 * buttons between its left and right ones, up (the knob turned back,
 * BUTTON_UP) and down (turned on, BUTTON_DOWN), so nothing needs a swipe
 * nobody knows to make. On a list, rows are tapped instead.
 */
bool touch_ui_stepper(const TouchScreen *s);

/** Footer zones, left to right. Without the stepper: LEFT and RIGHT, half
 *  each; with it: LEFT [0, w/3), UP [w/3, w/2), DOWN [w/2, 2w/3), RIGHT. */
enum { TOUCH_ZONE_LEFT, TOUCH_ZONE_UP, TOUCH_ZONE_DOWN, TOUCH_ZONE_RIGHT };
int touch_ui_footer_zone(const TouchScreen *s, int width, int x);

/** True if the padlock is drawn in the title row (see "The gestures"). */
bool touch_ui_lock_icon(const TouchScreen *s);

/**
 * Tell the translator a different screen was just drawn (not a selection
 * moving on the same screen). Drops a pending tap and a hold, ignores the
 * touch in progress, and starts the TOUCH_UI_SETTLE_US lockout.
 */
void touch_ui_screen_changed(TouchUi *t, int64_t now_us);

/**
 * How full the hold bar is, 0..1000, or -1 if no hold is in progress. While
 * touch_ui_holding() is true the loop should keep sampling and redrawing the
 * footer (it only changes the bar), so the fill grows under the finger.
 */
int touch_ui_hold_progress(const TouchUi *t, int64_t now_us);
bool touch_ui_holding(const TouchUi *t);

/** What the hold in progress is on (TOUCH_HOLD_NONE when progress is -1),
 *  so the backend fills the right thing: the OK button or the padlock. */
TouchHoldTarget touch_ui_hold_target(const TouchUi *t, int64_t now_us);

/** True while the touch in progress is being ignored (it began before the
 *  screen, or inside the settle time). A native widget that reads touches
 *  itself (the PIN pad) feeds the samples here too and obeys this. */
bool touch_ui_ignoring(const TouchUi *t);

/** True while a lock gesture's finger is still on the padlock: the board's
 *  button_is_pressed(BUTTON_CANCEL), what ui.c's lock screen polls. */
bool touch_ui_cancel_held(const TouchUi *t);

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
