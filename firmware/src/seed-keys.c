/*
 * The seed-word keyboard: see seed-keys.h.
 */
#include "seed-keys.h"

#include <string.h>

#include "bip39.h"
#include "memzero.h"

#if SEED_KEYS_ALPHA
static const char *const ROWS[] = {"abcdefg", "hijklmn", "opqrstu", "vwxyz"};
#else
static const char *const ROWS[] = {"qwertyuiop", "asdfghjkl", "zxcvbnm"};
#endif
#define NROWS (int)(sizeof ROWS / sizeof ROWS[0])


const char *seed_keys_word(int index)
{
    if (index < 0 || index >= BIP39_WORD_COUNT) return NULL;
    return BIP39_WORDLIST_ENGLISH[index];
}

/* First word >= prefix in the sorted list, comparing only the prefix. */
static int lower_bound(const char *prefix, size_t len)
{
    int lo = 0, hi = BIP39_WORD_COUNT;
    while (lo < hi) {
        const int mid = (lo + hi) / 2;
        if (strncmp(BIP39_WORDLIST_ENGLISH[mid], prefix, len) < 0) lo = mid + 1;
        else hi = mid;
    }
    return lo;
}

static void refresh(SeedKeys *k)
{
    const size_t len = k->len;
    const int first = lower_bound(k->prefix, len);
    int n = 0;
    k->enabled = 0;
    while (first + n < BIP39_WORD_COUNT &&
           strncmp(BIP39_WORDLIST_ENGLISH[first + n], k->prefix, len) == 0) {
        const char next = BIP39_WORDLIST_ENGLISH[first + n][len];
        if (next >= 'a' && next <= 'z') k->enabled |= 1u << (next - 'a');
        n++;
    }
    k->first = (uint16_t)first;
    k->count = (uint16_t)n;
    /* On offer: the run itself once it is short, or the prefix as a whole
     * word (it sorts first in its run) with what follows it. */
    k->nsugg = 0;
    const bool exact = n > 0 && len > 0 && BIP39_WORDLIST_ENGLISH[first][len] == '\0';
    if (len > 0 && n > 0 && (n <= SEED_KEYS_SUGG_MAX || exact)) {
        for (int i = 0; i < n && i < SEED_KEYS_SUGG_MAX; i++) k->sugg[k->nsugg++] = (uint16_t)(first + i);
    }
}

void seed_keys_reset(SeedKeys *k)
{
    memzero(k, sizeof *k);
    refresh(k);
}

void seed_keys_wipe(SeedKeys *k)
{
    memzero(k, sizeof *k);
}

bool seed_keys_key_rect(int key, SeedKeysRect *r)
{
    if (key >= 0 && key < 26) {
        const char c = (char)('a' + key);
        for (int row = 0; row < NROWS; row++) {
            const char *p = strchr(ROWS[row], c);
            if (!p) continue;
            const int col = (int)(p - ROWS[row]);
            const int n = (int)strlen(ROWS[row]);
            const int y = SEED_KEYS_ROW0_Y + row * (SEED_KEYS_KEY_H + SEED_KEYS_ROW_GAP);
            int x;
            if (SEED_KEYS_ALPHA) {
                /* Rows of seven from the same left edge; DEL follows z. */
                const int width = 7 * SEED_KEYS_KEY_W + 6 * SEED_KEYS_KEY_GAP;
                x = (TOUCH_PANEL_W - width) / 2 + col * (SEED_KEYS_KEY_W + SEED_KEYS_KEY_GAP);
            } else if (row < 2) {
                const int width = n * SEED_KEYS_KEY_W + (n - 1) * SEED_KEYS_KEY_GAP;
                x = (TOUCH_PANEL_W - width) / 2 + col * (SEED_KEYS_KEY_W + SEED_KEYS_KEY_GAP);
            } else {
                const int width = 2 * SEED_KEYS_WIDE_W + n * SEED_KEYS_KEY_W + (n + 1) * SEED_KEYS_KEY_GAP;
                x = (TOUCH_PANEL_W - width) / 2 + SEED_KEYS_WIDE_W + SEED_KEYS_KEY_GAP +
                    col * (SEED_KEYS_KEY_W + SEED_KEYS_KEY_GAP);
            }
            *r = (SeedKeysRect){x, y, SEED_KEYS_KEY_W, SEED_KEYS_KEY_H};
            return true;
        }
        return false;
    }
#if SEED_KEYS_ALPHA
    if (key == SEED_KEY_CANCEL) {
        *r = (SeedKeysRect){TOUCH_PANEL_W - SEED_KEYS_EXIT_W - 8, SEED_KEYS_INFO_Y + 2,
                            SEED_KEYS_EXIT_W, SEED_KEYS_EXIT_H};
        return true;
    }
    if (key == SEED_KEY_DEL) {
        SeedKeysRect z;
        seed_keys_key_rect(SEED_KEY_LETTER('z'), &z);
        *r = (SeedKeysRect){z.x + z.w + SEED_KEYS_KEY_GAP, z.y, SEED_KEYS_WIDE_W, SEED_KEYS_KEY_H};
        return true;
    }
#endif
    if (key == SEED_KEY_CANCEL || key == SEED_KEY_DEL) {
        SeedKeysRect z, m;
        seed_keys_key_rect(SEED_KEY_LETTER('z'), &z);
        seed_keys_key_rect(SEED_KEY_LETTER('m'), &m);
        const int x = key == SEED_KEY_CANCEL ? z.x - SEED_KEYS_KEY_GAP - SEED_KEYS_WIDE_W
                                             : m.x + m.w + SEED_KEYS_KEY_GAP;
        *r = (SeedKeysRect){x, z.y, SEED_KEYS_WIDE_W, SEED_KEYS_KEY_H};
        return true;
    }
    if (key >= SEED_KEY_SUGG0 && key < SEED_KEY_SUGG0 + SEED_KEYS_SUGG_MAX) {
        const int i = key - SEED_KEY_SUGG0;
        *r = (SeedKeysRect){SEED_KEYS_SUGG_X + (i % 2) * (SEED_KEYS_SUGG_W + SEED_KEYS_SUGG_GAPX),
                            SEED_KEYS_SUGG_Y + (i / 2) * (SEED_KEYS_SUGG_H + SEED_KEYS_SUGG_GAPY),
                            SEED_KEYS_SUGG_W, SEED_KEYS_SUGG_H};
        return true;
    }
    return false;
}

int seed_keys_hit(int x, int y)
{
    for (int key = 0; key < SEED_KEYS_COUNT; key++) {
        SeedKeysRect r;
        if (!seed_keys_key_rect(key, &r)) continue;
        /* Half of each gap belongs to the key beside it. */
        const bool sugg = key >= SEED_KEY_SUGG0;
        const int gx = (sugg ? SEED_KEYS_SUGG_GAPX : SEED_KEYS_KEY_GAP) / 2;
        const int gy = (sugg ? SEED_KEYS_SUGG_GAPY : SEED_KEYS_ROW_GAP) / 2;
        if (x >= r.x - gx && x < r.x + r.w + gx && y >= r.y - gy && y < r.y + r.h + gy) return key;
    }
    return -1;
}

bool seed_keys_key_enabled(const SeedKeys *k, int key)
{
    if (key >= 0 && key < 26) return k->len < SEED_KEYS_WORD_MAX && ((k->enabled >> key) & 1u);
    if (key == SEED_KEY_DEL || key == SEED_KEY_CANCEL) return true;
    if (key >= SEED_KEY_SUGG0 && key < SEED_KEY_SUGG0 + SEED_KEYS_SUGG_MAX) {
        return key - SEED_KEY_SUGG0 < k->nsugg;
    }
    return false;
}

const char *seed_keys_key_label(const SeedKeys *k, int key)
{
    static const char LETTERS[] = "a\0b\0c\0d\0e\0f\0g\0h\0i\0j\0k\0l\0m\0n\0o\0p\0q\0r\0s\0t\0u\0v\0w\0x\0y\0z";
    if (key >= 0 && key < 26) return &LETTERS[2 * key];
    /* With nothing typed the key goes back a word, so it says so. */
    if (key == SEED_KEY_DEL) return k->len ? "DEL" : "BACK";
    if (key == SEED_KEY_CANCEL) return "EXIT";
    if (key >= SEED_KEY_SUGG0 && key < SEED_KEY_SUGG0 + SEED_KEYS_SUGG_MAX &&
        key - SEED_KEY_SUGG0 < k->nsugg) {
        return BIP39_WORDLIST_ENGLISH[k->sugg[key - SEED_KEY_SUGG0]];
    }
    return "";
}

SeedKeysAction seed_keys_press(SeedKeys *k, int key, int *word)
{
    if (!seed_keys_key_enabled(k, key)) return SEED_KEYS_NONE;
    if (key == SEED_KEY_CANCEL) {
        seed_keys_wipe(k);
        return SEED_KEYS_CANCEL;
    }
    if (key == SEED_KEY_DEL) {
        if (k->len == 0) return SEED_KEYS_BACK;
        k->prefix[--k->len] = '\0';
        refresh(k);
        return SEED_KEYS_DELETED;
    }
    if (key >= SEED_KEY_SUGG0) {
        const int w = k->sugg[key - SEED_KEY_SUGG0];
        if (word) *word = w;
        seed_keys_reset(k);
        return SEED_KEYS_WORD;
    }
    k->prefix[k->len++] = (char)('a' + key);
    k->prefix[k->len] = '\0';
    refresh(k);
    return SEED_KEYS_TYPED;
}
