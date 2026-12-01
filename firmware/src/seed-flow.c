/*
 * The touch seed flow: see seed-flow.h.
 */
#include "seed-flow.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "memzero.h"
#include "sha2.h"
#include "touch-ui.h"

#define PANEL_H 320

static void dirty(SeedFlow *f, int y0, int y1)
{
    if (y0 < 0) y0 = 0;
    if (y1 > PANEL_H) y1 = PANEL_H;
    if (y0 >= y1) return;
    if (f->dirty_y0 >= f->dirty_y1) {
        f->dirty_y0 = y0;
        f->dirty_y1 = y1;
        return;
    }
    if (y0 < f->dirty_y0) f->dirty_y0 = y0;
    if (y1 > f->dirty_y1) f->dirty_y1 = y1;
}

static void dirty_all(SeedFlow *f) { dirty(f, 0, PANEL_H); }

static void dirty_key(SeedFlow *f, int key)
{
    SeedKeysRect r;
    if (key >= 0 && seed_flow_key_rect(f, key, &r)) dirty(f, r.y, r.y + r.h);
}

void seed_flow_begin(SeedFlow *f)
{
    memzero(f, sizeof *f);
    f->phase = SEED_FLOW_COUNT;
    f->editing = -1;
    f->lit = -1;
    seed_keys_reset(&f->keys);
    dirty_all(f);
}

void seed_flow_wipe(SeedFlow *f)
{
    memzero(f, sizeof *f);
    f->editing = -1;
    f->lit = -1;
}

/* ---------------------------------------------------------------- checksum */

bool seed_flow_checksum(const uint16_t *words, int n)
{
    if (n < 12 || n > SEED_FLOW_MAX_WORDS || n % 3) return false;
    /* 11 bits a word, big-endian: ENT bits of entropy, then ENT/32 of hash. */
    uint8_t bits[(SEED_FLOW_MAX_WORDS * 11 + 7) / 8] = {0};
    for (int i = 0; i < n; i++) {
        if (words[i] >= 2048) return false;
        for (int b = 0; b < 11; b++) {
            if ((words[i] >> (10 - b)) & 1) {
                const int at = i * 11 + b;
                bits[at / 8] |= (uint8_t)(0x80 >> (at % 8));
            }
        }
    }
    const int cs = n / 3, ent_bytes = (n * 11 - cs) / 8;
    uint8_t hash[SHA256_DIGEST_LENGTH];
    sha256_Raw(bits, (size_t)ent_bytes, hash);
    const uint8_t want = (uint8_t)(hash[0] >> (8 - cs)), got = (uint8_t)(bits[ent_bytes] >> (8 - cs));
    memzero(bits, sizeof bits);
    memzero(hash, sizeof hash);
    return want == got;
}

/* ------------------------------------------------------------------ layout */

int seed_flow_review_rows(const SeedFlow *f) { return (f->count + SEED_FLOW_COLS - 1) / SEED_FLOW_COLS; }

static int max_top(const SeedFlow *f)
{
    const int m = seed_flow_review_rows(f) - SEED_FLOW_ROWS_SHOWN;
    return m > 0 ? m : 0;
}

bool seed_flow_key_rect(const SeedFlow *f, int key, SeedKeysRect *r)
{
    switch (f->phase) {
    case SEED_FLOW_COUNT:
#if TOUCH_PANEL_SMALL
        /* Stacked, under the question. */
        if (key == SEED_FLOW_KEY_12) { *r = (SeedKeysRect){20, 64, TOUCH_PANEL_W - 40, 66}; return true; }
        if (key == SEED_FLOW_KEY_24) { *r = (SeedKeysRect){20, 142, TOUCH_PANEL_W - 40, 66}; return true; }
#else
        if (key == SEED_FLOW_KEY_12) { *r = (SeedKeysRect){30, 80, 200, 120}; return true; }
        if (key == SEED_FLOW_KEY_24) { *r = (SeedKeysRect){250, 80, 200, 120}; return true; }
#endif
        if (key == SEED_FLOW_KEY_EXIT) {
            *r = (SeedKeysRect){SEED_FLOW_CELL_X0, SEED_FLOW_FOOT_Y, SEED_FLOW_CELL_W, SEED_FLOW_FOOT_H};
            return true;
        }
        return false;
    case SEED_FLOW_WORDS:
        return key >= 0 && key < SEED_KEYS_COUNT && seed_keys_key_rect(key, r);
    case SEED_FLOW_REVIEW:
        if (key == SEED_FLOW_KEY_EXIT || key == SEED_FLOW_KEY_IMPORT) {
            /* EXIT on the left, IMPORT taking the rest of the row. */
            const int ix = SEED_FLOW_CELL_X0 + SEED_FLOW_EXIT_W + SEED_FLOW_CELL_GAPX;
            if (key == SEED_FLOW_KEY_EXIT)
                *r = (SeedKeysRect){SEED_FLOW_CELL_X0, SEED_FLOW_FOOT_Y, SEED_FLOW_EXIT_W, SEED_FLOW_FOOT_H};
            else
                *r = (SeedKeysRect){ix, SEED_FLOW_FOOT_Y, TOUCH_PANEL_W - SEED_FLOW_CELL_X0 - ix, SEED_FLOW_FOOT_H};
            return true;
        }
        if (key >= SEED_FLOW_KEY_CELL0 && key < SEED_FLOW_KEY_CELL0 + f->count) {
            const int i = key - SEED_FLOW_KEY_CELL0, row = i / SEED_FLOW_COLS - f->review_top, col = i % SEED_FLOW_COLS;
            if (row < 0 || row >= SEED_FLOW_ROWS_SHOWN) return false;
            *r = (SeedKeysRect){SEED_FLOW_CELL_X0 + col * (SEED_FLOW_CELL_W + SEED_FLOW_CELL_GAPX),
                                SEED_FLOW_CELL_Y0 + row * (SEED_FLOW_CELL_H + SEED_FLOW_CELL_GAPY),
                                SEED_FLOW_CELL_W, SEED_FLOW_CELL_H};
            return true;
        }
        return false;
    }
    return false;
}

bool seed_flow_key_enabled(const SeedFlow *f, int key)
{
    if (f->phase == SEED_FLOW_WORDS) return seed_keys_key_enabled(&f->keys, key);
    if (key == SEED_FLOW_KEY_IMPORT) return f->phase == SEED_FLOW_REVIEW && f->checksum_ok;
    SeedKeysRect r;
    return seed_flow_key_rect(f, key, &r);
}

int seed_flow_hit(const SeedFlow *f, int x, int y)
{
    if (f->phase == SEED_FLOW_WORDS) return seed_keys_hit(x, y);
    static const int keys[] = {SEED_FLOW_KEY_12, SEED_FLOW_KEY_24, SEED_FLOW_KEY_EXIT, SEED_FLOW_KEY_IMPORT};
    for (size_t i = 0; i < sizeof keys / sizeof keys[0]; i++) {
        SeedKeysRect r;
        if (seed_flow_key_rect(f, keys[i], &r) && x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h) {
            return keys[i];
        }
    }
    for (int i = 0; i < f->count; i++) {
        SeedKeysRect r;
        if (seed_flow_key_rect(f, SEED_FLOW_KEY_CELL0 + i, &r) && x >= r.x && x < r.x + r.w &&
            y >= r.y && y < r.y + r.h) {
            return SEED_FLOW_KEY_CELL0 + i;
        }
    }
    return -1;
}

void seed_flow_title(const SeedFlow *f, char out[24])
{
    if (f->editing >= 0) snprintf(out, 24, "Edit word %d", f->editing + 1);
    else snprintf(out, 24, "Word %d of %d", f->current + 1, f->count);
}

int seed_flow_hold_progress(const SeedFlow *f, int64_t now_us)
{
    if (!f->holding) return f->hold_fired && f->down ? 1000 : -1;
    const int64_t held = now_us - f->hold_t0;
    if (held <= 0) return 0;
    if (held >= TOUCH_UI_HOLD_US) return 1000;
    return (int)(held * 1000 / TOUCH_UI_HOLD_US);
}

/* ----------------------------------------------------------------- actions */

static bool any_marked(const SeedFlow *f)
{
    for (int i = 0; i < f->count; i++) if (f->recheck[i]) return true;
    return false;
}

/* `keep`: back from editing one word. The marks of the words not looked at
 * yet stay; once every word has been looked at and the sum is still wrong,
 * all are marked again. */
static void enter_review(SeedFlow *f, bool keep)
{
    f->phase = SEED_FLOW_REVIEW;
    f->editing = -1;
    seed_keys_wipe(&f->keys);
    f->checksum_ok = seed_flow_checksum(f->words, f->count);
    if (!f->checksum_ok) {
        /* Which word is wrong is not knowable: ask for all of them. */
        if (!(keep && any_marked(f))) {
            for (int i = 0; i < f->count; i++) f->recheck[i] = true;
        }
    } else {
        memset(f->recheck, 0, sizeof f->recheck);
    }
    if (f->review_top > max_top(f)) f->review_top = max_top(f);
    dirty_all(f);
}

static void enter_words(SeedFlow *f)
{
    f->phase = SEED_FLOW_WORDS;
    seed_keys_reset(&f->keys);
    dirty_all(f);
}

static SeedFlowEvent activate(SeedFlow *f, int key)
{
    switch (f->phase) {
    case SEED_FLOW_COUNT:
        if (key == SEED_FLOW_KEY_EXIT) {
            seed_flow_wipe(f);
            return SEED_FLOW_CANCEL;
        }
        f->count = key == SEED_FLOW_KEY_24 ? 24 : 12;
        f->current = 0;
        f->review_top = 0;
        enter_words(f);
        return SEED_FLOW_CHANGED;

    case SEED_FLOW_WORDS: {
        int word = -1;
        const SeedKeysAction a = seed_keys_press(&f->keys, key, &word);
        switch (a) {
        case SEED_KEYS_NONE:
            return SEED_FLOW_NONE;
        case SEED_KEYS_CANCEL:
            seed_flow_wipe(f);
            return SEED_FLOW_CANCEL;
        case SEED_KEYS_WORD:
            if (f->editing >= 0) {
                f->words[f->editing] = (uint16_t)word;
                enter_review(f, true);
                return SEED_FLOW_CHANGED;
            }
            f->words[f->current++] = (uint16_t)word;
            if (f->current >= f->count) enter_review(f, false);
            else enter_words(f);
            return SEED_FLOW_CHANGED;
        case SEED_KEYS_BACK:
            if (f->editing >= 0) {
                enter_review(f, true);   /* the word is kept as it was */
                return SEED_FLOW_CHANGED;
            }
            if (f->current == 0) {
                f->phase = SEED_FLOW_COUNT;
                seed_keys_wipe(&f->keys);
                dirty_all(f);
                return SEED_FLOW_CHANGED;
            }
            f->current--;
            f->words[f->current] = 0;
            enter_words(f);
            return SEED_FLOW_CHANGED;
        default:   /* a letter typed or removed */
            dirty_all(f);   /* the info box, enabled letters, suggestions */
            return SEED_FLOW_CHANGED;
        }
    }

    case SEED_FLOW_REVIEW:
        if (key == SEED_FLOW_KEY_EXIT) {
            seed_flow_wipe(f);
            return SEED_FLOW_CANCEL;
        }
        if (key >= SEED_FLOW_KEY_CELL0 && key < SEED_FLOW_KEY_CELL0 + f->count) {
            f->editing = key - SEED_FLOW_KEY_CELL0;
            f->recheck[f->editing] = false;
            enter_words(f);
            return SEED_FLOW_CHANGED;
        }
        return SEED_FLOW_NONE;   /* IMPORT is held, never tapped */
    }
    return SEED_FLOW_NONE;
}

static void set_lit(SeedFlow *f, int key)
{
    if (key == f->lit) return;
    dirty_key(f, f->lit);
    f->lit = key;
    dirty_key(f, key);
}

SeedFlowEvent seed_flow_touch(SeedFlow *f, bool down, int x, int y, int64_t now_us)
{
    if (down) {
        if (!f->down) {
            f->down = true;
            f->dragged = false;
            f->hold_fired = false;
            f->x0 = f->x = x;
            f->y0 = f->y = y;
            const int key = seed_flow_hit(f, x, y);
            set_lit(f, seed_flow_key_enabled(f, key) ? key : -1);
            if (f->lit == SEED_FLOW_KEY_IMPORT) {
                f->holding = true;
                f->hold_t0 = now_us;
                f->hold_shown = 0;
            }
            return f->dirty_y0 < f->dirty_y1 ? SEED_FLOW_CHANGED : SEED_FLOW_NONE;
        }
        f->x = x;
        f->y = y;
        if (f->holding) {
            if (seed_flow_hit(f, x, y) != SEED_FLOW_KEY_IMPORT) {
                f->holding = false;   /* slid off: nothing */
                set_lit(f, -1);
                return SEED_FLOW_CHANGED;
            }
            const int p = seed_flow_hold_progress(f, now_us);
            if (p >= 1000) {
                f->holding = false;
                f->hold_fired = true;
                set_lit(f, -1);
                return SEED_FLOW_IMPORT;
            }
            if (p / 25 != f->hold_shown / 25) {
                f->hold_shown = p;
                dirty_key(f, SEED_FLOW_KEY_IMPORT);
                return SEED_FLOW_CHANGED;
            }
            return SEED_FLOW_NONE;
        }
        if (abs(x - f->x0) >= TOUCH_UI_TAP_SLOP || abs(y - f->y0) >= TOUCH_UI_TAP_SLOP) {
            f->dragged = true;
            if (f->lit >= 0) {
                set_lit(f, -1);
                return SEED_FLOW_CHANGED;
            }
        }
        return SEED_FLOW_NONE;
    }

    if (!f->down) return SEED_FLOW_NONE;
    f->down = false;
    if (f->holding || f->hold_fired) {
        f->holding = f->hold_fired = false;
        set_lit(f, -1);
        return SEED_FLOW_CHANGED;   /* the bar empties */
    }
    const int key = f->lit;
    set_lit(f, -1);
    if (f->dragged) {
        /* A vertical drag on the review scrolls it, one row per row of
         * travel, the way a list moves under a finger. */
        const int dy = f->y - f->y0;
        if (f->phase == SEED_FLOW_REVIEW && abs(dy) >= TOUCH_UI_SWIPE_MIN && abs(dy) > abs(f->x - f->x0)) {
            int rows = abs(dy) / (SEED_FLOW_CELL_H + SEED_FLOW_CELL_GAPY);
            if (rows < 1) rows = 1;
            int top = f->review_top + (dy < 0 ? rows : -rows);
            if (top < 0) top = 0;
            if (top > max_top(f)) top = max_top(f);
            if (top != f->review_top) {
                f->review_top = top;
                dirty_all(f);
                return SEED_FLOW_CHANGED;
            }
        }
        return f->dirty_y0 < f->dirty_y1 ? SEED_FLOW_CHANGED : SEED_FLOW_NONE;
    }
    if (key >= 0 && seed_flow_hit(f, f->x, f->y) == key) {
        const SeedFlowEvent e = activate(f, key);
        if (e != SEED_FLOW_NONE) return e;
    }
    return f->dirty_y0 < f->dirty_y1 ? SEED_FLOW_CHANGED : SEED_FLOW_NONE;
}
