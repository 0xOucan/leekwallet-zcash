/**
 * The PIN pad on a touch panel: ten digits in a fresh random order, every
 * time.
 *
 * ---------------------------------------------------------------------------
 * Why shuffled, and why always
 *
 * On a knob the digit is picked by turning, and nothing about where a finger
 * rests says which one it was. A fixed keypad on glass gives that back: a
 * smudge pattern, a shoulder, a camera across the room all read a PIN from
 * the positions alone. So the ten digits are dealt into the pad's ten digit
 * keys in a uniformly random order (Fisher-Yates with rejection sampling, no
 * modulo bias) at the start of every entry, from the caller's RNG - on the
 * board random_buffer(), the health-checked TRNG path; never rand(), never
 * pico_rand. There is no setting to turn it off (the user's decision): a
 * fixed layout would be the one a thief asks for.
 *
 * The layout is a secret for as long as the entry lasts. Nothing here prints
 * or logs it, and pin_pad_wipe() zeroes it with the digits.
 *
 * ---------------------------------------------------------------------------
 * Layout (480x320, landscape; the portrait one is beside the geometry)
 *
 *   +----------------------+  +------+ +------+ +------+
 *   | Enter PIN            |  |  d0  | |  d1  | |  d2  |
 *   |                      |  +------+ +------+ +------+
 *   | * * * * _ _ _ _      |  |  d3  | |  d4  | |  d5  |
 *   |                      |  +------+ +------+ +------+
 *   | Tries: 3             |  |  d6  | |  d7  | |  d8  |
 *   | +------------------+ |  +------+ +------+ +------+
 *   | |     CANCEL       | |  | DEL  | |  d9  | |  OK  |
 *   | +------------------+ |  +------+ +------+ +------+
 *   +----------------------+
 *
 * Keys are 80x64 px with 12 px gaps; Delete and OK keep their corners (Cancel
 * left, approve right), only the ten digit keys move. A touch in a gap is
 * nothing, not the nearest key: a PIN digit is not worth guessing at.
 *
 * Pure: no I/O, no clock, the RNG passed in, so the host suite checks the
 * shuffle's uniformity with a fake one.
 */
#ifndef LEEK_PIN_PAD_H
#define LEEK_PIN_PAD_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "touch-panel.h"

/* The same limits as pin.h (PIN_MIN_LENGTH / PIN_MAX_LENGTH); ui.c and the
 * suite check they agree. */
#define PIN_PAD_MAX_LEN   8

#define PIN_PAD_DIGIT_KEYS 10
#define PIN_PAD_KEYS       13      /* the 3x4 grid, then Cancel */
#define PIN_PAD_KEY_DEL    9       /* bottom left of the grid */
#define PIN_PAD_KEY_OK     11      /* bottom right */
#define PIN_PAD_KEY_CANCEL 12      /* under the left panel */

/* Geometry, panel pixels. */
#define PIN_PAD_PANEL_W  TOUCH_PANEL_W
#define PIN_PAD_PANEL_H  TOUCH_PANEL_H
#if TOUCH_PANEL_SMALL
/*
 * Portrait (240x284), the narrow board's pad:
 *
 *   Enter PIN       [ CANCEL ]
 *        o o o o o o o o
 *   Tries: 3
 *   +------+ +------+ +------+
 *   |  d0  | |  d1  | |  d2  |      68 x 39 px keys, 8 px apart across,
 *   ...                            6 down; the grid ends 8 px above the
 *   | DEL  | |  d9  | |  OK  |      bottom edge, clear of its rounded corners
 *   +------+ +------+ +------+
 */
#define PIN_PAD_KEY_W    68
#define PIN_PAD_KEY_H    39
#define PIN_PAD_GAP_X    8
#define PIN_PAD_GAP_Y    6
#define PIN_PAD_GRID_X   10        /* 10 + 3*68 + 2*8 = 230 */
#define PIN_PAD_GRID_Y   102       /* 102 + 4*39 + 3*6 = 276 */
#define PIN_PAD_CANCEL_X (PIN_PAD_PANEL_W - 92)
#define PIN_PAD_CANCEL_Y 8
#define PIN_PAD_CANCEL_W 84
#define PIN_PAD_CANCEL_H 36
#define PIN_PAD_LEFT_X   14        /* the title, left of CANCEL; the status */
#define PIN_PAD_LEFT_W   (PIN_PAD_CANCEL_X - PIN_PAD_LEFT_X - 4)
#define PIN_PAD_TITLE_Y  14
#define PIN_PAD_DOTS_Y   60        /* the dots' centre line */
#define PIN_PAD_STATUS_Y 72
#else
#define PIN_PAD_KEY_W    80
#define PIN_PAD_KEY_H    64
#define PIN_PAD_GAP_X    12
#define PIN_PAD_GAP_Y    12
#define PIN_PAD_GRID_X   208       /* 208 + 3*80 + 2*12 = 472 */
#define PIN_PAD_GRID_Y   10        /* 10 + 4*64 + 3*12 = 302 */
#define PIN_PAD_LEFT_X   8         /* the left panel: title, dots, status */
#define PIN_PAD_LEFT_W   188
/* CANCEL fills the left panel's bottom, level with DEL and OK. */
#define PIN_PAD_CANCEL_X PIN_PAD_LEFT_X
#define PIN_PAD_CANCEL_Y (PIN_PAD_GRID_Y + 3 * (PIN_PAD_KEY_H + PIN_PAD_GAP_Y))
#define PIN_PAD_CANCEL_W PIN_PAD_LEFT_W
#define PIN_PAD_CANCEL_H PIN_PAD_KEY_H
#define PIN_PAD_TITLE_Y  14
#define PIN_PAD_DOTS_Y   100
#define PIN_PAD_STATUS_Y 140
#endif

/** Fill `buf` with `len` random bytes (random_buffer()'s shape). */
typedef void (*PinPadRng)(uint8_t *buf, size_t len);

typedef struct { int x, y, w, h; } PinPadRect;

typedef struct {
    uint8_t digit[PIN_PAD_KEYS];   /* key -> 0..9, or PIN_PAD_NOT_DIGIT */
    char entry[PIN_PAD_MAX_LEN + 1];
    uint8_t len, min_len, max_len;
} PinPad;
#define PIN_PAD_NOT_DIGIT 0xFF

typedef enum {
    PIN_PAD_NONE,      /* nothing (a gap, a dimmed key, a full entry) */
    PIN_PAD_DIGIT,     /* a digit was added */
    PIN_PAD_DELETE,    /* the last digit was removed */
    PIN_PAD_SUBMIT,    /* the PIN was copied out, and the pad wiped */
    PIN_PAD_CANCEL,    /* the pad was wiped; leave */
} PinPadAction;

/**
 * Start an entry: no digits, and the ten digits dealt anew from `rng`.
 * Lengths are clamped to 1..PIN_PAD_MAX_LEN.
 */
void pin_pad_begin(PinPad *p, int min_len, int max_len, PinPadRng rng);

/** Where key `key` (0..PIN_PAD_KEYS-1) is drawn; false for any other. */
bool pin_pad_key_rect(int key, PinPadRect *r);

/** The key at panel point (x, y), or -1 (a gap, the left panel's text). */
int pin_pad_hit(int x, int y);

/** The label a key shows: "0".."9", "DEL", "OK", "CANCEL". */
const char *pin_pad_key_label(const PinPad *p, int key);

/** False for a key that does nothing now: OK below min_len, DEL with no
 *  digits, a digit once the PIN is max_len long. Drawn dimmed. */
bool pin_pad_key_enabled(const PinPad *p, int key);

/**
 * Press `key`. On PIN_PAD_SUBMIT the digits go to `out` (NUL-terminated;
 * the caller zeroes it after use) and the pad, layout included, is wiped;
 * on PIN_PAD_CANCEL the pad is wiped and `out` is left empty. `out` may be
 * NULL only if the caller never lets OK through, so pass it.
 */
PinPadAction pin_pad_press(PinPad *p, int key, char out[PIN_PAD_MAX_LEN + 1]);

/** Zero the digits and the layout. */
void pin_pad_wipe(PinPad *p);

/** Uniform in [0, n) from `rng`, 1 <= n <= 256, by rejection: no bias. */
int pin_pad_uniform(PinPadRng rng, int n);

#endif /* LEEK_PIN_PAD_H */
