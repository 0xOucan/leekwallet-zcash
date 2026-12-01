/* The touch seed flow (src/seed-flow.c): count, words, review, hold. */
#include <stdio.h>
#include <string.h>

#include "bip39.h"
#include "seed-flow.h"
#include "touch-ui.h"

static int failures = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); failures++; } } while (0)

static int64_t now = 1000000;

static SeedFlowEvent tap_xy(SeedFlow *f, int x, int y)
{
    SeedFlowEvent a = seed_flow_touch(f, true, x, y, now);
    now += 60000;
    SeedFlowEvent b = seed_flow_touch(f, false, 0, 0, now);
    now += 60000;
    return b != SEED_FLOW_NONE ? b : a;
}

static SeedFlowEvent tap(SeedFlow *f, int key)
{
    SeedKeysRect r;
    if (!seed_flow_key_rect(f, key, &r)) {
        printf("no rect for key %d in phase %d\n", key, f->phase);
        failures++;
        return SEED_FLOW_NONE;
    }
    return tap_xy(f, r.x + r.w / 2, r.y + r.h / 2);
}

static int word_index(const char *w)
{
    for (int i = 0; i < BIP39_WORD_COUNT; i++) if (!strcmp(BIP39_WORDLIST_ENGLISH[i], w)) return i;
    return -1;
}

/* Type letters until the word is offered, then tap it. */
static bool type_word(SeedFlow *f, const char *w)
{
    const int want = word_index(w);
    for (size_t n = 0; n <= strlen(w); n++) {
        for (int s = 0; s < f->keys.nsugg; s++) {
            if (f->keys.sugg[s] == want) return tap(f, SEED_KEY_SUGG0 + s) == SEED_FLOW_CHANGED;
        }
        if (n == strlen(w)) break;
        if (tap(f, SEED_KEY_LETTER(w[n])) != SEED_FLOW_CHANGED) return false;
    }
    return false;
}

static bool all_zero(const void *v, size_t n)
{
    const unsigned char *b = v;
    for (size_t i = 0; i < n; i++) if (b[i]) return false;
    return true;
}

/* Hold `key` still for `us`, sampling every 10 ms; returns IMPORT if seen
 * (and checks it came before the lift). */
static SeedFlowEvent hold(SeedFlow *f, int key, int64_t us)
{
    SeedKeysRect r;
    seed_flow_key_rect(f, key, &r);
    const int x = r.x + r.w / 2, y = r.y + r.h / 2;
    SeedFlowEvent seen = SEED_FLOW_NONE;
    int imports = 0;
    const int64_t end = now + us;
    for (; now < end; now += 10000) {
        const SeedFlowEvent e = seed_flow_touch(f, true, x, y, now);
        if (e == SEED_FLOW_IMPORT) { seen = e; imports++; }
    }
    const SeedFlowEvent lift = seed_flow_touch(f, false, 0, 0, now);
    CHECK(lift != SEED_FLOW_IMPORT);
    CHECK(imports <= 1);
    now += 10000;
    return seen;
}

static const char *const GOOD12[12] = {"abandon", "abandon", "abandon", "abandon", "abandon", "abandon",
                                       "abandon", "abandon", "abandon", "abandon", "abandon", "about"};

static void type_phrase(SeedFlow *f, const char *const *w, int n)
{
    for (int i = 0; i < n; i++) {
        char title[24];
        seed_flow_title(f, title);
        char want[40];
        snprintf(want, sizeof want, "Word %d of %d", i + 1, n);
        CHECK(strcmp(title, want) == 0);
        CHECK(type_word(f, w[i]));
    }
}

static void test_checksum(void)
{
    uint16_t w[24];
    for (int i = 0; i < 12; i++) w[i] = (uint16_t)word_index(GOOD12[i]);
    CHECK(seed_flow_checksum(w, 12));
    w[11] = (uint16_t)word_index("abandon");
    CHECK(!seed_flow_checksum(w, 12));
    /* Against trezor-crypto's mnemonic_check, on many phrases of both sizes. */
    uint32_t x = 12345;
    for (int t = 0; t < 4000; t++) {
        const int n = (t & 1) ? 24 : 12;
        char phrase[24 * 9 + 1] = "";
        for (int i = 0; i < n; i++) {
            x = x * 1103515245u + 12345u;
            w[i] = (uint16_t)((x >> 8) % 2048);
            if (i) strcat(phrase, " ");
            strcat(phrase, BIP39_WORDLIST_ENGLISH[w[i]]);
        }
        CHECK(seed_flow_checksum(w, n) == (mnemonic_check(phrase) == 1));
    }
    CHECK(!seed_flow_checksum(w, 13) && !seed_flow_checksum(w, 9) && !seed_flow_checksum(w, 27));
}

static void test_count_choice(void)
{
    SeedFlow f;
    seed_flow_begin(&f);
    CHECK(f.phase == SEED_FLOW_COUNT);
    CHECK(f.dirty_y0 == 0 && f.dirty_y1 == 320);
    SeedKeysRect r12, r24;
    CHECK(seed_flow_key_rect(&f, SEED_FLOW_KEY_12, &r12) && seed_flow_key_rect(&f, SEED_FLOW_KEY_24, &r24));
    CHECK(r12.h >= 56 && r24.h >= 56 && r12.w >= 56);
    CHECK(tap(&f, SEED_FLOW_KEY_24) == SEED_FLOW_CHANGED);
    CHECK(f.phase == SEED_FLOW_WORDS && f.count == 24 && f.current == 0);
    /* DEL on the first word goes back to the count. */
    CHECK(tap(&f, SEED_KEY_DEL) == SEED_FLOW_CHANGED);
    CHECK(f.phase == SEED_FLOW_COUNT);
    CHECK(tap(&f, SEED_FLOW_KEY_12) == SEED_FLOW_CHANGED);
    CHECK(f.count == 12);
    /* EXIT on the count: wiped, leave. */
    seed_flow_begin(&f);
    CHECK(tap(&f, SEED_FLOW_KEY_EXIT) == SEED_FLOW_CANCEL);
    /* A tap that slides off its key does nothing. */
    seed_flow_begin(&f);
    seed_flow_touch(&f, true, r12.x + 10, r12.y + 10, now);
    seed_flow_touch(&f, true, r12.x + 10, r12.y + 300, now + 50000);
    CHECK(seed_flow_touch(&f, false, 0, 0, now + 90000) != SEED_FLOW_CANCEL);
    CHECK(f.phase == SEED_FLOW_COUNT);
}

static void test_auto_advance_and_back(void)
{
    SeedFlow f;
    seed_flow_begin(&f);
    tap(&f, SEED_FLOW_KEY_12);
    CHECK(type_word(&f, "zoo"));
    CHECK(f.current == 1 && f.keys.len == 0 && f.words[0] == 2047);   /* advanced at once */
    CHECK(type_word(&f, "act"));
    CHECK(f.current == 2);
    /* Typing then DEL removes a letter; DEL on nothing goes back a word. */
    tap(&f, SEED_KEY_LETTER('z'));
    CHECK(f.keys.len == 1);
    tap(&f, SEED_KEY_DEL);
    CHECK(f.keys.len == 0 && f.current == 2);
    tap(&f, SEED_KEY_DEL);
    CHECK(f.current == 1 && f.words[1] == 0);
    CHECK(type_word(&f, "add"));
    CHECK(f.words[1] == word_index("add"));
    /* EXIT in the keyboard wipes everything. */
    CHECK(tap(&f, SEED_KEY_CANCEL) == SEED_FLOW_CANCEL);
    CHECK(all_zero(f.words, sizeof f.words) && all_zero(&f.keys, sizeof f.keys));
}

static void test_review_and_edit(void)
{
    SeedFlow f;
    seed_flow_begin(&f);
    tap(&f, SEED_FLOW_KEY_12);
    type_phrase(&f, GOOD12, 12);
    CHECK(f.phase == SEED_FLOW_REVIEW && f.checksum_ok);
    for (int i = 0; i < 12; i++) CHECK(!f.recheck[i]);
    /* Two words a row on 480 px (six rows, four shown), one on a narrow
       panel (twelve, five shown). */
    const int rows = (12 + SEED_FLOW_COLS - 1) / SEED_FLOW_COLS, max_top = rows - SEED_FLOW_ROWS_SHOWN;
    const int pitch = SEED_FLOW_CELL_H + SEED_FLOW_CELL_GAPY, shown = SEED_FLOW_ROWS_SHOWN * SEED_FLOW_COLS;
    CHECK(seed_flow_review_rows(&f) == rows);
    /* The rows that fit are shown; the next word is below. */
    SeedKeysRect r;
    CHECK(seed_flow_key_rect(&f, SEED_FLOW_KEY_CELL0 + shown - 1, &r));
    CHECK(!seed_flow_key_rect(&f, SEED_FLOW_KEY_CELL0 + shown, &r));
    /* Drag up 120 px: it scrolls a row per pitch, and opens nothing. */
    const int y0 = TOUCH_PANEL_SMALL ? 200 : 220, top1 = 120 / pitch < max_top ? 120 / pitch : max_top;
    seed_flow_touch(&f, true, 200, y0, now);
    seed_flow_touch(&f, true, 200, y0 - 60, now + 30000);
    seed_flow_touch(&f, true, 200, y0 - 120, now + 60000);
    CHECK(seed_flow_touch(&f, false, 0, 0, now + 90000) == SEED_FLOW_CHANGED);
    now += 100000;
    CHECK(f.phase == SEED_FLOW_REVIEW && f.review_top == top1);
    CHECK(seed_flow_key_rect(&f, SEED_FLOW_KEY_CELL0 + (top1 + SEED_FLOW_ROWS_SHOWN) * SEED_FLOW_COLS - 1, &r));
    /* It stops at the end (a 200 px drag, inside the list). */
    const int y1 = TOUCH_PANEL_SMALL ? 210 : 240;
    seed_flow_touch(&f, true, 200, y1, now);
    seed_flow_touch(&f, true, 200, y1 - 200, now + 30000);
    seed_flow_touch(&f, false, 0, 0, now + 60000);
    now += 100000;
    CHECK(f.review_top == max_top);
    CHECK(seed_flow_key_rect(&f, SEED_FLOW_KEY_CELL0 + 11, &r));

    /* Tap word 12: the keyboard for that word alone, then back here. */
    CHECK(tap(&f, SEED_FLOW_KEY_CELL0 + 11) == SEED_FLOW_CHANGED);
    CHECK(f.phase == SEED_FLOW_WORDS && f.editing == 11);
    char title[24];
    seed_flow_title(&f, title);
    CHECK(strcmp(title, "Edit word 12") == 0);
    CHECK(type_word(&f, "abandon"));
    CHECK(f.phase == SEED_FLOW_REVIEW && f.editing == -1 && f.current == 12);
    CHECK(f.words[11] == word_index("abandon"));
    for (int i = 0; i < 11; i++) CHECK(f.words[i] == word_index("abandon"));
    /* ...which breaks the checksum: every word is marked, IMPORT is off. */
    CHECK(!f.checksum_ok);
    for (int i = 0; i < 12; i++) CHECK(f.recheck[i]);
    CHECK(!seed_flow_key_enabled(&f, SEED_FLOW_KEY_IMPORT));
    CHECK(hold(&f, SEED_FLOW_KEY_IMPORT, TOUCH_UI_HOLD_US + 200000) == SEED_FLOW_NONE);

    /* Looking at a word clears its mark only; DEL leaves the word as it was. */
    CHECK(!seed_flow_key_rect(&f, SEED_FLOW_KEY_CELL0 + 3, &r));   /* scrolled off */
    f.review_top = 0;
    tap(&f, SEED_FLOW_KEY_CELL0 + 3);
    CHECK(f.phase == SEED_FLOW_WORDS && f.editing == 3);
    tap(&f, SEED_KEY_DEL);
    CHECK(f.phase == SEED_FLOW_REVIEW && f.words[3] == word_index("abandon"));
    CHECK(!f.recheck[3] && f.recheck[0] && f.recheck[11]);

    /* Fix the last word: the sum is good, every mark goes, IMPORT is on. */
    f.review_top = max_top;
    tap(&f, SEED_FLOW_KEY_CELL0 + 11);
    CHECK(type_word(&f, "about"));
    CHECK(f.checksum_ok);
    for (int i = 0; i < 12; i++) CHECK(!f.recheck[i]);
    CHECK(seed_flow_key_enabled(&f, SEED_FLOW_KEY_IMPORT));
}

static void test_bad_checksum_first_time(void)
{
    SeedFlow f;
    seed_flow_begin(&f);
    tap(&f, SEED_FLOW_KEY_12);
    static const char *const bad[12] = {"zoo", "zoo", "zoo", "zoo", "zoo", "zoo",
                                        "zoo", "zoo", "zoo", "zoo", "zoo", "zoo"};
    type_phrase(&f, bad, 12);
    CHECK(f.phase == SEED_FLOW_REVIEW && !f.checksum_ok);
    for (int i = 0; i < 12; i++) CHECK(f.recheck[i]);
    for (int i = 12; i < SEED_FLOW_MAX_WORDS; i++) CHECK(!f.recheck[i]);
}

static void test_hold_to_import(void)
{
    SeedFlow f;
    seed_flow_begin(&f);
    tap(&f, SEED_FLOW_KEY_12);
    type_phrase(&f, GOOD12, 12);
    CHECK(f.checksum_ok);
    /* A tap is not an import. */
    CHECK(tap(&f, SEED_FLOW_KEY_IMPORT) != SEED_FLOW_IMPORT);
    /* Lifted early: nothing. */
    CHECK(hold(&f, SEED_FLOW_KEY_IMPORT, TOUCH_UI_HOLD_US - 30000) == SEED_FLOW_NONE);
    CHECK(seed_flow_hold_progress(&f, now) == -1);
    /* Slid off: nothing. */
    SeedKeysRect r;
    seed_flow_key_rect(&f, SEED_FLOW_KEY_IMPORT, &r);
    seed_flow_touch(&f, true, r.x + 20, r.y + 20, now);
    CHECK(seed_flow_hold_progress(&f, now + TOUCH_UI_HOLD_US / 2) == 500);
    CHECK(seed_flow_touch(&f, true, r.x + 20, r.y - 100, now + 500000) == SEED_FLOW_CHANGED);
    CHECK(seed_flow_touch(&f, true, r.x + 20, r.y + 20, now + 2 * TOUCH_UI_HOLD_US) != SEED_FLOW_IMPORT);
    seed_flow_touch(&f, false, 0, 0, now + 2 * TOUCH_UI_HOLD_US + 1);
    now += 3 * TOUCH_UI_HOLD_US;
    /* Held: IMPORT once, while still down; the words are intact for it. */
    CHECK(hold(&f, SEED_FLOW_KEY_IMPORT, TOUCH_UI_HOLD_US + 300000) == SEED_FLOW_IMPORT);
    CHECK(f.words[11] == word_index("about"));
    seed_flow_wipe(&f);
    CHECK(all_zero(f.words, sizeof f.words));

    /* 24 words: the review scrolls further, and still imports. */
    seed_flow_begin(&f);
    tap(&f, SEED_FLOW_KEY_24);
    const char *w24[24];
    for (int i = 0; i < 23; i++) w24[i] = "abandon";
    w24[23] = "art";
    type_phrase(&f, w24, 24);
    CHECK(f.checksum_ok && seed_flow_review_rows(&f) == 24 / SEED_FLOW_COLS);
    CHECK(hold(&f, SEED_FLOW_KEY_IMPORT, TOUCH_UI_HOLD_US + 100000) == SEED_FLOW_IMPORT);
    /* EXIT on the review wipes and leaves. */
    CHECK(tap(&f, SEED_FLOW_KEY_EXIT) == SEED_FLOW_CANCEL);
    CHECK(all_zero(f.words, sizeof f.words));
}

static void test_geometry(void)
{
    SeedFlow f;
    seed_flow_begin(&f);
    tap(&f, SEED_FLOW_KEY_24);
    for (int i = 0; i < 24; i++) f.words[i] = 1;
    f.current = 24;
    f.phase = SEED_FLOW_REVIEW;
    const int max_top = 24 / SEED_FLOW_COLS - SEED_FLOW_ROWS_SHOWN;
    for (int top = 0; top <= max_top; top++) {
        f.review_top = top;
        int shown = 0;
        for (int i = 0; i < 24; i++) {
            SeedKeysRect r;
            if (!seed_flow_key_rect(&f, SEED_FLOW_KEY_CELL0 + i, &r)) continue;
            shown++;
            CHECK(r.y >= SEED_FLOW_CELL_Y0 && r.y + r.h <= SEED_FLOW_FOOT_Y && r.x + r.w <= TOUCH_PANEL_W - 6);
            CHECK(seed_flow_hit(&f, r.x + r.w / 2, r.y + r.h / 2) == SEED_FLOW_KEY_CELL0 + i);
        }
        CHECK(shown == SEED_FLOW_ROWS_SHOWN * SEED_FLOW_COLS);
    }
    SeedKeysRect a, b;
    seed_flow_key_rect(&f, SEED_FLOW_KEY_EXIT, &a);
    seed_flow_key_rect(&f, SEED_FLOW_KEY_IMPORT, &b);
    const int min_h = TOUCH_PANEL_SMALL ? 48 : 56, min_gap = TOUCH_PANEL_SMALL ? 8 : 12;
    CHECK(a.x < b.x && a.h >= min_h && b.h >= min_h && b.x - (a.x + a.w) >= min_gap);
    CHECK(b.x + b.w <= TOUCH_PANEL_W && b.y + b.h <= TOUCH_PANEL_H);
}

int main(void)
{
    test_checksum();
    test_count_choice();
    test_auto_advance_and_back();
    test_review_and_edit();
    test_bad_checksum_first_time();
    test_hold_to_import();
    test_geometry();
    if (failures) {
        printf("test_seed_flow: %d failure(s)\n", failures);
        return 1;
    }
    printf("test_seed_flow: all passed\n");
    return 0;
}
