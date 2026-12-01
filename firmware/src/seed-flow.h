/**
 * Typing a whole seed phrase on a touch panel, the way touch wallets do it
 * (Trezor Safe 5, Ledger Stax/Flex): count, words, review, hold to import.
 *
 * ---------------------------------------------------------------------------
 * The flow
 *
 *   1. COUNT   - "How many words?": 12 or 24 as two big buttons (the counts
 *                mnemonic-entry.c and the knob flow support), EXIT.
 *   2. WORDS   - "Word N of M" over the seed keyboard (seed-keys.h). Picking
 *                a suggested word stores it and moves to the next word at
 *                once; DEL with nothing typed goes back one word (from the
 *                first word, back to COUNT). EXIT wipes and leaves.
 *   3. REVIEW  - every word, numbered, two columns, scrolling with a
 *                scrollbar (a vertical drag). The BIP-39 checksum is checked
 *                here: when it fails, the header says so and EVERY word is
 *                marked for re-checking - a checksum says the phrase is
 *                wrong, never which word, so none is singled out. Tapping a
 *                word reopens the keyboard for that word alone and comes back
 *                here (and clears that word's mark). IMPORT is offered only
 *                with a good checksum, and is held, not tapped
 *                (TOUCH_UI_HOLD_US, as every protected approval): when the
 *                bar is full, SEED_FLOW_IMPORT, once, finger still down.
 *
 * The phrase is kept as BIP-39 word indices only, never as text, and
 * seed_flow_wipe() zeroes it. Nothing here prints anything.
 *
 * The board hands the result to ui.c's import through the existing
 * mnemonic-entry hand-off (ui_touch_seed_import(), ui.h), which commits the
 * words one by one into MnemonicEntry and runs the same finish as the knob:
 * checksum again, storage, the temporary-seed rule.
 *
 * Pure: touches in (with the time), events and dirty rows out; the backend
 * draws from the state (seed_flow_key_rect() and friends).
 */
#ifndef LEEK_SEED_FLOW_H
#define LEEK_SEED_FLOW_H

#include <stdbool.h>
#include <stdint.h>

#include "touch-panel.h"

#include "seed-keys.h"

#define SEED_FLOW_MAX_WORDS 24

typedef enum { SEED_FLOW_COUNT, SEED_FLOW_WORDS, SEED_FLOW_REVIEW } SeedFlowPhase;

/* Key ids beyond the keyboard's (0..SEED_KEYS_COUNT-1). */
#define SEED_FLOW_KEY_12      100
#define SEED_FLOW_KEY_24      101
#define SEED_FLOW_KEY_EXIT    102      /* COUNT and REVIEW (WORDS has its own) */
#define SEED_FLOW_KEY_IMPORT  103
#define SEED_FLOW_KEY_CELL0   200      /* review cell for word i: CELL0 + i */

/* Review geometry: two columns of cells, four rows visible. */
#if TOUCH_PANEL_SMALL
/* Portrait: one word a row, five rows shown; EXIT narrow beside the
   IMPORT hold. */
#define SEED_FLOW_COLS        1
#define SEED_FLOW_CELL_X0     8
#define SEED_FLOW_CELL_W      (TOUCH_PANEL_W - 2 * SEED_FLOW_CELL_X0)
#define SEED_FLOW_CELL_GAPX   8
#define SEED_FLOW_CELL_Y0     40
#define SEED_FLOW_CELL_H      32
#define SEED_FLOW_CELL_GAPY   4
#define SEED_FLOW_ROWS_SHOWN  5        /* 40 + 5*36 - 4 = 216 */
#define SEED_FLOW_FOOT_Y      226
#define SEED_FLOW_FOOT_H      50       /* ends at 276 */
#define SEED_FLOW_EXIT_W      72
#else
#define SEED_FLOW_CELL_X0     8
#define SEED_FLOW_CELL_W      226
#define SEED_FLOW_CELL_GAPX   12
#define SEED_FLOW_CELL_Y0     44
#define SEED_FLOW_CELL_H      44
#define SEED_FLOW_CELL_GAPY   8
#define SEED_FLOW_ROWS_SHOWN  4
#define SEED_FLOW_FOOT_Y      256
#define SEED_FLOW_FOOT_H      56
#define SEED_FLOW_COLS        2
#define SEED_FLOW_EXIT_W      SEED_FLOW_CELL_W
#endif

typedef enum {
    SEED_FLOW_NONE,      /* nothing to do */
    SEED_FLOW_CHANGED,   /* redraw the dirty rows */
    SEED_FLOW_IMPORT,    /* the hold completed: import the words now */
    SEED_FLOW_CANCEL,    /* wiped; leave */
} SeedFlowEvent;

typedef struct {
    SeedFlowPhase phase;
    int count;                         /* 12 or 24, once chosen */
    int current;                       /* the word being typed (WORDS) */
    int editing;                       /* the word reopened from REVIEW, or -1 */
    uint16_t words[SEED_FLOW_MAX_WORDS];
    bool recheck[SEED_FLOW_MAX_WORDS]; /* marked after a bad checksum */
    bool checksum_ok;
    int review_top;                    /* first row shown (2 words a row) */
    SeedKeys keys;
    /* the touch in progress */
    bool down, dragged;
    int x0, y0, x, y;
    int lit;                           /* the key under the finger, or -1 */
    bool holding, hold_fired;
    int64_t hold_t0;
    int hold_shown;                    /* last progress reported, for redraws */
    /* rows to redraw, [dirty_y0, dirty_y1); empty when equal */
    int dirty_y0, dirty_y1;
} SeedFlow;

/** Start at COUNT, all rows dirty. */
void seed_flow_begin(SeedFlow *f);

/** Zero every word, the prefix, everything. */
void seed_flow_wipe(SeedFlow *f);

/**
 * One touch sample. The caller leaves out pressed samples of a touch the
 * screen guards ignore (touch_ui_ignoring()) but always passes the lift.
 */
SeedFlowEvent seed_flow_touch(SeedFlow *f, bool down, int x, int y, int64_t now_us);

/** Where a key of the current phase is (cells: only while visible). */
bool seed_flow_key_rect(const SeedFlow *f, int key, SeedKeysRect *r);

/** Whether a key of the current phase does anything now. */
bool seed_flow_key_enabled(const SeedFlow *f, int key);

/** The key under (x, y) in the current phase, or -1. */
int seed_flow_hit(const SeedFlow *f, int x, int y);

/** IMPORT's hold, 0..1000, or -1 when not holding. */
int seed_flow_hold_progress(const SeedFlow *f, int64_t now_us);

/** The title of the WORDS phase: "Word 3 of 12", or "Edit word 3". */
void seed_flow_title(const SeedFlow *f, char out[24]);

/** The BIP-39 checksum of `n` (12..24, a multiple of 3) word indices. */
bool seed_flow_checksum(const uint16_t *words, int n);

/** Rows in the review list (2 words a row). */
int seed_flow_review_rows(const SeedFlow *f);

#endif /* LEEK_SEED_FLOW_H */
