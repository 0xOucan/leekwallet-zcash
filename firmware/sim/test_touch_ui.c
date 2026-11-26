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
    TouchEvents e = tap_at(&t, &s, 60, Y(7), &now);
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
    CHECK(strcmp(l, "BACK") == 0 && r[0] == 0);   /* a list: no OK */

    row(7, "X:LOCK  TURN  OK:SEL");
    s = screen();
    CHECK(touch_ui_footer(&s, l, r));
    CHECK(strcmp(l, "LOCK") == 0 && r[0] == 0);

    /* With a lock key the main menu's row is empty, but still a hint row. */
    s.lock_key = true;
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

    /* Back only: the right half does nothing. */
    row(7, "X:BACK");
    s = screen();
    CHECK(touch_ui_footer(&s, l, r));
    CHECK(strcmp(l, "BACK") == 0 && r[0] == 0);
    e = tap_at(&t, &s, 420, Y(7), &now);
    CHECK(e.n == 0);
    e = tap_at(&t, &s, 60, Y(7), &now);
    CHECK(e.n == 1 && e.ev[0] == BUTTON_CANCEL);

    /* Not a hint line: an item on the last row is a row like any other. */
    menu(3);
    row(7, "  Restore BOX:3");
    s = screen();
    CHECK(!touch_ui_footer(&s, l, r));
    e = tap_at(&t, &s, 60, Y(7), &now);
    CHECK(e.n == 4);   /* selection 3 -> 7 */
}

static void test_protected_screen(void)
{
    TouchUi t;
    touch_ui_init(&t, 480, 320);
    int64_t now = 1000000;
    clear();
    row(0, "Sign this send?");
    row(3, "> Approve");
    row(4, "  Reject");
    row(7, "X:BACK        OK:SEL");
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
    /* The OK button is the only approval. */
    e = tap_at(&t, &s, 400, Y(7), &now);
    CHECK(e.n == 1 && e.ev[0] == BUTTON_ACCEPT);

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

    e = drag(&t, &s, 100, 160, 300, 170, &now);               /* right */
    CHECK(e.n == 1 && e.ev[0] == BUTTON_CANCEL);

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
    CHECK(!touch_ui_has_footer(&s));
    TouchEvents e = tap_at(&t, &s, 40, 160, &now);
    CHECK(e.n == 1 && e.ev[0] == BUTTON_CANCEL);
    e = tap_at(&t, &s, 450, 160, &now);
    CHECK(e.n == 1 && e.ev[0] == BUTTON_ACCEPT);
    e = tap_at(&t, &s, 240, 160, &now);   /* on the code itself */
    CHECK(e.n == 0);
}

int main(void)
{
    test_geometry();
    test_tap_row_selects_then_opens();
    test_tap_upwards_and_selected_row();
    test_pending_tap_dropped();
    test_footer_buttons();
    test_footer_labels();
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
