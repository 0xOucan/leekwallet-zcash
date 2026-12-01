/**
 * The touch Scan screen's layout. On 480 x 320 (landscape): the viewfinder
 * at 1.5x on the left, two status lines under it, and a column of four
 * buttons on the right: ZOOM, ROTATE, MIRROR, BACK. On a narrow portrait
 * panel the buttons are two by two under the picture (see the geometry).
 *
 * What the buttons do to the sensor (camera.h's orientation, bit 0 hmirror,
 * bit 1 vflip):
 *   - ROTATE turns the picture half a turn: both bits flip (o ^ 3). The
 *     image keeps its handedness, so a code that read still reads; quirc
 *     finds a QR at any angle, so this is for the person holding it.
 *   - MIRROR flips it left to right (o ^ 1), which changes the handedness:
 *     a mirrored QR is located but never decoded. Whether the picture is
 *     mirrored is the parity of the two bits against the board's default
 *     (scan_keys_mirrored()), which is what the button shows.
 *   - ZOOM steps 1x, 2x, 3x (camera_next_zoom()). BACK leaves.
 *
 * Pure: geometry and orientation arithmetic only, so the host suite checks it.
 */
#ifndef LEEK_SCAN_KEYS_H
#define LEEK_SCAN_KEYS_H

#include <stdbool.h>
#include <stdint.h>

#include "touch-panel.h"

#define SCAN_KEYS_W        TOUCH_PANEL_W
#define SCAN_KEYS_H        TOUCH_PANEL_H

/* The viewfinder source: VIEWFINDER_GRAY_W x _H. */
#define SCAN_VIEW_SRC_W    200
#define SCAN_VIEW_SRC_H    150

#if TOUCH_PANEL_SMALL
/*
 * Portrait (240x284): the viewfinder at 1x, centred at the top, the two
 * lines under it, the buttons two by two at the bottom, BACK bottom right:
 *
 *        +----------------+
 *        |   200 x 150    |
 *        +----------------+
 *          33/56 parts
 *        2x 6fps s:99 r:99
 *   [ ZOOM 2x ] [ ROTATE  ]
 *   [ MIRROR  ] [  BACK   ]
 */
#define SCAN_VIEW_W        SCAN_VIEW_SRC_W
#define SCAN_VIEW_H        SCAN_VIEW_SRC_H
#define SCAN_VIEW_X        ((SCAN_KEYS_W - SCAN_VIEW_W) / 2)
#define SCAN_VIEW_Y        4
#define SCAN_TEXT_X        8
#define SCAN_TEXT_W        (SCAN_KEYS_W - 2 * SCAN_TEXT_X)
#define SCAN_TEXT_Y0       (SCAN_VIEW_Y + SCAN_VIEW_H + 4)    /* 158 */
#define SCAN_TEXT_PITCH    24
#define SCAN_TEXT_CHARS    (SCAN_TEXT_W / 12)
#define SCAN_KEY_COLS      2
#define SCAN_KEY_X         8
#define SCAN_KEY_GAPX      8
#define SCAN_KEY_W         ((SCAN_KEYS_W - 2 * SCAN_KEY_X - SCAN_KEY_GAPX) / 2)   /* 108 */
#define SCAN_KEY_Y0        208
#define SCAN_KEY_H         32
#define SCAN_KEY_GAP       4                                  /* ends at 276 */
#else
/* Landscape: the viewfinder at 3/2 on the left, the lines under it, the
   buttons in a column on the right. */
#define SCAN_VIEW_X        8
#define SCAN_VIEW_Y        8
#define SCAN_VIEW_W        (SCAN_VIEW_SRC_W * 3 / 2)   /* 300 */
#define SCAN_VIEW_H        (SCAN_VIEW_SRC_H * 3 / 2)   /* 225 */

/* The two status lines under it, and how many 16 px characters fit. */
#define SCAN_TEXT_X        SCAN_VIEW_X
#define SCAN_TEXT_W        (SCAN_KEY_X - SCAN_TEXT_X - 8)
#define SCAN_TEXT_Y0       (SCAN_VIEW_Y + SCAN_VIEW_H + 6)    /* 239 */
#define SCAN_TEXT_PITCH    36
#define SCAN_TEXT_CHARS    (SCAN_TEXT_W / 16)

/* The button column. */
#define SCAN_KEY_COLS      1
#define SCAN_KEY_X         332
#define SCAN_KEY_GAPX      0
#define SCAN_KEY_W         (SCAN_KEYS_W - SCAN_KEY_X - 8)     /* 140 */
#define SCAN_KEY_Y0        8
#define SCAN_KEY_H         68
#define SCAN_KEY_GAP       10
#endif

typedef enum {
    SCAN_KEY_ZOOM,
    SCAN_KEY_ROTATE,
    SCAN_KEY_MIRROR,
    SCAN_KEY_BACK,
    SCAN_KEYS_COUNT
} ScanKey;

typedef struct {
    int x, y, w, h;
} ScanKeysRect;

/** The button's rectangle; false for a key that does not exist. */
bool scan_keys_rect(int key, ScanKeysRect *out);

/** The button under (x, y), or -1. A gap between two buttons goes to the
 *  nearer one, so the column has no dead strips. */
int scan_keys_hit(int x, int y);

/** The orientation after ROTATE (half a turn) and after MIRROR. */
uint8_t scan_keys_rotated(uint8_t orientation);
uint8_t scan_keys_mirror(uint8_t orientation);

/** True if the picture is mirrored compared with `board_default`, the
 *  orientation this board's codes decode at. */
bool scan_keys_mirrored(uint8_t orientation, uint8_t board_default);

/** True if it is turned half a turn from `board_default`. */
bool scan_keys_upside_down(uint8_t orientation, uint8_t board_default);

/*
 * ROTATE on glass: the preview turns a quarter clockwise per press, as in a
 * photo editor (0, 90, 180, 270 degrees). The sensor can only flip, so the
 * turn is the preview's alone: the decoder keeps the sensor's picture, and
 * a QR code reads at any angle. Mirroring stays the sensor's (a mirrored
 * code never decodes). `quarter` is 0..3, clockwise.
 */
static inline int scan_keys_quarter_next(int quarter) { return (quarter + 1) & 3; }

/**
 * The source pixel shown at (vx, vy) of a vw x vh view of a sw x sh picture
 * turned `quarter` clockwise and fitted whole, centred. False in the bars a
 * quarter turn leaves beside it (the turned picture is taller than wide).
 */
bool scan_keys_view_source(int quarter, int vx, int vy, int vw, int vh, int sw, int sh, int *sx,
                           int *sy);

#endif
