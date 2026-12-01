/* Touch-to-knob translator (src/touch-ui.c). */
#include <stdio.h>
#include <string.h>

#include "touch-ui.h"
#include "oled.h"

static int failures = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); failures++; } } while (0)

static uint8_t glyphs[OLED_PAGES][OLED_WIDTH];

/* Write text on a row the way oled-core records it: one char per 6 columns,
 * and nothing at all for a space (oled_draw_char() records no glyph). */
static void row(int page, const char *text)
{
    memset(glyphs[page], 0, OLED_WIDTH);
    for (int i = 0; text[i] && i * 6 < OLED_WIDTH; i++) {
        if (text[i] != ' ') glyphs[page][i * 6] = (uint8_t)text[i];
    }
}

static void clear(void) { memset(glyphs, 0, sizeof glyphs); }

static TouchScreen screen(void) { TouchScreen s = {.glyphs = &glyphs[0][0]}; return s; }

/* 480x320: eight rows of 40 px. Row r's centre is y = 40r + 20. */
#define Y(r) (40 * (r) + 20)

static TouchEvents tap_at(TouchUi *t, const TouchScreen *s, int x, int y, int64_t *now)
{
    TouchEvents e = {.n = 0};
    touch_ui_sample(t, s, true, x, y, *now, &e);
    *now += 80000;
    touch_ui_sample(t, s, true, x + 2, y + 1, *now, &e);
    *now += 40000;
    touch_ui_sample(t, s, false, 0, 0, *now, &e);
    return e;
}

static TouchEvents drag(TouchUi *t, const TouchScreen *s, int x0, int y0, int x1, int y1, int64_t *now)
{
    TouchEvents e = {.n = 0};
    touch_ui_sample(t, s, true, x0, y0, *now, &e);
    *now += 50000;
    touch_ui_sample(t, s, true, (x0 + x1) / 2, (y0 + y1) / 2, *now, &e);
    *now += 50000;
    touch_ui_sample(t, s, true, x1, y1, *now, &e);
    *now += 20000;
    touch_ui_sample(t, s, false, 0, 0, *now, &e);
    return e;
}

/* Press at (x, y) and keep still for `us`, sampling every 10 ms, then lift.
 * Returns everything that came out, and checks ACCEPT came before the lift. */
static TouchEvents hold_at(TouchUi *t, const TouchScreen *s, int x, int y, int64_t us, int64_t *now)
{
    TouchEvents e = {.n = 0};
    const int64_t end = *now + us;
    for (; *now < end; *now += 10000) touch_ui_sample(t, s, true, x, y, *now, &e);
    const int before_lift = e.n;
    touch_ui_sample(t, s, false, 0, 0, *now, &e);
    CHECK(e.n == before_lift);   /* the lift itself never adds anything */
    *now += 10000;
    return e;
}

static void menu(int selected)
{
    clear();
    row(0, "Main menu");
    const char *items[] = {"Receive", "View key", "Settings", "Check address", "About"};
    for (int i = 0; i < 5; i++) {
        char buf[22];
        snprintf(buf, sizeof buf, "%c %s", i + 2 == selected ? '>' : ' ', items[i]);
        row(2 + i, buf);
    }
    row(7, "X:BACK  TURN  OK:SEL");
}

static void test_geometry(void)
{
    TouchUi t;
    touch_ui_init(&t, 480, 320);
    CHECK(touch_ui_page_at(&t, 0) == 0);
    CHECK(touch_ui_page_at(&t, 39) == 0);
    CHECK(touch_ui_page_at(&t, 40) == 1);
    CHECK(touch_ui_page_at(&t, 319) == 7);
    CHECK(touch_ui_page_at(&t, 900) == 7);
    CHECK(touch_ui_page_at(&t, -5) == 0);
}

static void test_tap_row_selects_then_opens(void)
{
    TouchUi t;
    touch_ui_init(&t, 480, 320);
    int64_t now = 1000000;
    menu(2);
    TouchScreen s = screen();
    CHECK(touch_ui_selected_page(&s) == 2);
    CHECK(!touch_ui_protected(&s));

    TouchEvents e = tap_at(&t, &s, 200, Y(5), &now);
    CHECK(e.n == 3);
    for (int i = 0; i < e.n; i++) CHECK(e.ev[i] == BUTTON_DOWN);

    /* The UI moves the selection; the next frame shows row 5 selected. */
    menu(5);
    s = screen();
    TouchEvents f = {.n = 0};
    touch_ui_on_frame(&t, &s, now + 50000, &f);
    CHECK(f.n == 1 && f.ev[0] == BUTTON_ACCEPT);

    /* Only once. */
    f.n = 0;
    touch_ui_on_frame(&t, &s, now + 60000, &f);
    CHECK(f.n == 0);
}

static void test_tap_upwards_and_selected_row(void)
{
    TouchUi t;
    touch_ui_init(&t, 480, 320);
    int64_t now = 1000000;
    menu(6);
    TouchScreen s = screen();
    TouchEvents e = tap_at(&t, &s, 100, Y(3), &now);
    CHECK(e.n == 3);
    for (int i = 0; i < e.n; i++) CHECK(e.ev[i] == BUTTON_UP);

    /* Tapping the selected row opens it at once. */
    menu(4);
    s = screen();
    e = tap_at(&t, &s, 100, Y(4), &now);
    CHECK(e.n == 1 && e.ev[0] == BUTTON_ACCEPT);
}

static void test_pending_tap_dropped(void)
{
    TouchUi t;
    touch_ui_init(&t, 480, 320);
    int64_t now = 1000000;
    menu(2);
    TouchScreen s = screen();
    TouchEvents e = tap_at(&t, &s, 100, Y(4), &now);
    CHECK(e.n == 2);

    /* The selection did not land (a list that scrolls instead): no ACCEPT,
       however long we wait, and a late frame that happens to match is past
       the deadline. */
    TouchEvents f = {.n = 0};
    touch_ui_on_frame(&t, &s, now + 10000, &f);
    CHECK(f.n == 0);
    menu(4);
    s = screen();
    touch_ui_on_frame(&t, &s, now + TOUCH_UI_PENDING_US + 1, &f);
    CHECK(f.n == 0);
}

static void test_footer_buttons(void)
{
    TouchUi t;
    touch_ui_init(&t, 480, 320);
    int64_t now = 1000000;
    menu(3);
    TouchScreen s = screen();
    CHECK(touch_ui_has_footer(&s));
    /* BACK is the title row's "<", not a footer button. */
    CHECK(touch_ui_back_arrow(&s));
    TouchEvents e = tap_at(&t, &s, 60, Y(7), &now);
    CHECK(e.n == 0);
    e = tap_at(&t, &s, 30, 20, &now);
    CHECK(e.n == 1 && e.ev[0] == BUTTON_CANCEL);
    /* A menu has no OK button: its rows are tapped. */
    e = tap_at(&t, &s, 420, Y(7), &now);
    CHECK(e.n == 0);

    /* A screen with no list keeps OK: it is the only way to accept. */
    clear();
    row(0, "Auto lock");
    row(3, "5 min");
    row(7, "X:BACK  TURN  OK:SAVE");
    s = screen();
    e = tap_at(&t, &s, 420, Y(7), &now);
    CHECK(e.n == 1 && e.ev[0] == BUTTON_ACCEPT);
}

static void test_footer_labels(void)
{
    TouchUi t;
    touch_ui_init(&t, 480, 320);
    int64_t now = 1000000;
    char l[TOUCH_UI_LABEL_MAX + 1], r[TOUCH_UI_LABEL_MAX + 1];

    menu(3);
    TouchScreen s = screen();
    CHECK(touch_ui_footer(&s, l, r));
    CHECK(l[0] == 0 && r[0] == 0);   /* a list: no OK, BACK is the "<" */

    row(7, "X:LOCK  TURN  OK:SEL");
    s = screen();
    CHECK(touch_ui_footer(&s, l, r));
    CHECK(strcmp(l, "LOCK") == 0 && r[0] == 0);

    /* With a lock key the main menu's row is empty, but still a hint row. */
    s.lock_icon = true;
    CHECK(touch_ui_footer(&s, l, r));
    CHECK(l[0] == 0 && r[0] == 0);
    TouchEvents e = tap_at(&t, &s, 60, Y(7), &now);
    CHECK(e.n == 0);
    e = tap_at(&t, &s, 420, Y(7), &now);
    CHECK(e.n == 0);

    clear();
    row(7, "X:UNDO  TURN OK:SAVE");
    s = screen();
    CHECK(touch_ui_footer(&s, l, r));
    CHECK(strcmp(l, "UNDO") == 0 && strcmp(r, "SAVE") == 0);

    /* Back only: no buttons at all; the "<" goes back. */
    row(7, "X:BACK");
    s = screen();
    CHECK(touch_ui_footer(&s, l, r));
    CHECK(l[0] == 0 && r[0] == 0);
    e = tap_at(&t, &s, 420, Y(7), &now);
    CHECK(e.n == 0);
    e = tap_at(&t, &s, 60, Y(7), &now);
    CHECK(e.n == 0);
    e = tap_at(&t, &s, 30, 20, &now);
    CHECK(e.n == 1 && e.ev[0] == BUTTON_CANCEL);
    /* Only BACK moves up there: a decision's left key stays a button. */
    row(7, "X:REJECT      OK:SIGN");
    s = screen();
    CHECK(!touch_ui_back_arrow(&s));
    CHECK(touch_ui_footer(&s, l, r) && strcmp(l, "REJECT") == 0);
    e = tap_at(&t, &s, 30, 20, &now);
    CHECK(e.n == 0);
    row(7, "X:BACKUP");
    s = screen();
    CHECK(!touch_ui_back_arrow(&s));

    /* Not a hint line: an item on the last row is a row like any other. */
    menu(3);
    row(7, "  Restore BOX:3");
    s = screen();
    CHECK(!touch_ui_footer(&s, l, r));
    e = tap_at(&t, &s, 60, Y(7), &now);
    CHECK(e.n == 4);   /* selection 3 -> 7 */
}

/* Screens that are turned, not tapped: the footer's step arrows. */
static void test_stepper(void)
{
    TouchUi t;
    touch_ui_init(&t, 480, 320);
    int64_t now = 1000000;
    char l[TOUCH_UI_LABEL_MAX + 1], r[TOUCH_UI_LABEL_MAX + 1];

    /* The dice: a value, no list. Left BACK went to the "<". */
    clear();
    row(0, "Dice");
    row(3, "Face: 4");
    row(7, "X:BACK  TURN OK:ROLL");
    TouchScreen s = screen();
    CHECK(touch_ui_stepper(&s));
    CHECK(touch_ui_footer_zone(&s, 480, 100) == TOUCH_ZONE_LEFT);
    CHECK(touch_ui_footer_zone(&s, 480, 200) == TOUCH_ZONE_UP);
    CHECK(touch_ui_footer_zone(&s, 480, 280) == TOUCH_ZONE_DOWN);
    CHECK(touch_ui_footer_zone(&s, 480, 400) == TOUCH_ZONE_RIGHT);
    TouchEvents e = tap_at(&t, &s, 200, Y(7), &now);
    CHECK(e.n == 1 && e.ev[0] == BUTTON_UP);
    e = tap_at(&t, &s, 280, Y(7), &now);
    CHECK(e.n == 1 && e.ev[0] == BUTTON_DOWN);
    e = tap_at(&t, &s, 400, Y(7), &now);
    CHECK(e.n == 1 && e.ev[0] == BUTTON_ACCEPT);
    e = tap_at(&t, &s, 100, Y(7), &now);
    CHECK(e.n == 0);   /* no left button: BACK is the arrow */

    /* "TURN:MIX" counts too; a list with TURN does not (rows are tapped). */
    row(7, "X:BACK TURN:MIX OK:GO");
    s = screen();
    CHECK(touch_ui_stepper(&s));
    menu(3);
    s = screen();
    CHECK(!touch_ui_stepper(&s));
    CHECK(touch_ui_footer_zone(&s, 480, 280) == TOUCH_ZONE_RIGHT);
    /* No TURN, no arrows. */
    clear();
    row(7, "X:NO          OK:YES");
    s = screen();
    CHECK(!touch_ui_stepper(&s));

    /* A protected review with pages: the arrows tap, and only the narrow
       right button is held. */
    clear();
    row(0, "Sign this send?");
    row(3, "To utest1...");
    row(7, "X:REJECT TURN OK:NEXT");
    s = screen();
    CHECK(touch_ui_stepper(&s) && touch_ui_hold_button(&s));
    e = tap_at(&t, &s, 280, Y(7), &now);
    CHECK(e.n == 1 && e.ev[0] == BUTTON_DOWN);
    e = hold_at(&t, &s, 280, Y(7), TOUCH_UI_HOLD_US + 100000, &now);
    CHECK(e.n == 0);   /* the down arrow is not the OK button */
    e = hold_at(&t, &s, 420, Y(7), TOUCH_UI_HOLD_US + 100000, &now);
    CHECK(e.n == 1 && e.ev[0] == BUTTON_ACCEPT);
    e = tap_at(&t, &s, 60, Y(7), &now);
    CHECK(e.n == 1 && e.ev[0] == BUTTON_CANCEL);   /* REJECT */

    /* A bare "OK" word is the right button (the Temp Seed warning). */
    clear();
    row(0, "Temporary seed");
    row(7, "X:BACK TURN:more   OK");
    s = screen();
    CHECK(touch_ui_footer(&s, l, r) && strcmp(r, "OK") == 0 && l[0] == 0);
    e = tap_at(&t, &s, 420, Y(7), &now);
    CHECK(e.n == 1 && e.ev[0] == BUTTON_ACCEPT);
    row(7, "                   OK");
    s = screen();
    CHECK(touch_ui_footer(&s, l, r) && strcmp(r, "OK") == 0);
    row(7, "X:RETRY            OK");
    s = screen();
    CHECK(touch_ui_footer(&s, l, r) && strcmp(l, "RETRY") == 0 && strcmp(r, "OK") == 0);
    /* "OK" inside a word is not one. */
    row(7, "X:BACK  BOOKS");
    s = screen();
    CHECK(touch_ui_footer(&s, l, r) && r[0] == 0);
}

#include "board.h"
#if LEEK_HAS_TOUCH
#include "hints.h"

/* Every hint the touch firmware can put on row 7 (hints.h), on a screen
 * with no list: each key it names must be on the glass. X: is a left button
 * or the "<", OK a right button, TURN the step arrows. Prose rows are not
 * footers and are skipped. */
static void check_hint(const char *name, const char *hint)
{
    static const char *const prose[] = {"HINT_CREATE_LENGTH", "HINT_ENTROPY_ITEM",
                                        "HINT_ENTROPY_EVENTS", "HINT_PRESS_ANY",
                                        "HINT_KEEP_HOLDING"};
    for (size_t i = 0; i < sizeof prose / sizeof prose[0]; i++)
        if (strcmp(name, prose[i]) == 0) {
            CHECK(strstr(hint, "knob") == NULL && strstr(hint, "Turn") == NULL &&
                  strstr(hint, "Push") == NULL);
            return;
        }
    clear();
    row(0, "Screen");
    row(3, "value");
    row(7, hint);
    TouchScreen s = screen();
    s.lock_icon = true;
    char l[TOUCH_UI_LABEL_MAX + 1], r[TOUCH_UI_LABEL_MAX + 1];
    const bool f = touch_ui_footer(&s, l, r);
    const bool back = touch_ui_back_arrow(&s);
    const bool step = touch_ui_stepper(&s);
    const bool wants_x = strstr(hint, "X:") != NULL;
    const bool wants_ok = strstr(hint, "OK") != NULL;
    const bool wants_turn = strstr(hint, "TURN") != NULL;
    const bool ok = f && (!wants_x || l[0] || back || strstr(hint, "X:LOCK")) &&
                    (!wants_ok || r[0]) && (!wants_turn || step);
    if (!ok) printf("  %s \"%s\": left \"%s\" right \"%s\" back %d step %d\n", name, hint, l,
                    r, back, step);
    CHECK(ok);
}

static void test_every_touch_hint(void)
{
#define CHECK_HINT(h) check_hint(#h, h);
    HINT_FOR_EACH(CHECK_HINT)
#undef CHECK_HINT
}
#endif

static void test_protected_screen(void)
{
    TouchUi t;
    touch_ui_init(&t, 480, 320);
    int64_t now = 1000000;
    clear();
    row(0, "Sign this send?");
    row(3, "> Approve");
    row(4, "  Reject");
    row(7, "X:REJECT      OK:SEL");
    TouchScreen s = screen();
    CHECK(touch_ui_protected(&s));

    /* A tap on the selected Approve row does nothing. */
    TouchEvents e = tap_at(&t, &s, 200, Y(3), &now);
    CHECK(e.n == 0);
    /* A tap on Reject moves the selection, and never opens it by itself. */
    e = tap_at(&t, &s, 200, Y(4), &now);
    CHECK(e.n == 1 && e.ev[0] == BUTTON_DOWN);
    row(3, "  Approve");
    row(4, "> Reject");
    s = screen();
    TouchEvents f = {.n = 0};
    touch_ui_on_frame(&t, &s, now + 1000, &f);
    CHECK(f.n == 0);
    /* The OK button is the only approval, and a tap on it is not one. */
    CHECK(touch_ui_hold_button(&s));
    e = tap_at(&t, &s, 400, Y(7), &now);
    CHECK(e.n == 0);
    /* Held: ACCEPT once, when full, with the finger still down. */
    e = hold_at(&t, &s, 400, Y(7), TOUCH_UI_HOLD_US + 100000, &now);
    CHECK(e.n == 1 && e.ev[0] == BUTTON_ACCEPT);
    /* Reject on the left is a plain tap. */
    e = tap_at(&t, &s, 60, Y(7), &now);
    CHECK(e.n == 1 && e.ev[0] == BUTTON_CANCEL);

    /* Other titles that guard. */
    const char *titles[] = {"Wipe device?", "Share view key?", "Erase SE copy", "Your 24 words",
                            "Confirm PIN", "Pair this host?"};
    for (size_t i = 0; i < sizeof titles / sizeof titles[0]; i++) {
        clear();
        row(0, titles[i]);
        s = screen();
        CHECK(touch_ui_protected(&s));
    }
    TouchScreen none = {.glyphs = NULL};
    CHECK(touch_ui_protected(&none));
}

static void test_swipes(void)
{
    TouchUi t;
    touch_ui_init(&t, 480, 320);
    int64_t now = 1000000;
    menu(3);
    TouchScreen s = screen();

    TouchEvents e = drag(&t, &s, 240, 250, 240, 130, &now);   /* finger up 120 px */
    CHECK(e.n == 3);
    for (int i = 0; i < e.n; i++) CHECK(e.ev[i] == BUTTON_DOWN);

    e = drag(&t, &s, 240, 100, 240, 150, &now);               /* down 50 px */
    CHECK(e.n == 1 && e.ev[0] == BUTTON_UP);

    e = drag(&t, &s, 100, 160, 300, 170, &now);               /* right: not back */
    CHECK(e.n == 0);

    e = drag(&t, &s, 300, 160, 100, 170, &now);               /* left: never OK */
    CHECK(e.n == 0);

    e = drag(&t, &s, 240, 300, 240, -2000, &now);             /* capped */
    CHECK(e.n == OLED_PAGES);
}

static void test_noise(void)
{
    TouchUi t;
    touch_ui_init(&t, 480, 320);
    int64_t now = 1000000;
    menu(3);
    TouchScreen s = screen();

    /* A long still press does nothing. */
    TouchEvents e = {.n = 0};
    touch_ui_sample(&t, &s, true, 200, Y(3), now, &e);
    now += TOUCH_UI_TAP_MAX_US + 1;
    touch_ui_sample(&t, &s, false, 0, 0, now, &e);
    CHECK(e.n == 0);

    /* A small wobble that is neither a tap nor a swipe does nothing. */
    e = drag(&t, &s, 200, 100, 200 + 30, 100, &now);
    CHECK(e.n == 0);

    /* A release with no press. */
    touch_ui_sample(&t, &s, false, 0, 0, now, &e);
    CHECK(e.n == 0);

    /* Title row and blank rows do nothing. */
    e = tap_at(&t, &s, 200, Y(0), &now);
    CHECK(e.n == 0);
    e = tap_at(&t, &s, 200, Y(1), &now);
    CHECK(e.n == 0);

    /* A screen with no selection: rows do nothing. */
    clear();
    row(0, "About");
    row(3, "LeekWallet Zcash");
    s = screen();
    e = tap_at(&t, &s, 200, Y(3), &now);
    CHECK(e.n == 0);
}

static void test_qr_screen(void)
{
    TouchUi t;
    touch_ui_init(&t, 480, 320);
    int64_t now = 1000000;
    menu(3);
    TouchScreen s = screen();
    s.qr_shown = true;
    s.qr = (TouchQrKeys){"BACK", "OK", false};
    CHECK(!touch_ui_has_footer(&s));
    CHECK(touch_ui_qr_bar(480, 320) == 80);
    TouchEvents e = tap_at(&t, &s, 40, 160, &now);
    CHECK(e.n == 1 && e.ev[0] == BUTTON_CANCEL);
    e = tap_at(&t, &s, 450, 160, &now);
    CHECK(e.n == 1 && e.ev[0] == BUTTON_ACCEPT);
    e = tap_at(&t, &s, 450, 20, &now);    /* no steps: the whole strip is OK */
    CHECK(e.n == 1 && e.ev[0] == BUTTON_ACCEPT);
    e = tap_at(&t, &s, 240, 160, &now);   /* on the code itself */
    CHECK(e.n == 0);
    e = tap_at(&t, &s, 100, 160, &now);   /* the code's edge, not the strip */
    CHECK(e.n == 0);

    /* Receive: arrows above and below TEXT. */
    s.qr = (TouchQrKeys){"BACK", "TEXT", true};
    e = tap_at(&t, &s, 440, 40, &now);
    CHECK(e.n == 1 && e.ev[0] == BUTTON_UP);
    e = tap_at(&t, &s, 440, 160, &now);
    CHECK(e.n == 1 && e.ev[0] == BUTTON_ACCEPT);
    e = tap_at(&t, &s, 440, 300, &now);
    CHECK(e.n == 1 && e.ev[0] == BUTTON_DOWN);

    /* Portrait (240 x 284): the code is the top square, the keys in the
       44 px strip under it. Two slots, or four with steps. */
    {
        TouchUi p;
        touch_ui_init(&p, 240, 284);
        CHECK(touch_ui_qr_strip(240, 284) == 44 && touch_ui_qr_strip(480, 320) == 0);
        TouchScreen q = s;
        q.qr = (TouchQrKeys){"BACK", "OK", false};
        e = tap_at(&p, &q, 120, 120, &now);   /* on the code */
        CHECK(e.n == 0);
        e = tap_at(&p, &q, 30, 260, &now);
        CHECK(e.n == 1 && e.ev[0] == BUTTON_CANCEL);
        e = tap_at(&p, &q, 200, 260, &now);
        CHECK(e.n == 1 && e.ev[0] == BUTTON_ACCEPT);
        q.qr = (TouchQrKeys){"BACK", "TEXT", true};
        e = tap_at(&p, &q, 90, 260, &now);
        CHECK(e.n == 1 && e.ev[0] == BUTTON_UP);
        e = tap_at(&p, &q, 150, 260, &now);
        CHECK(e.n == 1 && e.ev[0] == BUTTON_DOWN);
        e = tap_at(&p, &q, 220, 260, &now);
        CHECK(e.n == 1 && e.ev[0] == BUTTON_ACCEPT);
        q.qr = (TouchQrKeys){NULL, "OK", false};
        e = tap_at(&p, &q, 30, 260, &now);    /* no BACK label, no button */
        CHECK(e.n == 0);
    }

    /* No label, no button: a stray tap beside the code does nothing. */
    s.qr = (TouchQrKeys){"DONE", NULL, false};
    e = tap_at(&t, &s, 450, 160, &now);
    CHECK(e.n == 0);
    s.qr = (TouchQrKeys){0};
    e = tap_at(&t, &s, 40, 160, &now);
    CHECK(e.n == 0);
}

static void sign_screen(void)
{
    clear();
    row(0, "Sign this send?");
    row(2, "To  utest1qz...k8f3");
    row(7, "X:REJECT     OK:SIGN");
}

static void test_hold_to_confirm(void)
{
    TouchUi t;
    touch_ui_init(&t, 480, 320);
    int64_t now = 1000000;
    sign_screen();
    TouchScreen s = screen();
    CHECK(touch_ui_hold_button(&s));
    CHECK(touch_ui_hold_progress(&t, now) == -1);
    CHECK(!touch_ui_holding(&t));

    /* Progress grows while held; ACCEPT exactly once, at full, still down. */
    TouchEvents e = {.n = 0};
    touch_ui_sample(&t, &s, true, 400, Y(7), now, &e);
    CHECK(touch_ui_holding(&t));
    CHECK(touch_ui_hold_progress(&t, now) == 0);
    CHECK(touch_ui_hold_target(&t, now) == TOUCH_HOLD_OK);
    touch_ui_sample(&t, &s, true, 402, Y(7) + 3, now + TOUCH_UI_HOLD_US / 2, &e);
    CHECK(e.n == 0);
    CHECK(touch_ui_hold_progress(&t, now + TOUCH_UI_HOLD_US / 2) == 500);
    touch_ui_sample(&t, &s, true, 402, Y(7), now + TOUCH_UI_HOLD_US - 1, &e);
    CHECK(e.n == 0);
    touch_ui_sample(&t, &s, true, 402, Y(7), now + TOUCH_UI_HOLD_US, &e);
    CHECK(e.n == 1 && e.ev[0] == BUTTON_ACCEPT);
    CHECK(!touch_ui_holding(&t));
    CHECK(touch_ui_hold_progress(&t, now + TOUCH_UI_HOLD_US) == 1000);
    touch_ui_sample(&t, &s, true, 402, Y(7), now + 2 * TOUCH_UI_HOLD_US, &e);
    touch_ui_sample(&t, &s, false, 0, 0, now + 2 * TOUCH_UI_HOLD_US + 1, &e);
    CHECK(e.n == 1);
    CHECK(touch_ui_hold_progress(&t, now + 3 * TOUCH_UI_HOLD_US) == -1);
    now += 3 * TOUCH_UI_HOLD_US;

    /* Lifted early: nothing. */
    e = hold_at(&t, &s, 400, Y(7), TOUCH_UI_HOLD_US - 20000, &now);
    CHECK(e.n == 0);

    /* Slid off before full: cancelled, and staying down after does nothing. */
    e.n = 0;
    touch_ui_sample(&t, &s, true, 400, Y(7), now, &e);
    touch_ui_sample(&t, &s, true, 400, Y(5), now + 500000, &e);
    CHECK(!touch_ui_holding(&t));
    CHECK(touch_ui_hold_progress(&t, now + 500000) == -1);
    touch_ui_sample(&t, &s, true, 400, Y(7), now + 600000, &e);
    touch_ui_sample(&t, &s, true, 400, Y(7), now + 2 * TOUCH_UI_HOLD_US, &e);
    touch_ui_sample(&t, &s, false, 0, 0, now + 2 * TOUCH_UI_HOLD_US + 1, &e);
    CHECK(e.n == 0);
    now += 3 * TOUCH_UI_HOLD_US;

    /* Slid left onto REJECT: cancelled, and no REJECT either. */
    e.n = 0;
    touch_ui_sample(&t, &s, true, 400, Y(7), now, &e);
    touch_ui_sample(&t, &s, true, 100, Y(7), now + 200000, &e);
    touch_ui_sample(&t, &s, false, 0, 0, now + 300000, &e);
    CHECK(e.n == 0);
    now += 1000000;

    /* Not protected: OK is a tap, and there is no hold. */
    clear();
    row(0, "Auto lock");
    row(3, "5 min");
    row(7, "X:BACK  TURN  OK:SAVE");
    s = screen();
    CHECK(!touch_ui_hold_button(&s));
    e = tap_at(&t, &s, 420, Y(7), &now);
    CHECK(e.n == 1 && e.ev[0] == BUTTON_ACCEPT);
    e = hold_at(&t, &s, 420, Y(7), TOUCH_UI_HOLD_US + 100000, &now);
    CHECK(e.n == 0);

    /* A protected screen with no OK in its hint has nothing to hold. */
    clear();
    row(0, "Wipe device?");
    row(7, "X:BACK");
    s = screen();
    CHECK(!touch_ui_hold_button(&s));
}

static void test_screen_change_guards(void)
{
    TouchUi t;
    touch_ui_init(&t, 480, 320);
    int64_t now = 1000000;
    menu(3);
    TouchScreen s = screen();

    /* A touch that began before the screen appeared is ignored to its lift. */
    TouchEvents e = {.n = 0};
    touch_ui_sample(&t, &s, true, 60, Y(7), now, &e);
    CHECK(!touch_ui_ignoring(&t));
    touch_ui_screen_changed(&t, now + 50000);
    CHECK(touch_ui_ignoring(&t));
    touch_ui_sample(&t, &s, false, 0, 0, now + 100000, &e);
    CHECK(e.n == 0);
    CHECK(!touch_ui_ignoring(&t));

    /* So is one that begins within the settle time... */
    now += 100000 + 10000;
    CHECK(now - (1000000 + 50000) < TOUCH_UI_SETTLE_US);
    e = tap_at(&t, &s, 30, 20, &now);
    CHECK(e.n == 0);
    /* ...but not after it. */
    now = 1000000 + 50000 + TOUCH_UI_SETTLE_US;
    e = tap_at(&t, &s, 30, 20, &now);
    CHECK(e.n == 1 && e.ev[0] == BUTTON_CANCEL);

    /* A hold carried over from the review into the next screen never fires. */
    sign_screen();
    s = screen();
    now += 1000000;
    e.n = 0;
    touch_ui_sample(&t, &s, true, 400, Y(7), now, &e);
    CHECK(touch_ui_holding(&t));
    touch_ui_screen_changed(&t, now + 100000);
    CHECK(!touch_ui_holding(&t));
    for (int64_t u = 0; u < 2 * TOUCH_UI_HOLD_US; u += 10000) {
        touch_ui_sample(&t, &s, true, 400, Y(7), now + 100000 + u, &e);
    }
    touch_ui_sample(&t, &s, false, 0, 0, now + 3 * TOUCH_UI_HOLD_US, &e);
    CHECK(e.n == 0);

    /* A hold that starts inside the settle time cannot start at all. */
    now += 4 * TOUCH_UI_HOLD_US;
    touch_ui_screen_changed(&t, now);
    e = hold_at(&t, &s, 400, Y(7), TOUCH_UI_HOLD_US + 100000, &now);
    CHECK(e.n == 0);

    /* A pending row tap is dropped by a screen change. */
    now += 1000000;
    menu(2);
    s = screen();
    e = tap_at(&t, &s, 200, Y(4), &now);
    CHECK(e.n == 2);
    touch_ui_screen_changed(&t, now);
    menu(4);
    s = screen();
    TouchEvents f = {.n = 0};
    touch_ui_on_frame(&t, &s, now + 1000, &f);
    CHECK(f.n == 0);
}

static void test_lock_icon(void)
{
    TouchUi t;
    touch_ui_init(&t, 480, 320);
    int64_t now = 1000000;
    menu(3);
    row(7, "X:LOCK  TURN  OK:SEL");
    TouchScreen s = screen();

    /* Without the icon board: no icon, the corner does nothing, LOCK is a button. */
    CHECK(!touch_ui_lock_icon(&s));
    TouchEvents e = tap_at(&t, &s, 470, 10, &now);
    CHECK(e.n == 0);

    s.lock_icon = true;
    CHECK(touch_ui_lock_icon(&s));
    CHECK(TOUCH_UI_LOCK_W >= 56 && TOUCH_UI_LOCK_H >= 40);

    /* Touching it is the knob's X pressed: CANCEL at once (ui.c opens its
     * lock screen), and held while the finger stays there. */
    const int pts[][2] = {{479, 0}, {480 - TOUCH_UI_LOCK_W, 0}, {479, TOUCH_UI_LOCK_H - 1},
                          {480 - TOUCH_UI_LOCK_W, TOUCH_UI_LOCK_H - 1}, {450, 20}};
    for (size_t i = 0; i < sizeof pts / sizeof pts[0]; i++) {
        e.n = 0;
        touch_ui_sample(&t, &s, true, pts[i][0], pts[i][1], now, &e);
        CHECK(e.n == 1 && e.ev[0] == BUTTON_CANCEL);
        CHECK(touch_ui_cancel_held(&t));
        touch_ui_sample(&t, &s, false, 0, 0, now + 50000, &e);
        CHECK(!touch_ui_cancel_held(&t));
        CHECK(e.n == 1);   /* the lift adds nothing */
        now += 100000;
    }

    /* One gesture across the lock screen appearing, for LOCK_HOLD_US. */
    e.n = 0;
    touch_ui_sample(&t, &s, true, 450, 20, now, &e);
    CHECK(e.n == 1 && e.ev[0] == BUTTON_CANCEL);
    CHECK(touch_ui_hold_target(&t, now) == TOUCH_HOLD_LOCK);
    touch_ui_screen_changed(&t, now + 20000);   /* "Lock device" */
    clear();
    row(0, "Lock device");
    row(2, "Keep holding");
    TouchScreen lock_screen = screen();
    lock_screen.lock_icon = true;
    for (int64_t u = 30000; u < LOCK_HOLD_US; u += 10000) {
        touch_ui_sample(&t, &lock_screen, true, 451, 21, now + u, &e);
        CHECK(touch_ui_cancel_held(&t));
    }
    CHECK(e.n == 1);   /* the lock itself is ui.c's, not another event */
    CHECK(touch_ui_hold_progress(&t, now + LOCK_HOLD_US / 2) == 500);
    CHECK(touch_ui_hold_progress(&t, now + LOCK_HOLD_US) == 1000);
    /* ui.c locked: the PIN screen. A second screen change ends the gesture. */
    touch_ui_screen_changed(&t, now + LOCK_HOLD_US + 10000);
    CHECK(!touch_ui_cancel_held(&t));
    touch_ui_sample(&t, &lock_screen, true, 451, 21, now + LOCK_HOLD_US + 20000, &e);
    touch_ui_sample(&t, &lock_screen, false, 0, 0, now + LOCK_HOLD_US + 30000, &e);
    CHECK(e.n == 1);
    now += 2 * LOCK_HOLD_US;

    /* Slid off: the key is let go (ui.c goes back to the menu). */
    e.n = 0;
    menu(3);
    row(7, "X:LOCK  TURN  OK:SEL");
    s = screen();
    s.lock_icon = true;
    touch_ui_sample(&t, &s, true, 450, 20, now, &e);
    touch_ui_screen_changed(&t, now + 20000);
    touch_ui_sample(&t, &lock_screen, true, 300, 20, now + 100000, &e);
    CHECK(!touch_ui_cancel_held(&t));
    CHECK(touch_ui_hold_target(&t, now + 100000) == TOUCH_HOLD_NONE);
    /* Coming back onto it does not resume: one touch, one hold. */
    touch_ui_sample(&t, &lock_screen, true, 450, 20, now + 200000, &e);
    CHECK(!touch_ui_cancel_held(&t));
    touch_ui_sample(&t, &lock_screen, false, 0, 0, now + 300000, &e);
    CHECK(e.n == 1);
    now += 1000000;

    /* Just outside it: the title row, which does nothing. */
    e = hold_at(&t, &s, 480 - TOUCH_UI_LOCK_W - 1, 10, 200000, &now);
    CHECK(e.n == 0);
    e = hold_at(&t, &s, 470, TOUCH_UI_LOCK_H, 200000, &now);
    CHECK(e.n == 0);
    /* Not within the settle time after a screen change either. */
    touch_ui_screen_changed(&t, now);
    e = hold_at(&t, &s, 450, 20, 200000, &now);
    CHECK(e.n == 0 && !touch_ui_cancel_held(&t));
    now += TOUCH_UI_SETTLE_US;
    /* The footer LOCK stays hidden. */
    char l[TOUCH_UI_LABEL_MAX + 1], r[TOUCH_UI_LABEL_MAX + 1];
    CHECK(touch_ui_footer(&s, l, r) && l[0] == 0);
    e = tap_at(&t, &s, 60, Y(7), &now);
    CHECK(e.n == 0);

    /* Only where the hint offers LOCK. */
    row(7, "X:BACK  TURN  OK:SEL");
    s = screen();
    s.lock_icon = true;
    CHECK(!touch_ui_lock_icon(&s));
    e = hold_at(&t, &s, 470, 10, 200000, &now);
    CHECK(e.n == 0);
    row(7, "X:LOCKED");
    s = screen();
    s.lock_icon = true;
    CHECK(!touch_ui_lock_icon(&s));
    /* Never over a QR. */
    row(7, "X:LOCK");
    s = screen();
    s.lock_icon = true;
    s.qr_shown = true;
    CHECK(!touch_ui_lock_icon(&s));
}

int main(void)
{
    test_hold_to_confirm();
    test_screen_change_guards();
    test_lock_icon();
    test_geometry();
    test_tap_row_selects_then_opens();
    test_tap_upwards_and_selected_row();
    test_pending_tap_dropped();
    test_footer_buttons();
    test_footer_labels();
    test_stepper();
#if LEEK_HAS_TOUCH
    test_every_touch_hint();
#endif
    test_protected_screen();
    test_swipes();
    test_noise();
    test_qr_screen();
    if (failures) {
        printf("test_touch_ui: %d failure(s)\n", failures);
        return 1;
    }
    printf("test_touch_ui: all passed\n");
    return 0;
}
