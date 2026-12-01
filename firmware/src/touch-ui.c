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
    bool r = label_after(text, "OK:", rbuf);
    if (!r) {
        /* A bare "OK" word ("X:BACK TURN:more   OK"): the knob's press, with
           nothing more to say. Still the right button. */
        for (const char *o = strstr(text, "OK"); o; o = strstr(o + 1, "OK")) {
            if ((o == text || o[-1] == ' ') && (o[2] == '\0' || o[2] == ' ')) {
                strcpy(rbuf, "OK");
                r = true;
                break;
            }
        }
    }
    if (!l && !r) return false;
    /* Leave out what a touch makes redundant (see touch-ui.h). */
    const bool show_l = l && !(s->lock_icon && strcmp(lbuf, "LOCK") == 0) &&
                        strcmp(lbuf, "BACK") != 0;   /* the title row's "<" */
    const bool show_r = r && !(touch_ui_selected_page(s) >= 0 && !touch_ui_protected(s));
    if (left && show_l) strcpy(left, lbuf);
    if (right && show_r) strcpy(right, rbuf);
    return true;
}

bool touch_ui_has_footer(const TouchScreen *s)
{
    return touch_ui_footer(s, NULL, NULL);
}

bool touch_ui_stepper(const TouchScreen *s)
{
    if (!s->glyphs || s->qr_shown || touch_ui_selected_page(s) >= 0) return false;
    if (!touch_ui_footer(s, NULL, NULL)) return false;
    char text[OLED_CHARS_PER_LINE + 2];
    row_text(s, OLED_PAGES - 1, text, sizeof text);
    for (const char *p = strstr(text, "TURN"); p; p = strstr(p + 1, "TURN")) {
        if (p == text || p[-1] == ' ') return true;
    }
    return false;
}

int touch_ui_footer_zone(const TouchScreen *s, int width, int x)
{
    if (touch_ui_stepper(s)) {
        if (x < width / 3) return TOUCH_ZONE_LEFT;
        if (x < width / 2) return TOUCH_ZONE_UP;
        if (x < width * 2 / 3) return TOUCH_ZONE_DOWN;
        return TOUCH_ZONE_RIGHT;
    }
    return x < width / 2 ? TOUCH_ZONE_LEFT : TOUCH_ZONE_RIGHT;
}

bool touch_ui_back_arrow(const TouchScreen *s)
{
    if (!s->glyphs || s->qr_shown) return false;
    char text[OLED_CHARS_PER_LINE + 2];
    row_text(s, OLED_PAGES - 1, text, sizeof text);
    const char *x = strstr(text, "X:BACK");
    return x && (x == text || x[-1] == ' ') && (x[6] == '\0' || x[6] == ' ');
}

bool touch_ui_lock_icon(const TouchScreen *s)
{
    if (!s->lock_icon || !s->glyphs || s->qr_shown) return false;
    char text[OLED_CHARS_PER_LINE + 2];
    row_text(s, OLED_PAGES - 1, text, sizeof text);
    const char *x = strstr(text, "X:LOCK");
    return x && (x == text || x[-1] == ' ') && (x[6] == '\0' || x[6] == ' ');
}

bool touch_ui_hold_button(const TouchScreen *s)
{
    char right[TOUCH_UI_LABEL_MAX + 1];
    return touch_ui_footer(s, NULL, right) && right[0] && touch_ui_protected(s);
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

int touch_ui_qr_bar(int width, int height)
{
    const int bar = (width - height) / 2;
    return bar >= width / 8 ? bar : width / 4;
}

int touch_ui_qr_strip(int width, int height) { return height > width ? height - width : 0; }

button_id_t touch_ui_qr_key(const TouchScreen *s, int width, int height, int x, int y)
{
    const int strip = touch_ui_qr_strip(width, height);
    if (strip) {
        /* Under the code, in slots across: BACK, then the steps, then OK. */
        if (y < height - strip || x < 0 || x >= width) return BUTTON_NONE;
        const int n = s->qr.steps ? 4 : 2, slot = x * n / width;
        if (slot == 0) return s->qr.back ? BUTTON_CANCEL : BUTTON_NONE;
        if (slot == n - 1) return s->qr.ok ? BUTTON_ACCEPT : BUTTON_NONE;
        return slot == 1 ? BUTTON_UP : BUTTON_DOWN;
    }
    const int bar = touch_ui_qr_bar(width, height);
    if (x < bar) return s->qr.back ? BUTTON_CANCEL : BUTTON_NONE;
    if (x < width - bar) return BUTTON_NONE;   /* the code itself */
    if (s->qr.steps) {
        if (y < height / 3) return BUTTON_UP;
        if (y >= height - height / 3) return BUTTON_DOWN;
    }
    return s->qr.ok ? BUTTON_ACCEPT : BUTTON_NONE;
}

static void tap(TouchUi *t, const TouchScreen *s, int x, int y, TouchEvents *out)
{
    const int w = t->panel.width;
    if (s->qr_shown) {
        /* The code fills the panel: the buttons are in the strips beside it. */
        const button_id_t k = touch_ui_qr_key(s, w, t->panel.height, x, y);
        if (k != BUTTON_NONE) push(out, k);
        return;
    }
    if (x >= w - TOUCH_UI_LOCK_W && y < TOUCH_UI_LOCK_H && touch_ui_lock_icon(s)) {
        return;   /* the padlock is held, never tapped */
    }
    if (x < TOUCH_UI_BACK_W && y < TOUCH_UI_LOCK_H && touch_ui_back_arrow(s)) {
        push(out, BUTTON_CANCEL);
        return;
    }
    const int page = touch_ui_page_at(t, y);
    char left[TOUCH_UI_LABEL_MAX + 1], right[TOUCH_UI_LABEL_MAX + 1];
    if (page == OLED_PAGES - 1 && touch_ui_footer(s, left, right)) {
        switch (touch_ui_footer_zone(s, w, x)) {
        case TOUCH_ZONE_LEFT:
            if (left[0]) push(out, BUTTON_CANCEL);
            break;
        case TOUCH_ZONE_UP:
            push(out, BUTTON_UP);     /* the knob turned back */
            break;
        case TOUCH_ZONE_DOWN:
            push(out, BUTTON_DOWN);   /* the knob turned on */
            break;
        default:
            if (right[0] && !touch_ui_protected(s)) {
                push(out, BUTTON_ACCEPT);   /* a protected OK is held instead */
            }
            break;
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
        return;   /* sideways: nothing; back and OK are buttons (touch-ui.h) */
    }
    /* Finger up moves the list up, so the selection moves down. */
    int steps = abs(dy) / pitch(t);
    if (steps < 1) steps = 1;
    if (steps > OLED_PAGES) steps = OLED_PAGES;
    for (int i = 0; i < steps; i++) push(out, dy < 0 ? BUTTON_DOWN : BUTTON_UP);
}

/* Is (x, y) on what the hold is on? A finger that leaves it cancels. */
static bool on_hold_button(const TouchUi *t, int x, int y)
{
    return touch_ui_page_at(t, y) == OLED_PAGES - 1 && y < t->panel.height + TOUCH_UI_TAP_SLOP &&
           x >= t->hold_x0 && x < t->panel.width + TOUCH_UI_TAP_SLOP;
}

static bool on_lock_icon(const TouchUi *t, int x, int y)
{
    return x >= t->panel.width - TOUCH_UI_LOCK_W && x < t->panel.width + TOUCH_UI_TAP_SLOP &&
           y >= -TOUCH_UI_TAP_SLOP && y < TOUCH_UI_LOCK_H;
}

static bool on_target(const TouchUi *t, int x, int y)
{
    return t->hold_target == TOUCH_HOLD_LOCK ? on_lock_icon(t, x, y) : on_hold_button(t, x, y);
}

static int64_t hold_us(const TouchUi *t)
{
    return t->hold_target == TOUCH_HOLD_LOCK ? LOCK_HOLD_US : TOUCH_UI_HOLD_US;
}

void touch_ui_screen_changed(TouchUi *t, int64_t now_us)
{
    t->have_screen = true;
    t->screen_at = now_us;
    t->pending_page = -1;
    if (t->down && t->hold_live && t->hold_target == TOUCH_HOLD_LOCK && !t->lock_handed_off) {
        /* The lock screen this gesture opened: the hold goes on under it. */
        t->lock_handed_off = true;
        return;
    }
    t->hold_live = false;
    if (t->down) t->ignore = true;
}

bool touch_ui_ignoring(const TouchUi *t)
{
    return t->down && t->ignore;
}

bool touch_ui_cancel_held(const TouchUi *t)
{
    return t->down && t->hold && t->hold_live && t->hold_target == TOUCH_HOLD_LOCK;
}

int touch_ui_hold_progress(const TouchUi *t, int64_t now_us)
{
    if (!t->down || !t->hold) return -1;
    if (t->hold_fired) return 1000;
    if (!t->hold_live) return -1;
    const int64_t held = now_us - t->hold_t0;
    if (held <= 0) return 0;
    if (held >= hold_us(t)) return 1000;
    return (int)(held * 1000 / hold_us(t));
}

TouchHoldTarget touch_ui_hold_target(const TouchUi *t, int64_t now_us)
{
    return touch_ui_hold_progress(t, now_us) < 0 ? TOUCH_HOLD_NONE : (TouchHoldTarget)t->hold_target;
}

bool touch_ui_holding(const TouchUi *t)
{
    return t->down && t->hold && t->hold_live;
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
            t->hold = t->hold_live = t->hold_fired = false;
            t->hold_target = TOUCH_HOLD_NONE;
            /* Too soon after a screen change: meant for the last one. */
            t->ignore = t->have_screen && now_us - t->screen_at < TOUCH_UI_SETTLE_US;
            /* The OK button's left edge: narrower beside the step arrows. */
            t->hold_x0 = touch_ui_stepper(s) ? t->panel.width * 2 / 3 : t->panel.width / 2;
            if (!t->ignore && !s->qr_shown) {
                if (on_lock_icon(t, x, y) && y >= 0 && x < t->panel.width && touch_ui_lock_icon(s)) {
                    t->hold_target = TOUCH_HOLD_LOCK;
                } else if (on_hold_button(t, x, y) && touch_ui_hold_button(s)) {
                    t->hold_target = TOUCH_HOLD_OK;
                }
            }
            t->lock_handed_off = false;
            if (t->hold_target != TOUCH_HOLD_NONE) {
                t->hold = t->hold_live = true;
                t->hold_t0 = now_us;
            }
            /* The padlock is the knob's X held down: CANCEL now opens the
             * lock screen, which then watches touch_ui_cancel_held(). */
            if (t->hold_target == TOUCH_HOLD_LOCK) push(out, BUTTON_CANCEL);
        } else {
            t->x = x;
            t->y = y;
        }
        if (t->ignore || !t->hold_live) return;
        if (!on_target(t, x, y)) {
            t->hold_live = false;   /* slid off: cancelled, nothing fires */
            return;
        }
        /* The lock is timed by ui.c's lock screen, as for the knob; here
         * the hold only stays live (and reports its progress). */
        if (t->hold_target == TOUCH_HOLD_OK && now_us - t->hold_t0 >= hold_us(t)) {
            t->hold_live = false;
            t->hold_fired = true;
            push(out, BUTTON_ACCEPT);
        }
        return;
    }
    if (!t->down) return;
    t->down = false;
    if (t->ignore || t->hold) {
        /* An ignored touch, or a hold (fired or not): the lift does nothing. */
        t->ignore = false;
        t->hold = t->hold_live = false;
        return;
    }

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
