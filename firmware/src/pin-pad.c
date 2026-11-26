/*
 * The shuffled PIN pad: see pin-pad.h.
 */
#include "pin-pad.h"

#include <string.h>

#include "memzero.h"

/* Random bytes drawn 32 at a time, so one entry costs one or two RNG calls
 * (each a trip through the entropy gate on the board), not one per digit. */
typedef struct {
    PinPadRng rng;
    uint8_t buf[32];
    size_t chunk;   /* bytes per draw, 1..32 */
    size_t left;
} Pool;

static uint8_t pool_byte(Pool *p)
{
    if (p->left == 0) {
        p->rng(p->buf, p->chunk);
        p->left = p->chunk;
    }
    return p->buf[p->chunk - p->left--];
}

/* Uniform in [0, n): a byte below the largest multiple of n, then mod n.
 * Bytes at or above it are thrown away, which is what removes the bias a
 * plain `byte % n` has whenever n does not divide 256. */
static int pool_uniform(Pool *p, int n)
{
    const unsigned limit = 256u - (256u % (unsigned)n);
    for (;;) {
        const unsigned b = pool_byte(p);
        if (b < limit) return (int)(b % (unsigned)n);
    }
}

int pin_pad_uniform(PinPadRng rng, int n)
{
    if (n <= 1 || n > 256) return 0;
    Pool p = {.rng = rng, .chunk = 1, .left = 0};   /* one byte a draw: nothing wasted */
    const int v = pool_uniform(&p, n);
    memzero(&p, sizeof p);
    return v;
}

/* The digit keys, in grid order: every key but DEL and OK. */
static const uint8_t DIGIT_KEYS[PIN_PAD_DIGIT_KEYS] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 10};

static int clamp_len(int v)
{
    if (v < 1) return 1;
    if (v > PIN_PAD_MAX_LEN) return PIN_PAD_MAX_LEN;
    return v;
}

void pin_pad_begin(PinPad *p, int min_len, int max_len, PinPadRng rng)
{
    memzero(p, sizeof *p);
    p->max_len = (uint8_t)clamp_len(max_len);
    p->min_len = (uint8_t)clamp_len(min_len);
    if (p->min_len > p->max_len) p->min_len = p->max_len;

    /* Fisher-Yates over 0..9, then dealt into the digit keys. */
    uint8_t order[PIN_PAD_DIGIT_KEYS];
    for (int i = 0; i < PIN_PAD_DIGIT_KEYS; i++) order[i] = (uint8_t)i;
    Pool pool = {.rng = rng, .chunk = sizeof pool.buf, .left = 0};
    for (int i = PIN_PAD_DIGIT_KEYS - 1; i > 0; i--) {
        const int j = pool_uniform(&pool, i + 1);
        const uint8_t t = order[i];
        order[i] = order[j];
        order[j] = t;
    }
    memzero(&pool, sizeof pool);
    for (int k = 0; k < PIN_PAD_KEYS; k++) p->digit[k] = PIN_PAD_NOT_DIGIT;
    for (int i = 0; i < PIN_PAD_DIGIT_KEYS; i++) p->digit[DIGIT_KEYS[i]] = order[i];
    memzero(order, sizeof order);
}

bool pin_pad_key_rect(int key, PinPadRect *r)
{
    if (key < 0 || key >= PIN_PAD_KEYS) return false;
    if (key == PIN_PAD_KEY_CANCEL) {
        *r = (PinPadRect){PIN_PAD_LEFT_X, PIN_PAD_GRID_Y + 3 * (PIN_PAD_KEY_H + PIN_PAD_GAP),
                          PIN_PAD_LEFT_W, PIN_PAD_KEY_H};
        return true;
    }
    const int col = key % 3, row = key / 3;
    *r = (PinPadRect){PIN_PAD_GRID_X + col * (PIN_PAD_KEY_W + PIN_PAD_GAP),
                      PIN_PAD_GRID_Y + row * (PIN_PAD_KEY_H + PIN_PAD_GAP),
                      PIN_PAD_KEY_W, PIN_PAD_KEY_H};
    return true;
}

int pin_pad_hit(int x, int y)
{
    for (int k = 0; k < PIN_PAD_KEYS; k++) {
        PinPadRect r;
        pin_pad_key_rect(k, &r);
        if (x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h) return k;
    }
    return -1;
}

const char *pin_pad_key_label(const PinPad *p, int key)
{
    static const char *const DIGITS[10] = {"0", "1", "2", "3", "4", "5", "6", "7", "8", "9"};
    if (key == PIN_PAD_KEY_DEL) return "DEL";
    if (key == PIN_PAD_KEY_OK) return "OK";
    if (key == PIN_PAD_KEY_CANCEL) return "CANCEL";
    if (key < 0 || key >= PIN_PAD_KEYS || p->digit[key] > 9) return "";
    return DIGITS[p->digit[key]];
}

bool pin_pad_key_enabled(const PinPad *p, int key)
{
    if (key == PIN_PAD_KEY_CANCEL) return true;
    if (key == PIN_PAD_KEY_DEL) return p->len > 0;
    if (key == PIN_PAD_KEY_OK) return p->len > 0 && p->len >= p->min_len;
    if (key < 0 || key >= PIN_PAD_KEYS || p->digit[key] > 9) return false;
    return p->len < p->max_len;
}

void pin_pad_wipe(PinPad *p)
{
    memzero(p, sizeof *p);
    for (int k = 0; k < PIN_PAD_KEYS; k++) p->digit[k] = PIN_PAD_NOT_DIGIT;
}

PinPadAction pin_pad_press(PinPad *p, int key, char out[PIN_PAD_MAX_LEN + 1])
{
    if (out) out[0] = '\0';
    if (!pin_pad_key_enabled(p, key)) return PIN_PAD_NONE;
    switch (key) {
    case PIN_PAD_KEY_CANCEL:
        pin_pad_wipe(p);
        return PIN_PAD_CANCEL;
    case PIN_PAD_KEY_DEL:
        p->entry[--p->len] = '\0';
        return PIN_PAD_DELETE;
    case PIN_PAD_KEY_OK:
        if (!out) return PIN_PAD_NONE;
        memcpy(out, p->entry, (size_t)p->len + 1);
        pin_pad_wipe(p);
        return PIN_PAD_SUBMIT;
    default:
        p->entry[p->len++] = (char)('0' + p->digit[key]);
        p->entry[p->len] = '\0';
        return PIN_PAD_DIGIT;
    }
}
