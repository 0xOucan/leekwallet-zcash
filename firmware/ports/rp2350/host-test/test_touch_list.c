/* The phone-style lists (src/touch-list.c): hits, taps, drags, momentum. */
#include <stdio.h>
#include <string.h>

#include "touch-list.h"

static int failures = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); failures++; } } while (0)

static TouchList settings(void)
{
    TouchList l;
    memset(&l, 0, sizeof l);
    l.id = 1;
    snprintf(l.title, sizeof l.title, "Settings");
    const char *names[] = {"Account", "Network", "Passphrase", "Show Seed", "Brightness",
                           "Preview", "Auto-lock", "Change PIN", "Link", "Wipe Device"};
    l.item[l.n++] = (TouchItem){.kind = TOUCH_ITEM_SECTION, .label = "Wallet"};
    for (int i = 0; i < 10; i++) {
        TouchItem it = {.kind = TOUCH_ITEM_NAV};
        snprintf(it.label, sizeof it.label, "%s", names[i]);
        if (i == 5) it.kind = TOUCH_ITEM_SWITCH;
        if (i == 9) it.danger = true;
        l.item[l.n++] = it;
    }
    return l;
}

static TouchList menu(void)
{
    TouchList l = settings();
    l.id = 2;
    l.root = true;
    l.lock = true;
    l.n = 4;
    return l;
}

/* A gesture from (x, y0) to (x, y1) in `steps` samples `dt` apart. */
static TouchListEvent drag(TouchListState *s, const TouchList *l, int x, int y0, int y1, int steps,
                           int64_t *t, int64_t dt)
{
    int arg;
    touch_list_touch(s, l, true, x, y0, *t, &arg);
    for (int i = 1; i <= steps; i++) {
        *t += dt;
        touch_list_touch(s, l, true, x, y0 + (y1 - y0) * i / steps, *t, &arg);
    }
    *t += dt;
    return touch_list_touch(s, l, false, x, y1, *t, &arg);
}

static void test_geometry(void)
{
    const TouchList l = settings();
    CHECK(touch_list_item_h(&l, 0) == TOUCH_LIST_SECTION_H);
    CHECK(touch_list_item_h(&l, 1) == TOUCH_LIST_ROW_H);
    CHECK(touch_list_item_h(&l, -1) == 0 && touch_list_item_h(&l, l.n) == 0);
    CHECK(touch_list_content_h(&l) == TOUCH_LIST_SECTION_H + 10 * TOUCH_LIST_ROW_H);
    CHECK(touch_list_max_scroll(&l) == touch_list_content_h(&l) - (TOUCH_LIST_H - TOUCH_LIST_HEADER_H));
    const TouchList m = menu();
    CHECK(touch_list_max_scroll(&m) == 0);   /* fits: nothing to scroll */

    /* Rows, at scroll 0 and scrolled. */
    CHECK(touch_list_hit(&l, 0, 200, 60) == TOUCH_LIST_HIT_NONE);   /* the section */
    CHECK(touch_list_hit(&l, 0, 200, TOUCH_LIST_HEADER_H + TOUCH_LIST_SECTION_H + 5) == 1);
    CHECK(touch_list_hit(&l, TOUCH_LIST_ROW_H, 200,
                         TOUCH_LIST_HEADER_H + TOUCH_LIST_SECTION_H + 5) == 2);
    CHECK(touch_list_item_y(&l, 1, 0) == TOUCH_LIST_HEADER_H + TOUCH_LIST_SECTION_H);
    /* The header: back on a list that has one, the lock on the menu. */
    CHECK(touch_list_hit(&l, 0, 10, 10) == TOUCH_LIST_HIT_BACK);
    CHECK(touch_list_hit(&l, 0, TOUCH_LIST_W - 10, 10) == TOUCH_LIST_HIT_NONE);
    CHECK(touch_list_hit(&m, 0, 10, 10) == TOUCH_LIST_HIT_NONE);
    CHECK(touch_list_hit(&m, 0, TOUCH_LIST_W - 10, 10) == TOUCH_LIST_HIT_LOCK);
    /* A row scrolled under the header is not hit through it. */
    CHECK(touch_list_hit(&l, 200, 200, 20) == TOUCH_LIST_HIT_NONE);   /* the title */
    CHECK(touch_list_hit(&l, 0, -1, 100) == TOUCH_LIST_HIT_NONE);
    CHECK(touch_list_hit(&l, 0, 200, TOUCH_LIST_H) == TOUCH_LIST_HIT_NONE);
}

static void test_tap(void)
{
    const TouchList l = settings();
    TouchListState s;
    touch_list_reset(&s);
    int arg = -9;
    const int y = TOUCH_LIST_HEADER_H + TOUCH_LIST_SECTION_H + TOUCH_LIST_ROW_H + 20;   /* row 2 */
    CHECK(touch_list_touch(&s, &l, true, 200, y, 0, &arg) == TOUCH_LIST_EV_REDRAW);
    CHECK(s.pressed == 2);
    /* A wobble under the slop is still a tap. */
    CHECK(touch_list_touch(&s, &l, true, 203, y + 6, 50000, &arg) == TOUCH_LIST_EV_NONE);
    CHECK(touch_list_touch(&s, &l, false, 203, y + 6, 90000, &arg) == TOUCH_LIST_EV_TAP);
    CHECK(arg == 2 && s.pressed == TOUCH_LIST_HIT_NONE && s.scroll == 0);

    /* A tap on a section heading does nothing. */
    CHECK(touch_list_touch(&s, &l, true, 200, 60, 0, &arg) == TOUCH_LIST_EV_REDRAW);
    CHECK(touch_list_touch(&s, &l, false, 200, 60, 50000, &arg) == TOUCH_LIST_EV_NONE);

    /* Back. */
    CHECK(touch_list_touch(&s, &l, true, 20, 20, 0, &arg) == TOUCH_LIST_EV_REDRAW);
    CHECK(s.pressed == TOUCH_LIST_HIT_BACK);
    CHECK(touch_list_touch(&s, &l, false, 20, 20, 60000, &arg) == TOUCH_LIST_EV_BACK);

    /* Sliding sideways off a row cancels it. */
    touch_list_touch(&s, &l, true, 200, y, 0, &arg);
    touch_list_touch(&s, &l, true, 200, y + TOUCH_LIST_ROW_H / 2 + 8, 20000, &arg);
    CHECK(s.dragging);   /* past the slop: it became a drag */
    CHECK(touch_list_touch(&s, &l, false, 200, y + 40, 40000, &arg) != TOUCH_LIST_EV_TAP);

    /* The lock: handed over on the touch, nothing more from this gesture. */
    const TouchList m = menu();
    touch_list_reset(&s);
    CHECK(touch_list_touch(&s, &m, true, TOUCH_LIST_W - 10, 20, 0, &arg) == TOUCH_LIST_EV_LOCK_DOWN);
    CHECK(touch_list_touch(&s, &m, true, TOUCH_LIST_W - 10, 20, 10000, &arg) == TOUCH_LIST_EV_NONE);
    CHECK(touch_list_touch(&s, &m, false, TOUCH_LIST_W - 10, 20, 20000, &arg) == TOUCH_LIST_EV_NONE);
    CHECK(touch_list_touch(&s, &m, true, 200, 80, 30000, &arg) == TOUCH_LIST_EV_REDRAW);
}

/* The FT6336 reports a lift with no position: the board passes 0, 0. A tap
 * must still open its row, and a slider must keep its value, not jump to
 * the left end (Brightness 0). */
static void test_lift_without_position(void)
{
    const TouchList l = settings();
    TouchListState s;
    touch_list_reset(&s);
    int arg = -9;
    const int y = TOUCH_LIST_HEADER_H + TOUCH_LIST_SECTION_H + 20;   /* row 1 */
    touch_list_touch(&s, &l, true, 200, y, 0, &arg);
    touch_list_touch(&s, &l, true, 202, y + 2, 30000, &arg);
    CHECK(touch_list_touch(&s, &l, false, 0, 0, 60000, &arg) == TOUCH_LIST_EV_TAP);
    CHECK(arg == 1);

    TouchList sl;
    memset(&sl, 0, sizeof sl);
    sl.n = 1;
    sl.item[0].kind = TOUCH_ITEM_SLIDER;
    sl.slider_max = 26;
    touch_list_reset(&s);
    touch_list_touch(&s, &sl, true, TOUCH_LIST_SLIDER_X1, TOUCH_LIST_HEADER_H + 60, 0, &arg);
    CHECK(touch_list_touch(&s, &sl, false, 0, 0, 20000, &arg) == TOUCH_LIST_EV_SLIDER_DONE);
    CHECK(arg == 26);
}

static void test_drag_and_fling(void)
{
    const TouchList l = settings();
    const int max = touch_list_max_scroll(&l);
    TouchListState s;
    touch_list_reset(&s);
    int64_t t = 0;

    /* A slow drag up 100 px: the rows follow exactly; no tap. */
    int arg;
    touch_list_touch(&s, &l, true, 200, 250, t, &arg);
    for (int i = 1; i <= 10; i++) {
        t += 30000;
        touch_list_touch(&s, &l, true, 200, 250 - 10 * i, t, &arg);
    }
    CHECK(s.scroll == 100);
    t += 200000;   /* held still, then lifted: no momentum */
    CHECK(touch_list_touch(&s, &l, false, 200, 150, t, &arg) == TOUCH_LIST_EV_REDRAW);
    CHECK(!touch_list_moving(&s));
    CHECK(s.scroll == 100);

    /* A flick: it keeps going after the finger, slows, stops inside. */
    touch_list_reset(&s);
    t = 0;
    CHECK(drag(&s, &l, 200, 280, 180, 5, &t, 10000) == TOUCH_LIST_EV_REDRAW);
    CHECK(touch_list_moving(&s));
    const int at_lift = s.scroll;
    int frames = 0;
    while (touch_list_moving(&s) && frames < 1000) {
        t += 16000;
        touch_list_tick(&s, &l, t);
        frames++;
    }
    CHECK(frames < 1000);
    CHECK(s.scroll > at_lift);
    CHECK(s.scroll >= 0 && s.scroll <= max);

    /* Past the top: a third of the travel, then it springs back to 0. */
    touch_list_reset(&s);
    t = 0;
    touch_list_touch(&s, &l, true, 200, 100, t, &arg);
    t += 300000;
    touch_list_touch(&s, &l, true, 200, 190, t, &arg);
    CHECK(s.scroll == -30);
    t += 300000;
    touch_list_touch(&s, &l, false, 200, 190, t, &arg);
    CHECK(touch_list_moving(&s));
    for (int i = 0; i < 100 && touch_list_moving(&s); i++) {
        t += 16000;
        touch_list_tick(&s, &l, t);
    }
    CHECK(!touch_list_moving(&s) && s.scroll == 0);

    /* A hard flick down the list ends at the bottom, not past it. */
    touch_list_reset(&s);
    t = 0;
    drag(&s, &l, 200, 300, 60, 3, &t, 8000);
    for (int i = 0; i < 2000 && touch_list_moving(&s); i++) {
        t += 16000;
        touch_list_tick(&s, &l, t);
    }
    CHECK(!touch_list_moving(&s) && s.scroll == max);

    /* A touch stops a fling where it is, and is not a tap on a row. */
    touch_list_reset(&s);
    t = 0;
    drag(&s, &l, 200, 280, 180, 5, &t, 10000);
    t += 16000;
    touch_list_tick(&s, &l, t);
    CHECK(touch_list_moving(&s));
    touch_list_touch(&s, &l, true, 200, 200, t, &arg);
    CHECK(!touch_list_moving(&s));

    /* A late tick catches up, but never more than 30 frames at once. */
    touch_list_reset(&s);
    t = 0;
    drag(&s, &l, 200, 280, 180, 5, &t, 10000);
    t += 5000000;
    touch_list_tick(&s, &l, t);
    CHECK(s.scroll >= 0 && s.scroll <= max + 60);

    /* A list that fits does not scroll, only stretches and comes back. */
    const TouchList m = menu();
    touch_list_reset(&s);
    t = 0;
    drag(&s, &m, 200, 250, 150, 5, &t, 20000);
    for (int i = 0; i < 100 && touch_list_moving(&s); i++) {
        t += 16000;
        touch_list_tick(&s, &m, t);
    }
    CHECK(s.scroll == 0);

    /* Clamp after the list shrank under the scroll. */
    s.scroll = 9999;
    touch_list_clamp(&s, &l);
    CHECK(s.scroll == max);
}

static void test_slider(void)
{
    TouchList l;
    memset(&l, 0, sizeof l);
    l.n = 1;
    l.item[0].kind = TOUCH_ITEM_SLIDER;
    l.slider_max = 26;
    CHECK(touch_list_slider_at(&l, TOUCH_LIST_SLIDER_X0) == 0);
    CHECK(touch_list_slider_at(&l, TOUCH_LIST_SLIDER_X1) == 26);
    CHECK(touch_list_slider_at(&l, 0) == 0 && touch_list_slider_at(&l, TOUCH_LIST_W - 1) == 26);
    CHECK(touch_list_slider_at(&l, (TOUCH_LIST_SLIDER_X0 + TOUCH_LIST_SLIDER_X1) / 2) == 13);

    TouchListState s;
    touch_list_reset(&s);
    int arg = -1;
    const int y = TOUCH_LIST_HEADER_H + 60;
    CHECK(touch_list_touch(&s, &l, true, TOUCH_LIST_SLIDER_X1, y, 0, &arg) == TOUCH_LIST_EV_SLIDER);
    CHECK(arg == 26);
    /* Sideways and even vertical travel keeps sliding, never scrolls. */
    CHECK(touch_list_touch(&s, &l, true, TOUCH_LIST_SLIDER_X0, y + 50, 20000, &arg) ==
          TOUCH_LIST_EV_SLIDER);
    CHECK(arg == 0 && s.scroll == 0);
    /* The lift's own position is not used: the last one down is final. */
    CHECK(touch_list_touch(&s, &l, false, TOUCH_LIST_SLIDER_X0 + 200, y, 40000, &arg) ==
          TOUCH_LIST_EV_SLIDER_DONE);
    CHECK(arg == 0);
}

static void test_ignore(void)
{
    const TouchList l = settings();
    TouchListState s;
    touch_list_reset(&s);
    s.scroll = 40;
    touch_list_ignore_until_up(&s);
    CHECK(s.scroll == 40);
    int arg;
    CHECK(touch_list_touch(&s, &l, true, 200, 200, 0, &arg) == TOUCH_LIST_EV_NONE);
    CHECK(touch_list_touch(&s, &l, false, 200, 200, 1000, &arg) == TOUCH_LIST_EV_NONE);
    CHECK(touch_list_touch(&s, &l, true, 200, 200, 2000, &arg) == TOUCH_LIST_EV_REDRAW);
}

int main(void)
{
    test_geometry();
    test_tap();
    test_lift_without_position();
    test_drag_and_fling();
    test_slider();
    test_ignore();
    if (failures) {
        printf("test_touch_list: %d failure(s)\n", failures);
        return 1;
    }
    printf("test_touch_list: all passed\n");
    return 0;
}
