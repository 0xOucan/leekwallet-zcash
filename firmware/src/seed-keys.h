/**
 * The seed-word keyboard on a touch panel: QWERTY letters that only let a
 * real BIP-39 word be typed, and the matching words to tap.
 *
 * ---------------------------------------------------------------------------
 * What it does
 *
 *   - A letter that cannot continue any English BIP-39 word after the typed
 *     prefix is dimmed and ignored, so a typo cannot get past the first key
 *     that makes it one.
 *   - Once the prefix narrows the list to at most SEED_KEYS_SUGG_MAX words,
 *     they are offered as buttons; a prefix that is itself a word (add, act)
 *     is always offered first, which is how "add" is reachable at all next
 *     to "addict" and "address". BIP-39 words are unique by their first four
 *     letters, so four letters always leave one word, offered on its own.
 *   - DEL removes a letter; on an empty prefix it is labelled BACK and says so (SEED_KEYS_BACK),
 *     so the caller can step back to the previous word. CANCEL wipes and
 *     leaves.
 *
 * The same words, from the same list, as mnemonic-entry.c: trezor-crypto's
 * BIP39_WORDLIST_ENGLISH, which is sorted, so the words that start with a
 * prefix are one run of it found by binary search.
 *
 * ---------------------------------------------------------------------------
 * Layout (480x320, landscape; the portrait one is beside the geometry)
 *
 *   +-----------+ +--------------+ +--------------+
 *   | Word 3    | | suggestion 0 | | suggestion 1 |   44 px
 *   | aba_      | +--------------+ +--------------+
 *   |           | | suggestion 2 | | suggestion 3 |
 *   +-----------+ +--------------+ +--------------+
 *    q  w  e  r  t  y  u  i  o  p                     56 px
 *      a  s  d  f  g  h  j  k  l
 *   [EXIT] z  x  c  v  b  n  m  [DEL]
 *
 * Ten letters across 480 px cannot all be 56 px wide with 12 px gaps: the
 * letter keys are 40x56 with 6 px gaps, and a touch in a gap goes to the
 * nearer key, so each letter answers over 46 px. The suggestion buttons are
 * 136x44 (a whole 8-letter word in the 16x32 font needs 128 px); CANCEL is
 * labelled EXIT, the four letters its key has room for.
 *
 * Pure: the caller draws (pin-pad.h has the same split) and feeds touches.
 */
#ifndef LEEK_SEED_KEYS_H
#define LEEK_SEED_KEYS_H

#include <stdbool.h>
#include <stdint.h>

#include "touch-panel.h"

#define SEED_KEYS_WORD_MAX  8          /* the longest BIP-39 word */
#define SEED_KEYS_SUGG_MAX  4

/* Keys: 0..25 the letters a..z, then these. */
#define SEED_KEY_LETTER(c)  ((c) - 'a')
#define SEED_KEY_DEL        26
#define SEED_KEY_CANCEL     27
#define SEED_KEY_SUGG0      28         /* .. SEED_KEY_SUGG0 + 3 */
#define SEED_KEYS_COUNT     32

/* Geometry, panel pixels. */
#if TOUCH_PANEL_SMALL
/*
 * Portrait (240x284). Ten QWERTY keys across 240 px would be 20 px each,
 * too small for a finger, so the letters go alphabetically in rows of
 * seven, 29x33 px, and EXIT moves to the top right as on the PIN pad:
 *
 *   Word 3 of 12           [EXIT]
 *   aba_
 *   [ suggestion 0 ] [ suggestion 1 ]   30 px
 *   [ suggestion 2 ] [ suggestion 3 ]
 *    a  b  c  d  e  f  g
 *    h  i  j  k  l  m  n
 *    o  p  q  r  s  t  u
 *    v  w  x  y  z  [ DEL ]
 */
#define SEED_KEYS_ALPHA     1          /* rows of seven, a-z */
#define SEED_KEYS_INFO_X    8          /* the title and prefix, unframed */
#define SEED_KEYS_INFO_Y    4
#define SEED_KEYS_INFO_W    (TOUCH_PANEL_W - SEED_KEYS_INFO_X - SEED_KEYS_EXIT_W - 12)
#define SEED_KEYS_INFO_H    56
#define SEED_KEYS_INFO_FRAME 0
#define SEED_KEYS_TITLE_DY  6
#define SEED_KEYS_PREFIX_DY 30
#define SEED_KEYS_EXIT_W    60
#define SEED_KEYS_EXIT_H    34
#define SEED_KEYS_KEY_W     29
#define SEED_KEYS_KEY_H     33
#define SEED_KEYS_KEY_GAP   4
#define SEED_KEYS_ROW_GAP   4
#define SEED_KEYS_ROW0_Y    134        /* 134 + 4*33 + 3*4 = 278 */
#define SEED_KEYS_WIDE_W    (2 * SEED_KEYS_KEY_W + SEED_KEYS_KEY_GAP)   /* DEL */
#define SEED_KEYS_SUGG_X    8
#define SEED_KEYS_SUGG_Y    64
#define SEED_KEYS_SUGG_GAPX 6
#define SEED_KEYS_SUGG_GAPY 4
#define SEED_KEYS_SUGG_W    ((TOUCH_PANEL_W - 2 * SEED_KEYS_SUGG_X - SEED_KEYS_SUGG_GAPX) / 2)
#define SEED_KEYS_SUGG_H    30
#else
#define SEED_KEYS_ALPHA     0          /* QWERTY */
#define SEED_KEYS_INFO_X    8          /* the title and prefix box */
#define SEED_KEYS_INFO_Y    4
#define SEED_KEYS_INFO_W    168
#define SEED_KEYS_INFO_H    96
#define SEED_KEYS_INFO_FRAME 1
#define SEED_KEYS_TITLE_DY  6
#define SEED_KEYS_PREFIX_DY 62
#define SEED_KEYS_KEY_W     40
#define SEED_KEYS_KEY_H     56
#define SEED_KEYS_KEY_GAP   6
#define SEED_KEYS_ROW_GAP   10
#define SEED_KEYS_ROW0_Y    112
#define SEED_KEYS_WIDE_W    64         /* CANCEL and DEL */
#define SEED_KEYS_SUGG_X    (SEED_KEYS_INFO_X + SEED_KEYS_INFO_W + 12)
#define SEED_KEYS_SUGG_Y    SEED_KEYS_INFO_Y
#define SEED_KEYS_SUGG_GAPX 12
#define SEED_KEYS_SUGG_GAPY 8
#define SEED_KEYS_SUGG_W    136
#define SEED_KEYS_SUGG_H    44
#endif

typedef struct { int x, y, w, h; } SeedKeysRect;

typedef struct {
    char prefix[SEED_KEYS_WORD_MAX + 1];
    uint8_t len;
    uint32_t enabled;              /* bit i: letter 'a' + i can follow */
    uint16_t first, count;         /* the run of words that start with prefix */
    uint16_t sugg[SEED_KEYS_SUGG_MAX];   /* word indices on offer */
    uint8_t nsugg;
} SeedKeys;

typedef enum {
    SEED_KEYS_NONE,      /* a gap, a dimmed key */
    SEED_KEYS_TYPED,     /* a letter was added */
    SEED_KEYS_DELETED,   /* a letter was removed */
    SEED_KEYS_BACK,      /* DEL with nothing typed: the caller may step back */
    SEED_KEYS_WORD,      /* a word was chosen (*word); the prefix is cleared */
    SEED_KEYS_CANCEL,    /* wiped; leave */
} SeedKeysAction;

/** Empty prefix: every first letter a word starts with. */
void seed_keys_reset(SeedKeys *k);

/** Zero the prefix and everything derived from it. */
void seed_keys_wipe(SeedKeys *k);

/** Where key `key` is drawn; false for any other value. */
bool seed_keys_key_rect(int key, SeedKeysRect *r);

/** The key under (x, y), gaps split between neighbours; -1 for none. */
int seed_keys_hit(int x, int y);

/** Whether a key does anything now (a dimmed letter, an empty suggestion). */
bool seed_keys_key_enabled(const SeedKeys *k, int key);

/** What a key shows: "a".."z", "DEL", "EXIT" (CANCEL), a suggested word, or "". */
const char *seed_keys_key_label(const SeedKeys *k, int key);

/** Press `key`. On SEED_KEYS_WORD, *word (if not NULL) is its BIP-39 index. */
SeedKeysAction seed_keys_press(SeedKeys *k, int key, int *word);

/** BIP-39 English word `index` (0..2047), or NULL. */
const char *seed_keys_word(int index);

#endif /* LEEK_SEED_KEYS_H */
