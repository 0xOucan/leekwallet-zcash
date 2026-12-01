/* The shuffled touch PIN pad (src/pin-pad.c). */
#include <stdio.h>
#include <string.h>

#include "pin-pad.h"
#include "pin.h"

static int failures = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); failures++; } } while (0)

_Static_assert(PIN_PAD_MAX_LEN == PIN_MAX_LENGTH, "pin-pad.h and pin.h disagree");

/* ----------------------------------------------------------- fake RNGs */

/* A fixed byte stream, replayed. */
static const uint8_t *script;
static size_t script_len, script_pos;
static int rng_calls;
static void scripted_rng(uint8_t *buf, size_t len)
{
    rng_calls++;
    for (size_t i = 0; i < len; i++) buf[i] = script[script_pos++ % script_len];
}

/* Every byte value once, in order: 0, 1, ..., 255, 0, ... */
static unsigned sweep;
static void sweep_rng(uint8_t *buf, size_t len)
{
    for (size_t i = 0; i < len; i++) buf[i] = (uint8_t)(sweep++);
}

/* A good PRNG for the statistics (xorshift64*), seeded per test. */
static uint64_t xs;
static void xs_rng(uint8_t *buf, size_t len)
{
    for (size_t i = 0; i < len; i++) {
        xs ^= xs >> 12; xs ^= xs << 25; xs ^= xs >> 27;
        buf[i] = (uint8_t)((xs * 0x2545F4914F6CDD1DULL) >> 56);
    }
}

static const int DIGIT_KEYS[10] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 10};

static bool is_permutation(const PinPad *p)
{
    int seen[10] = {0};
    for (int i = 0; i < 10; i++) {
        const int d = p->digit[DIGIT_KEYS[i]];
        if (d < 0 || d > 9) return false;
        seen[d]++;
    }
    for (int d = 0; d < 10; d++) if (seen[d] != 1) return false;
    return p->digit[PIN_PAD_KEY_DEL] == PIN_PAD_NOT_DIGIT && p->digit[PIN_PAD_KEY_OK] == PIN_PAD_NOT_DIGIT &&
           p->digit[PIN_PAD_KEY_CANCEL] == PIN_PAD_NOT_DIGIT;
}

static bool all_zero(const void *v, size_t n)
{
    const uint8_t *b = v;
    for (size_t i = 0; i < n; i++) if (b[i]) return false;
    return true;
}

/* ---------------------------------------------------------------- tests */

static void test_uniform_is_exact(void)
{
    /* Over one sweep of all 256 byte values, every n in 2..256 gets each
     * outcome exactly floor(256/n) times: the rejected tail is the only
     * difference from 256 / n, so there is no bias at all. */
    for (int n = 2; n <= 256; n++) {
        int count[256] = {0};
        const int per = 256 / n;
        sweep = 0;
        /* Each call takes bytes until one is accepted; per * n accepted
         * values use up exactly the first 256 bytes, the tail rejected. */
        for (int i = 0; i < per * n; i++) count[pin_pad_uniform(sweep_rng, n)]++;
        for (int v = 0; v < n; v++) CHECK(count[v] == per);
    }
    /* A rejected byte is skipped: 250..255 are not taken for n = 10. */
    static const uint8_t s[] = {255, 250, 7};
    script = s; script_len = sizeof s; script_pos = 0;
    CHECK(pin_pad_uniform(scripted_rng, 10) == 7);
    CHECK(pin_pad_uniform(scripted_rng, 1) == 0);
}

static void test_deterministic_with_fake_rng(void)
{
    static const uint8_t zeros[] = {0};
    script = zeros; script_len = 1; script_pos = 0;
    PinPad a, b;
    pin_pad_begin(&a, PIN_MIN_LENGTH, PIN_MAX_LENGTH, scripted_rng);
    script_pos = 0;
    pin_pad_begin(&b, PIN_MIN_LENGTH, PIN_MAX_LENGTH, scripted_rng);
    CHECK(memcmp(a.digit, b.digit, sizeof a.digit) == 0);
    CHECK(is_permutation(&a));
    /* All-zero bytes: every swap picks j = 0, a known permutation. Fisher-
     * Yates from the top with j = 0 each time rotates: order = 1..9, 0. */
    for (int i = 0; i < 9; i++) CHECK(a.digit[DIGIT_KEYS[i]] == i + 1);
    CHECK(a.digit[DIGIT_KEYS[9]] == 0);

    /* One RNG call (32 bytes) is enough for a whole shuffle with no rejects. */
    rng_calls = 0;
    pin_pad_begin(&a, 4, 8, scripted_rng);
    CHECK(rng_calls == 1);

    /* Different bytes, different pad. */
    xs = 42;
    pin_pad_begin(&a, 4, 8, xs_rng);
    xs = 43;
    pin_pad_begin(&b, 4, 8, xs_rng);
    CHECK(is_permutation(&a) && is_permutation(&b));
    CHECK(memcmp(a.digit, b.digit, sizeof a.digit) != 0);
}

static void test_shuffle_uniformity(void)
{
    /* Every digit at every key about 1/10 of the time, and the 10! layouts
     * spread out (no two consecutive pads equal more than chance allows). */
    enum { N = 100000 };
    static int at[10][10];
    memset(at, 0, sizeof at);
    xs = 0x9E3779B97F4A7C15ULL;
    PinPad p, prev;
    int repeats = 0;
    memset(&prev, 0, sizeof prev);
    for (int n = 0; n < N; n++) {
        pin_pad_begin(&p, 4, 8, xs_rng);
        if (!is_permutation(&p)) { CHECK(!"not a permutation"); break; }
        for (int i = 0; i < 10; i++) at[i][p.digit[DIGIT_KEYS[i]]]++;
        if (n && memcmp(p.digit, prev.digit, sizeof p.digit) == 0) repeats++;
        prev = p;
    }
    /* Expect 10000 each, sd ~95: 4% is over 4 sd. And a chi-square over the
     * 100 cells (81 degrees of freedom: mean 81, sd ~13). */
    double chi = 0;
    for (int i = 0; i < 10; i++) {
        for (int d = 0; d < 10; d++) {
            CHECK(at[i][d] > N / 10 * 96 / 100 && at[i][d] < N / 10 * 104 / 100);
            const double e = N / 10.0, o = at[i][d];
            chi += (o - e) * (o - e) / e;
        }
    }
    CHECK(chi < 150.0);
    CHECK(repeats < 5);   /* 1 in 3.6 million per pair */
}

static void test_geometry(void)
{
    /* Keys >= 56 px tall, gaps >= 12 px (portrait: 36 tall, 6 px), all on
       the panel, none overlap. */
    const int min_h = TOUCH_PANEL_SMALL ? 36 : 56, min_w = TOUCH_PANEL_SMALL ? 60 : 56;
    const int min_gap = TOUCH_PANEL_SMALL ? 6 : 12;
    PinPadRect r[PIN_PAD_KEYS];
    for (int k = 0; k < PIN_PAD_KEYS; k++) {
        CHECK(pin_pad_key_rect(k, &r[k]));
        CHECK(r[k].h >= min_h && r[k].w >= min_w);
        CHECK(r[k].x >= 0 && r[k].y >= 0);
        CHECK(r[k].x + r[k].w <= PIN_PAD_PANEL_W && r[k].y + r[k].h <= PIN_PAD_PANEL_H);
    }
    PinPadRect none;
    CHECK(!pin_pad_key_rect(-1, &none) && !pin_pad_key_rect(PIN_PAD_KEYS, &none));
    for (int a = 0; a < PIN_PAD_KEYS; a++) {
        for (int b = a + 1; b < PIN_PAD_KEYS; b++) {
            const int gx = r[b].x >= r[a].x + r[a].w ? r[b].x - (r[a].x + r[a].w)
                         : r[a].x >= r[b].x + r[b].w ? r[a].x - (r[b].x + r[b].w) : -1;
            const int gy = r[b].y >= r[a].y + r[a].h ? r[b].y - (r[a].y + r[a].h)
                         : r[a].y >= r[b].y + r[b].h ? r[a].y - (r[b].y + r[b].h) : -1;
            CHECK(gx >= min_gap || gy >= min_gap);
        }
    }
    /* Every key's centre hits it; gaps and the left panel's text hit nothing. */
    for (int k = 0; k < PIN_PAD_KEYS; k++) {
        CHECK(pin_pad_hit(r[k].x + r[k].w / 2, r[k].y + r[k].h / 2) == k);
        CHECK(pin_pad_hit(r[k].x, r[k].y) == k);
        CHECK(pin_pad_hit(r[k].x + r[k].w - 1, r[k].y + r[k].h - 1) == k);
    }
    CHECK(pin_pad_hit(r[0].x + r[0].w + 5, r[0].y + 10) == -1);   /* gap */
    CHECK(pin_pad_hit(r[0].x + 10, r[0].y + r[0].h + 5) == -1);
    CHECK(pin_pad_hit(PIN_PAD_LEFT_X + 10, PIN_PAD_TITLE_Y + 10) == -1);   /* title */
    CHECK(pin_pad_hit(-1, -1) == -1 && pin_pad_hit(PIN_PAD_PANEL_W - 1, PIN_PAD_PANEL_H - 1) == -1);
    CHECK(r[PIN_PAD_KEY_OK].x > r[PIN_PAD_KEY_DEL].x);
    CHECK(r[PIN_PAD_KEY_OK].y == r[PIN_PAD_KEY_DEL].y);
#if TOUCH_PANEL_SMALL
    /* Portrait: Cancel at the top right, above the grid. */
    CHECK(r[PIN_PAD_KEY_CANCEL].y + r[PIN_PAD_KEY_CANCEL].h < r[0].y);
    CHECK(r[PIN_PAD_KEY_CANCEL].x > PIN_PAD_LEFT_X + PIN_PAD_LEFT_W);
#else
    /* Cancel left, OK right, DEL and OK on the bottom row. */
    CHECK(r[PIN_PAD_KEY_CANCEL].x < r[PIN_PAD_KEY_DEL].x);
    CHECK(r[PIN_PAD_KEY_OK].y == r[PIN_PAD_KEY_CANCEL].y);
#endif
}

static void type(PinPad *p, const char *digits)
{
    for (const char *c = digits; *c; c++) {
        for (int k = 0; k < PIN_PAD_KEYS; k++) {
            if (p->digit[k] == *c - '0') {
                CHECK(pin_pad_press(p, k, NULL) == PIN_PAD_DIGIT);
                break;
            }
        }
    }
}

static void test_entry(void)
{
    xs = 7;
    PinPad p;
    char out[PIN_PAD_MAX_LEN + 1];
    pin_pad_begin(&p, PIN_MIN_LENGTH, PIN_MAX_LENGTH, xs_rng);

    /* Nothing to delete or submit yet. */
    CHECK(!pin_pad_key_enabled(&p, PIN_PAD_KEY_DEL));
    CHECK(!pin_pad_key_enabled(&p, PIN_PAD_KEY_OK));
    CHECK(pin_pad_press(&p, PIN_PAD_KEY_DEL, out) == PIN_PAD_NONE);
    CHECK(pin_pad_press(&p, PIN_PAD_KEY_OK, out) == PIN_PAD_NONE);
    CHECK(pin_pad_press(&p, -1, out) == PIN_PAD_NONE);
    CHECK(pin_pad_press(&p, 99, out) == PIN_PAD_NONE);

    type(&p, "123");
    CHECK(p.len == 3 && strcmp(p.entry, "123") == 0);
    CHECK(!pin_pad_key_enabled(&p, PIN_PAD_KEY_OK));
    type(&p, "4");
    CHECK(pin_pad_key_enabled(&p, PIN_PAD_KEY_OK));
    CHECK(pin_pad_press(&p, PIN_PAD_KEY_DEL, out) == PIN_PAD_DELETE);
    CHECK(strcmp(p.entry, "123") == 0);
    type(&p, "98765");
    CHECK(p.len == 8);
    /* Full: digits do nothing. */
    for (int k = 0; k < 11; k++) {
        if (k == PIN_PAD_KEY_DEL) continue;
        CHECK(!pin_pad_key_enabled(&p, k));
        CHECK(pin_pad_press(&p, k, NULL) == PIN_PAD_NONE);
    }
    CHECK(strcmp(p.entry, "12398765") == 0);

    /* Labels: digits as themselves, the fixed keys by name. */
    CHECK(strcmp(pin_pad_key_label(&p, PIN_PAD_KEY_DEL), "DEL") == 0);
    CHECK(strcmp(pin_pad_key_label(&p, PIN_PAD_KEY_OK), "OK") == 0);
    CHECK(strcmp(pin_pad_key_label(&p, PIN_PAD_KEY_CANCEL), "CANCEL") == 0);
    CHECK(pin_pad_key_label(&p, 0)[0] == '0' + p.digit[0]);

    /* OK: copied out, everything wiped, layout too. */
    CHECK(pin_pad_press(&p, PIN_PAD_KEY_OK, out) == PIN_PAD_SUBMIT);
    CHECK(strcmp(out, "12398765") == 0);
    CHECK(all_zero(p.entry, sizeof p.entry) && p.len == 0);
    for (int k = 0; k < PIN_PAD_KEYS; k++) CHECK(p.digit[k] == PIN_PAD_NOT_DIGIT);
    CHECK(!pin_pad_key_enabled(&p, 0) && !pin_pad_key_enabled(&p, PIN_PAD_KEY_OK));

    /* Cancel: wiped, nothing out. */
    pin_pad_begin(&p, PIN_MIN_LENGTH, PIN_MAX_LENGTH, xs_rng);
    type(&p, "5555");
    strcpy(out, "junk");
    CHECK(pin_pad_press(&p, PIN_PAD_KEY_CANCEL, out) == PIN_PAD_CANCEL);
    CHECK(out[0] == '\0');
    CHECK(all_zero(p.entry, sizeof p.entry) && p.len == 0);
    for (int k = 0; k < PIN_PAD_KEYS; k++) CHECK(p.digit[k] == PIN_PAD_NOT_DIGIT);

    /* A new entry deals a new layout (almost surely). */
    PinPad a, b;
    pin_pad_begin(&a, 4, 8, xs_rng);
    pin_pad_begin(&b, 4, 8, xs_rng);
    CHECK(memcmp(a.digit, b.digit, sizeof a.digit) != 0);

    /* Lengths are clamped. */
    pin_pad_begin(&p, 0, 99, xs_rng);
    CHECK(p.min_len == 1 && p.max_len == PIN_PAD_MAX_LEN);
    pin_pad_begin(&p, 9, 3, xs_rng);
    CHECK(p.min_len == 3 && p.max_len == 3);
}

int main(void)
{
    test_uniform_is_exact();
    test_deterministic_with_fake_rng();
    test_shuffle_uniformity();
    test_geometry();
    test_entry();
    if (failures) {
        printf("test_pin_pad: %d failure(s)\n", failures);
        return 1;
    }
    printf("test_pin_pad: all passed\n");
    return 0;
}
