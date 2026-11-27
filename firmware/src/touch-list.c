/* See touch-list.h. */
#include "touch-list.h"

#include <stddef.h>
#include <string.h>

int touch_list_item_h(const TouchList *l, int i)
{
    if (l == NULL || i < 0 || i >= l->n) return 0;
    switch (l->item[i].kind) {
    case TOUCH_ITEM_SECTION: return TOUCH_LIST_SECTION_H;
    case TOUCH_ITEM_SLIDER:  return TOUCH_LIST_SLIDER_H;
    default:                 return TOUCH_LIST_ROW_H;
    }
}

int touch_list_content_h(const TouchList *l)
{
    int h = 0;
    for (int i = 0; l != NULL && i < l->n; i++) h += touch_list_item_h(l, i);
    return h;
}

int touch_list_max_scroll(const TouchList *l)
{
    const int m = touch_list_content_h(l) - (TOUCH_LIST_H - TOUCH_LIST_HEADER_H);
    return m > 0 ? m : 0;
}

int touch_list_item_y(const TouchList *l, int i, int scroll)
{
    int y = TOUCH_LIST_HEADER_H - scroll;
    for (int k = 0; k < i && k < l->n; k++) y += touch_list_item_h(l, k);
    return y;
}

int touch_list_hit(const TouchList *l, int scroll, int x, int y)
{
    if (l == NULL || x < 0 || x >= TOUCH_LIST_W || y < 0 || y >= TOUCH_LIST_H) {
        return TOUCH_LIST_HIT_NONE;
    }
    if (y < TOUCH_LIST_HEADER_H) {
        if (!l->root && x < TOUCH_LIST_BACK_W) return TOUCH_LIST_HIT_BACK;
        if (l->lock && x >= TOUCH_LIST_W - TOUCH_LIST_LOCK_W) return TOUCH_LIST_HIT_LOCK;
        return TOUCH_LIST_HIT_NONE;
    }
    int top = TOUCH_LIST_HEADER_H - scroll;
    for (int i = 0; i < l->n; i++) {
        const int h = touch_list_item_h(l, i);
        if (y >= top && y < top + h) {
            return l->item[i].kind == TOUCH_ITEM_SECTION ? TOUCH_LIST_HIT_NONE : i;
        }
        top += h;
    }
    return TOUCH_LIST_HIT_NONE;
}

int touch_list_slider_at(const TouchList *l, int x)
{
    if (l == NULL || l->slider_max <= 0) return 0;
    const int span = TOUCH_LIST_SLIDER_X1 - TOUCH_LIST_SLIDER_X0;
    int v = ((x - TOUCH_LIST_SLIDER_X0) * l->slider_max + span / 2) / span;
    if (v < 0) v = 0;
    if (v > l->slider_max) v = l->slider_max;
    return v;
}

void touch_list_reset(TouchListState *s)
{
    memset(s, 0, sizeof *s);
    s->pressed = TOUCH_LIST_HIT_NONE;
}

void touch_list_ignore_until_up(TouchListState *s)
{
    const int scroll = s->scroll;
    touch_list_reset(s);
    s->scroll = scroll;
    s->ignore = true;
}

void touch_list_clamp(TouchListState *s, const TouchList *l)
{
    const int m = touch_list_max_scroll(l);
    if (s->scroll > m) s->scroll = m;
    if (s->scroll < 0) s->scroll = 0;
}

/* Past an end the rows follow the finger at a third of its travel. */
static int rubber(int y, int max)
{
    if (y < 0) return y / 3;
    if (y > max) return max + (y - max) / 3;
    return y;
}

TouchListEvent touch_list_touch(TouchListState *s, const TouchList *l, bool down, int x, int y,
                                int64_t t_us, int *arg)
{
    if (arg) *arg = 0;
    if (s->ignore) {
        if (!down) s->ignore = false;
        return TOUCH_LIST_EV_NONE;
    }
    const int max = touch_list_max_scroll(l);
    if (down) {
        s->x = x;
        s->y = y;
    } else {
        /* The controller gives no position with a lift (the board reads it
           as 0, 0, the header): where the finger last was is where it left. */
        x = s->x;
        y = s->y;
    }

    if (down && !s->down) {
        /* A new touch: it stops a fling where it is, as a finger on a moving
           list does. */
        s->down = true;
        s->dragging = s->sliding = false;
        s->flinging = false;
        s->x0 = x;
        s->y0 = y;
        s->scroll0 = s->scroll;
        s->last_y = y;
        s->last_t = t_us;
        s->v16 = 0;
        const int hit = touch_list_hit(l, s->scroll, x, y);
        s->pressed = hit;
        if (hit == TOUCH_LIST_HIT_LOCK) {
            /* Handed to the lock screen: this touch is its hold now. */
            s->down = false;
            s->pressed = TOUCH_LIST_HIT_NONE;
            s->ignore = true;
            return TOUCH_LIST_EV_LOCK_DOWN;
        }
        if (hit >= 0 && l->item[hit].kind == TOUCH_ITEM_SLIDER) {
            s->sliding = true;
            if (arg) *arg = touch_list_slider_at(l, x);
            return TOUCH_LIST_EV_SLIDER;
        }
        return TOUCH_LIST_EV_REDRAW;
    }

    if (down) {
        if (s->sliding) {
            if (arg) *arg = touch_list_slider_at(l, x);
            return TOUCH_LIST_EV_SLIDER;
        }
        const int dy = y - s->y0;
        if (!s->dragging && (dy > TOUCH_LIST_SLOP || dy < -TOUCH_LIST_SLOP) &&
            s->pressed != TOUCH_LIST_HIT_BACK) {
            s->dragging = true;
            s->pressed = TOUCH_LIST_HIT_NONE;
        }
        if (s->dragging) {
            const int was = s->scroll;
            s->scroll = rubber(s->scroll0 - dy, max);
            const int64_t dt = t_us - s->last_t;
            if (dt > 0) {
                /* px per 16 ms, x16, smoothed over the last samples. */
                const int inst = (int)((int64_t)(s->last_y - y) * 16 * 16000 / dt);
                s->v16 = (s->v16 + inst) / 2;
            }
            s->last_y = y;
            s->last_t = t_us;
            return s->scroll != was ? TOUCH_LIST_EV_REDRAW : TOUCH_LIST_EV_NONE;
        }
        /* Not dragging: the press follows the finger off a row. */
        const int hit = touch_list_hit(l, s->scroll, x, y);
        if (hit != s->pressed && s->pressed != TOUCH_LIST_HIT_NONE) {
            s->pressed = TOUCH_LIST_HIT_NONE;
            return TOUCH_LIST_EV_REDRAW;
        }
        return TOUCH_LIST_EV_NONE;
    }

    /* Up. */
    if (!s->down) return TOUCH_LIST_EV_NONE;
    s->down = false;
    if (s->sliding) {
        s->sliding = false;
        s->pressed = TOUCH_LIST_HIT_NONE;
        if (arg) *arg = touch_list_slider_at(l, x);
        return TOUCH_LIST_EV_SLIDER_DONE;
    }
    if (s->dragging) {
        s->dragging = false;
        /* A finger that stopped before lifting leaves no momentum. */
        if (t_us - s->last_t > 100000) s->v16 = 0;
        s->flinging = s->v16 != 0 || s->scroll < 0 || s->scroll > max;
        s->fling_t = t_us;
        return TOUCH_LIST_EV_REDRAW;
    }
    const int pressed = s->pressed;
    s->pressed = TOUCH_LIST_HIT_NONE;
    if (pressed == TOUCH_LIST_HIT_BACK) return TOUCH_LIST_EV_BACK;
    if (pressed >= 0 && touch_list_hit(l, s->scroll, x, y) == pressed) {
        if (arg) *arg = pressed;
        return TOUCH_LIST_EV_TAP;
    }
    return pressed == TOUCH_LIST_HIT_NONE ? TOUCH_LIST_EV_NONE : TOUCH_LIST_EV_REDRAW;
}

bool touch_list_moving(const TouchListState *s) { return s->flinging; }

bool touch_list_tick(TouchListState *s, const TouchList *l, int64_t t_us)
{
    if (!s->flinging) return false;
    const int max = touch_list_max_scroll(l);
    const int was = s->scroll;
    /* One step per 16 ms that has passed, however late this call is. */
    int64_t steps = (t_us - s->fling_t) / 16000;
    if (steps <= 0) return false;
    if (steps > 30) steps = 30;
    s->fling_t += steps * 16000;
    while (steps-- > 0 && s->flinging) {
        if (s->scroll < 0 || s->scroll > max) {
            /* Spring back a quarter of the way per frame. */
            const int target = s->scroll < 0 ? 0 : max;
            const int d = target - s->scroll;
            s->scroll += d / 4 != 0 ? d / 4 : (d > 0 ? 1 : -1);
            s->v16 = 0;
            if (s->scroll == target) s->flinging = false;
            continue;
        }
        s->scroll += s->v16 / 16;
        s->v16 = s->v16 * TOUCH_LIST_FRICTION / 1000;
        /* Out past an end at speed: no further than a fifth of a screen. */
        if (s->scroll < -60) s->scroll = -60;
        if (s->scroll > max + 60) s->scroll = max + 60;
        if ((s->v16 < TOUCH_LIST_STOP_V16 && s->v16 > -TOUCH_LIST_STOP_V16) &&
            s->scroll >= 0 && s->scroll <= max) {
            s->v16 = 0;
            s->flinging = false;
        }
    }
    return s->scroll != was;
}
