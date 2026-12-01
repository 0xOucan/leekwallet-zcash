/* See scan-keys.h. */
#include "scan-keys.h"

#include <stddef.h>

bool scan_keys_rect(int key, ScanKeysRect *out)
{
    if (key < 0 || key >= SCAN_KEYS_COUNT || out == NULL) return false;
    const int col = key % SCAN_KEY_COLS, row = key / SCAN_KEY_COLS;
    out->x = SCAN_KEY_X + col * (SCAN_KEY_W + SCAN_KEY_GAPX);
    out->y = SCAN_KEY_Y0 + row * (SCAN_KEY_H + SCAN_KEY_GAP);
    out->w = SCAN_KEY_W;
    out->h = SCAN_KEY_H;
    return true;
}

int scan_keys_hit(int x, int y)
{
#if SCAN_KEY_COLS > 1
    /* The grid under the picture, with half a gap of slack above it; the
       halves of the panel are the columns, so a gap goes to a neighbour. */
    if (x < 0 || x >= SCAN_KEYS_W || y >= SCAN_KEYS_H || y < SCAN_KEY_Y0 - SCAN_KEY_GAP / 2) return -1;
    const int rows = (SCAN_KEYS_COUNT + SCAN_KEY_COLS - 1) / SCAN_KEY_COLS;
    int row = (y - SCAN_KEY_Y0 + SCAN_KEY_GAP / 2) / (SCAN_KEY_H + SCAN_KEY_GAP);
    if (row >= rows) row = rows - 1;
    const int key = row * SCAN_KEY_COLS + (x < SCAN_KEYS_W / 2 ? 0 : 1);
    return key < SCAN_KEYS_COUNT ? key : -1;
#else
    /* The column, with half a gap of slack on its sides. */
    if (x < SCAN_KEY_X - SCAN_KEY_GAP / 2 || x >= SCAN_KEYS_W) return -1;
    const int pitch = SCAN_KEY_H + SCAN_KEY_GAP;
    /* Each key owns its own rows and the half gap on either side. */
    const int rel = y - SCAN_KEY_Y0 + SCAN_KEY_GAP / 2;
    if (rel < 0) return y >= 0 ? 0 : -1;
    const int key = rel / pitch;
    if (key >= SCAN_KEYS_COUNT) return y < SCAN_KEYS_H ? SCAN_KEYS_COUNT - 1 : -1;
    return key;
#endif
}

uint8_t scan_keys_rotated(uint8_t orientation) { return (uint8_t)((orientation ^ 3u) & 3u); }
uint8_t scan_keys_mirror(uint8_t orientation)  { return (uint8_t)((orientation ^ 1u) & 3u); }

static unsigned parity(uint8_t o) { return (o ^ (o >> 1)) & 1u; }

bool scan_keys_mirrored(uint8_t orientation, uint8_t board_default)
{
    return parity(orientation & 3u) != parity(board_default & 3u);
}

bool scan_keys_upside_down(uint8_t orientation, uint8_t board_default)
{
    /* Half a turn flips vflip; a mirror alone does not touch it. */
    return ((orientation ^ board_default) & 2u) != 0;
}

bool scan_keys_view_source(int quarter, int vx, int vy, int vw, int vh, int sw, int sh, int *sx,
                           int *sy)
{
    quarter &= 3;
    if (sw <= 0 || sh <= 0 || vw <= 0 || vh <= 0) return false;
    const bool odd = quarter & 1;
    const int dw = odd ? sh : sw, dh = odd ? sw : sh;   /* the turned picture */
    /* Fitted whole: the view's width or its height, whichever binds. */
    int rw, rh;
    if ((long)vw * dh <= (long)vh * dw) {
        rw = vw;
        rh = (int)((long)dh * vw / dw);
    } else {
        rh = vh;
        rw = (int)((long)dw * vh / dh);
    }
    const int x = vx - (vw - rw) / 2, y = vy - (vh - rh) / 2;
    if (x < 0 || y < 0 || x >= rw || y >= rh) return false;
    const int u = (int)((long)x * dw / rw), v = (int)((long)y * dh / rh);
    switch (quarter) {
    case 0: *sx = u;          *sy = v;          break;
    case 1: *sx = v;          *sy = sh - 1 - u; break;   /* top-left to top-right */
    case 2: *sx = sw - 1 - u; *sy = sh - 1 - v; break;
    default: *sx = sw - 1 - v; *sy = u;         break;
    }
    return true;
}
