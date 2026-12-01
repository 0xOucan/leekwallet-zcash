/* The touch seed-word keyboard (src/seed-keys.c). */
#include <stdio.h>
#include <string.h>

#include "bip39.h"
#include "seed-keys.h"

static int failures = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); failures++; } } while (0)

static bool all_zero(const void *v, size_t n)
{
    const unsigned char *b = v;
    for (size_t i = 0; i < n; i++) if (b[i]) return false;
    return true;
}

/* The slow way: does any word start with prefix + c? */
static bool can_follow(const char *prefix, char c)
{
    const size_t n = strlen(prefix);
    for (int i = 0; i < BIP39_WORD_COUNT; i++) {
        const char *w = BIP39_WORDLIST_ENGLISH[i];
        if (strncmp(w, prefix, n) == 0 && w[n] == c) return true;
    }
    return false;
}

static int count_prefix(const char *prefix)
{
    int n = 0;
    for (int i = 0; i < BIP39_WORD_COUNT; i++) {
        if (strncmp(BIP39_WORDLIST_ENGLISH[i], prefix, strlen(prefix)) == 0) n++;
    }
    return n;
}

static void test_wordlist_is_sorted(void)
{
    /* The binary search depends on it. */
    for (int i = 1; i < BIP39_WORD_COUNT; i++) {
        CHECK(strcmp(BIP39_WORDLIST_ENGLISH[i - 1], BIP39_WORDLIST_ENGLISH[i]) < 0);
    }
    CHECK(seed_keys_word(0) && strcmp(seed_keys_word(0), "abandon") == 0);
    CHECK(seed_keys_word(2047) && strcmp(seed_keys_word(2047), "zoo") == 0);
    CHECK(seed_keys_word(-1) == NULL && seed_keys_word(2048) == NULL);
}

static void test_enabled_letters(void)
{
    SeedKeys k;
    seed_keys_reset(&k);
    /* Every first letter but x (no BIP-39 word starts with x). */
    for (char c = 'a'; c <= 'z'; c++) {
        CHECK(seed_keys_key_enabled(&k, SEED_KEY_LETTER(c)) == can_follow("", c));
    }
    CHECK(!seed_keys_key_enabled(&k, SEED_KEY_LETTER('x')));
    CHECK(k.count == BIP39_WORD_COUNT && k.nsugg == 0);

    /* A dimmed letter is ignored. */
    CHECK(seed_keys_press(&k, SEED_KEY_LETTER('x'), NULL) == SEED_KEYS_NONE);
    CHECK(k.len == 0);

    /* Against the slow way, for every 1- and 2-letter prefix that exists. */
    for (char a = 'a'; a <= 'z'; a++) {
        char p1[2] = {a, 0};
        if (!count_prefix(p1)) continue;
        seed_keys_reset(&k);
        CHECK(seed_keys_press(&k, SEED_KEY_LETTER(a), NULL) == SEED_KEYS_TYPED);
        CHECK(k.count == count_prefix(p1));
        for (char b = 'a'; b <= 'z'; b++) {
            CHECK(seed_keys_key_enabled(&k, SEED_KEY_LETTER(b)) == can_follow(p1, b));
        }
        for (char b = 'a'; b <= 'z'; b++) {
            char p2[3] = {a, b, 0};
            if (!count_prefix(p2)) continue;
            SeedKeys k2 = k;
            seed_keys_press(&k2, SEED_KEY_LETTER(b), NULL);
            CHECK(k2.count == count_prefix(p2));
            CHECK(strcmp(k2.prefix, p2) == 0);
        }
    }
}

static void type(SeedKeys *k, const char *s)
{
    for (; *s; s++) CHECK(seed_keys_press(k, SEED_KEY_LETTER(*s), NULL) == SEED_KEYS_TYPED);
}

static void test_suggestions(void)
{
    SeedKeys k;
    int w = -1;

    /* "ab": abandon ability able about above absent absorb abstract absurd
     * abuse: too many to offer. */
    seed_keys_reset(&k);
    CHECK(strcmp(seed_keys_key_label(&k, SEED_KEY_DEL), "BACK") == 0);
    type(&k, "ab");
    CHECK(strcmp(seed_keys_key_label(&k, SEED_KEY_DEL), "DEL") == 0);
    CHECK(k.nsugg == 0);
    CHECK(!seed_keys_key_enabled(&k, SEED_KEY_SUGG0));
    CHECK(seed_keys_press(&k, SEED_KEY_SUGG0, &w) == SEED_KEYS_NONE);
    /* "aba": abandon only, offered on its own. */
    type(&k, "a");
    CHECK(k.count == 1 && k.nsugg == 1);
    CHECK(strcmp(seed_keys_key_label(&k, SEED_KEY_SUGG0), "abandon") == 0);
    CHECK(strcmp(seed_keys_key_label(&k, SEED_KEY_SUGG0 + 1), "") == 0);
    CHECK(seed_keys_press(&k, SEED_KEY_SUGG0, &w) == SEED_KEYS_WORD);
    CHECK(w == 0);
    CHECK(k.len == 0 && k.count == BIP39_WORD_COUNT);   /* ready for the next word */

    /* "add" is a word and a prefix of addict and address: offered first. */
    seed_keys_reset(&k);
    type(&k, "add");
    CHECK(k.nsugg == 3);
    CHECK(strcmp(seed_keys_key_label(&k, SEED_KEY_SUGG0), "add") == 0);
    /* "act" has five words after it (act action actor actress actual): the
     * word itself still comes first, the rest as room allows. */
    seed_keys_reset(&k);
    type(&k, "act");
    CHECK(k.count == 5 && k.nsugg == 4);
    CHECK(strcmp(seed_keys_key_label(&k, SEED_KEY_SUGG0), "act") == 0);
    seed_keys_press(&k, SEED_KEY_SUGG0 + 3, &w);
    CHECK(strcmp(seed_keys_word(w), "actress") == 0);

    /* DEL: a letter, then the way back. */
    seed_keys_reset(&k);
    type(&k, "zo");
    CHECK(seed_keys_press(&k, SEED_KEY_DEL, NULL) == SEED_KEYS_DELETED);
    CHECK(strcmp(k.prefix, "z") == 0 && k.count == count_prefix("z"));
    CHECK(seed_keys_press(&k, SEED_KEY_DEL, NULL) == SEED_KEYS_DELETED);
    CHECK(k.len == 0 && k.count == BIP39_WORD_COUNT);
    CHECK(seed_keys_press(&k, SEED_KEY_DEL, NULL) == SEED_KEYS_BACK);

    /* CANCEL wipes. */
    type(&k, "zoo");
    CHECK(seed_keys_press(&k, SEED_KEY_CANCEL, NULL) == SEED_KEYS_CANCEL);
    CHECK(all_zero(&k, sizeof k));

    /* Bad keys. */
    seed_keys_reset(&k);
    CHECK(seed_keys_press(&k, -1, NULL) == SEED_KEYS_NONE);
    CHECK(seed_keys_press(&k, SEED_KEYS_COUNT, NULL) == SEED_KEYS_NONE);
}

static void test_every_word_reachable(void)
{
    /* Type each word letter by letter, only on enabled keys, until it is on
     * offer, then tap it. Four letters always suffice (BIP-39's own rule). */
    int worst = 0;
    for (int i = 0; i < BIP39_WORD_COUNT; i++) {
        const char *word = BIP39_WORDLIST_ENGLISH[i];
        SeedKeys k;
        seed_keys_reset(&k);
        int got = -1, typed = 0;
        for (size_t n = 0; n <= strlen(word) && got < 0; n++) {
            for (int s = 0; s < k.nsugg; s++) {
                if (k.sugg[s] == i) {
                    CHECK(seed_keys_press(&k, SEED_KEY_SUGG0 + s, &got) == SEED_KEYS_WORD);
                    break;
                }
            }
            if (got >= 0 || n == strlen(word)) break;
            const int key = SEED_KEY_LETTER(word[n]);
            if (!seed_keys_key_enabled(&k, key)) break;
            seed_keys_press(&k, key, NULL);
            typed++;
        }
        if (got != i) {
            printf("unreachable: %s\n", word);
            failures++;
        }
        if (typed > worst) worst = typed;
    }
    CHECK(worst <= 4);
}

static void test_geometry(void)
{
    SeedKeysRect r[SEED_KEYS_COUNT];
    for (int key = 0; key < SEED_KEYS_COUNT; key++) {
        CHECK(seed_keys_key_rect(key, &r[key]));
        CHECK(r[key].x >= 0 && r[key].y >= 0 && r[key].x + r[key].w <= TOUCH_PANEL_W &&
              r[key].y + r[key].h <= TOUCH_PANEL_H);
        CHECK(r[key].h >= (TOUCH_PANEL_SMALL ? 30 : 44));
        /* Every key answers at its centre and corners. */
        CHECK(seed_keys_hit(r[key].x + r[key].w / 2, r[key].y + r[key].h / 2) == key);
        CHECK(seed_keys_hit(r[key].x, r[key].y) == key);
        CHECK(seed_keys_hit(r[key].x + r[key].w - 1, r[key].y + r[key].h - 1) == key);
    }
    SeedKeysRect none;
    CHECK(!seed_keys_key_rect(-1, &none) && !seed_keys_key_rect(SEED_KEYS_COUNT, &none));
    /* No two overlap. */
    for (int a = 0; a < SEED_KEYS_COUNT; a++) {
        for (int b = a + 1; b < SEED_KEYS_COUNT; b++) {
            const bool apart = r[a].x + r[a].w <= r[b].x || r[b].x + r[b].w <= r[a].x ||
                               r[a].y + r[a].h <= r[b].y || r[b].y + r[b].h <= r[a].y;
            CHECK(apart);
        }
    }
#if SEED_KEYS_ALPHA
    /* Portrait: letters 33 tall in rows of seven, a-z; DEL right of z, EXIT
       above the suggestions, right of the title. */
    for (int key = 0; key < 26; key++) CHECK(r[key].h >= 33 && r[key].w >= 29);
    CHECK(r[SEED_KEY_LETTER('a')].x < r[SEED_KEY_LETTER('b')].x);
    CHECK(r[SEED_KEY_LETTER('a')].y < r[SEED_KEY_LETTER('h')].y);
    CHECK(r[SEED_KEY_LETTER('h')].x == r[SEED_KEY_LETTER('a')].x);
    CHECK(r[SEED_KEY_LETTER('o')].y < r[SEED_KEY_LETTER('v')].y);
    CHECK(r[SEED_KEY_DEL].x > r[SEED_KEY_LETTER('z')].x && r[SEED_KEY_DEL].y == r[SEED_KEY_LETTER('z')].y);
    CHECK(r[SEED_KEY_CANCEL].y < r[SEED_KEY_SUGG0].y && r[SEED_KEY_CANCEL].x > SEED_KEYS_INFO_X + SEED_KEYS_INFO_W);
    const SeedKeysRect q = r[SEED_KEY_LETTER('a')], w = r[SEED_KEY_LETTER('b')];
#else
    /* Letter keys are 56 tall; QWERTY order; Cancel left of z, DEL right of m. */
    for (int key = 0; key < 26; key++) CHECK(r[key].h >= 56);
    CHECK(r[SEED_KEY_LETTER('q')].x < r[SEED_KEY_LETTER('w')].x);
    CHECK(r[SEED_KEY_LETTER('q')].y < r[SEED_KEY_LETTER('a')].y);
    CHECK(r[SEED_KEY_LETTER('a')].y < r[SEED_KEY_LETTER('z')].y);
    CHECK(r[SEED_KEY_CANCEL].x < r[SEED_KEY_LETTER('z')].x);
    CHECK(r[SEED_KEY_DEL].x > r[SEED_KEY_LETTER('m')].x);
    const SeedKeysRect q = r[SEED_KEY_LETTER('q')], w = r[SEED_KEY_LETTER('w')];
#endif
    /* A gap between two letters goes to one of them. */
    const int gap_x = q.x + q.w + 1;
    CHECK(gap_x < w.x);
    const int k = seed_keys_hit(gap_x, q.y + 10);
    CHECK(k == SEED_KEY_LETTER(SEED_KEYS_ALPHA ? 'a' : 'q') || k == SEED_KEY_LETTER(SEED_KEYS_ALPHA ? 'b' : 'w'));
    /* The info box is not a key. */
    CHECK(seed_keys_hit(SEED_KEYS_INFO_X + 20, SEED_KEYS_INFO_Y + 40) == -1);
}

int main(void)
{
    test_wordlist_is_sorted();
    test_enabled_letters();
    test_suggestions();
    test_every_word_reachable();
    test_geometry();
    if (failures) {
        printf("test_seed_keys: %d failure(s)\n", failures);
        return 1;
    }
    printf("test_seed_keys: all passed\n");
    return 0;
}
