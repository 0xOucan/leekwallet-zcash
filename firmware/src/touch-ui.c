/*
 * Touch input for the knob-driven UI: see touch-ui.h.
 */
#include "touch-ui.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

#include "oled.h"

void touch_ui_init(TouchUi *t, int width, int height)
{
    memset(t, 0, sizeof *t);
    t->panel.width = width;
    t->panel.height = height;
    t->pending_page = -1;
}

static int pitch(const TouchUi *t)
{
    const int p = t->panel.height / OLED_PAGES;
    return p > 0 ? p : 1;
}

int touch_ui_page_at(const TouchUi *t, int y)
{
    if (y < 0) return 0;
    const int page = y / pitch(t);
    return page >= OLED_PAGES ? OLED_PAGES - 1 : page;
}

static bool page_has_glyphs(const TouchScreen *s, int page)
{
    const uint8_t *g = s->glyphs + (size_t)page * OLED_WIDTH;
    for (int c = 0; c < OLED_WIDTH; c++) {
        if (g[c] && g[c] != ' ') return true;
    }
    return false;
}

int touch_ui_selected_page(const TouchScreen *s)
{
    if (!s->glyphs) return -1;
    for (int p = 0; p < OLED_PAGES; p++) {
        if (s->glyphs[p * OLED_WIDTH] == '>') return p;
    }
    return -1;
}

/* Row `page` as text. oled-core records a glyph where each character starts
 * and nothing for a space (oled_draw_char()), so the spaces come back from
 * the gaps: every 6 empty columns after a character's own 6 are a space.
 * Without this "X:LOCK  TURN  OK:SEL" read as "X:LOCKTURNOK:SEL". */
static int row_text(const TouchScreen *s, int page, char *out, int cap)
{
    int n = 0;
    const uint8_t *g = s->glyphs + (size_t)page * OLED_WIDTH;
    int next = 0;   /* the column a character right after the last one starts at */
    for (int c = 0; c < OLED_WIDTH && n < cap - 1; c++) {
        if (!g[c]) continue;
        for (int gap = c - next; gap >= 6 && n < cap - 1; gap -= 6) out[n++] = ' ';
        if (n < cap - 1) out[n++] = (char)g[c];
        next = c + 6;
    }
    out[n] = '\0';
    return n;
}

/* The word after `key` in `text` ("OK:" in "X:BACK  OK:SEL" -> "SEL"). */
static bool label_after(const char *text, const char *key, char out[TOUCH_UI_LABEL_MAX + 1])
{
    const char *p = strstr(text, key);
    if (out) out[0] = '\0';
    if (!p) return false;
    p += strlen(key);
    int n = 0;
    while (p[n] && p[n] != ' ' && n < TOUCH_UI_LABEL_MAX) {
        if (out) out[n] = (char)toupper((unsigned char)p[n]);
        n++;
    }
    if (out) out[n] = '\0';
    return n > 0;
}

bool touch_ui_footer(const TouchScreen *s, char left[TOUCH_UI_LABEL_MAX + 1],
                     char right[TOUCH_UI_LABEL_MAX + 1])
{
    if (left) left[0] = '\0';
    if (right) right[0] = '\0';
    if (!s->glyphs || s->qr_shown) return false;
    char text[OLED_CHARS_PER_LINE + 2];
    row_text(s, OLED_PAGES - 1, text, sizeof text);
    /* "X:" must start a word: "BOX:3" is not a Back key. */
    const char *x = strstr(text, "X:");
    const bool has_x = x && (x == text || x[-1] == ' ');
    char lbuf[TOUCH_UI_LABEL_MAX + 1], rbuf[TOUCH_UI_LABEL_MAX + 1];
    const bool l = has_x && label_after(x, "X:", lbuf);
    const bool r = label_after(text, "OK:", rbuf);
    if (!l && !r) return false;
    /* Leave out what a touch makes redundant (see touch-ui.h). */
    const bool show_l = l && !(s->lock_key && strcmp(lbuf, "LOCK") == 0);
    const bool show_r = r && !(touch_ui_selected_page(s) >= 0 && !touch_ui_protected(s));
    if (left && show_l) strcpy(left, lbuf);
    if (right && show_r) strcpy(right, rbuf);
    return true;
}

bool touch_ui_has_footer(const TouchScreen *s)
{
    return touch_ui_footer(s, NULL, NULL);
}

bool touch_ui_protected(const TouchScreen *s)
{
    if (!s->glyphs) return true;   /* unknown screen: be careful */
    char title[OLED_CHARS_PER_LINE + 1];
    int n = 0;
    for (int c = 0; c < OLED_WIDTH && n < OLED_CHARS_PER_LINE; c++) {
        const uint8_t ch = s->glyphs[c];
        if (ch) title[n++] = (char)toupper(ch);
    }
    title[n] = '\0';
    /* Titles that ask for a decision that moves money, shows or shares a
     * secret, or destroys something. Matched as substrings, upper case. */
    static const char *const words[] = {
        "SIGN", "SEND", "APPROV", "CONFIRM", "WIPE", "ERASE", "DELETE",
        "RESET", "REVEAL", "SHARE", "PAIR", "WORDS", "BACKUP",
    };
    for (size_t i = 0; i < sizeof words / sizeof words[0]; i++) {
        if (strstr(title, words[i])) return true;
    }
    return false;
}

static void push(TouchEvents *out, button_id_t id)
{
    if (out && out->n < TOUCH_UI_MAX_EVENTS) out->ev[out->n++] = id;
}

static void tap(TouchUi *t, const TouchScreen *s, int x, int y, TouchEvents *out)
{
    const int w = t->panel.width;
    if (s->qr_shown) {
        /* The code fills the panel: its outer quarters are Back and OK. */
        if (x < w / 4) push(out, BUTTON_CANCEL);
        else if (x >= w - w / 4) push(out, BUTTON_ACCEPT);
        return;
    }
    const int page = touch_ui_page_at(t, y);
    char left[TOUCH_UI_LABEL_MAX + 1], right[TOUCH_UI_LABEL_MAX + 1];
    if (page == OLED_PAGES - 1 && touch_ui_footer(s, left, right)) {
        if (x < w / 2) {
            if (left[0]) push(out, BUTTON_CANCEL);
        } else if (right[0]) {
            push(out, BUTTON_ACCEPT);
        }
        return;
    }
    const int sel = touch_ui_selected_page(s);
    if (sel < 0 || page == 0 || !page_has_glyphs(s, page)) return;

    const bool guarded = touch_ui_protected(s);
    if (page == sel) {
        if (!guarded) push(out, BUTTON_ACCEPT);
        return;
    }
    const button_id_t step = page > sel ? BUTTON_DOWN : BUTTON_UP;
    for (int i = 0; i < abs(page - sel); i++) push(out, step);
    if (!guarded) t->pending_page = page;
}

static void swipe(TouchUi *t, int dx, int dy, TouchEvents *out)
{
    if (abs(dx) > abs(dy)) {
        if (dx > 0) push(out, BUTTON_CANCEL);   /* right: back */
        return;                                 /* left: nothing, never OK */
    }
    /* Finger up moves the list up, so the selection moves down. */
    int steps = abs(dy) / pitch(t);
    if (steps < 1) steps = 1;
    if (steps > OLED_PAGES) steps = OLED_PAGES;
    for (int i = 0; i < steps; i++) push(out, dy < 0 ? BUTTON_DOWN : BUTTON_UP);
}

void touch_ui_sample(TouchUi *t, const TouchScreen *s, bool pressed, int x, int y,
                     int64_t now_us, TouchEvents *out)
{
    if (pressed) {
        if (!t->down) {
            t->down = true;
            t->x0 = t->x = x;
            t->y0 = t->y = y;
            t->t0 = now_us;
            t->pending_page = -1;   /* a new touch overrides an old tap */
        } else {
            t->x = x;
            t->y = y;
        }
        return;
    }
    if (!t->down) return;
    t->down = false;

    const int dx = t->x - t->x0, dy = t->y - t->y0;
    const int64_t held = now_us - t->t0;
    if (abs(dx) < TOUCH_UI_TAP_SLOP && abs(dy) < TOUCH_UI_TAP_SLOP) {
        if (held <= TOUCH_UI_TAP_MAX_US) {
            tap(t, s, t->x0, t->y0, out);
            if (t->pending_page >= 0) t->pending_until = now_us + TOUCH_UI_PENDING_US;
        }
        return;   /* a long still press does nothing */
    }
    if (abs(dx) >= TOUCH_UI_SWIPE_MIN || abs(dy) >= TOUCH_UI_SWIPE_MIN) swipe(t, dx, dy, out);
}

void touch_ui_on_frame(TouchUi *t, const TouchScreen *s, int64_t now_us, TouchEvents *out)
{
    if (t->pending_page < 0) return;
    if (now_us > t->pending_until || touch_ui_protected(s) || s->qr_shown) {
        t->pending_page = -1;
        return;
    }
    if (touch_ui_selected_page(s) == t->pending_page) {
        t->pending_page = -1;
        push(out, BUTTON_ACCEPT);
    }
}
