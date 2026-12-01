/**
 * Phone-style lists for the touch board: the native layer that replaces the
 * knob's selection bar on the menus, Settings and the value pickers (the
 * flow agreed on the clickable prototype, 2026-11-27).
 *
 *   +-------------------------------------------------+
 *   | <  Title                                    [L] |  header, 52 px
 *   +-------------------------------------------------+
 *   | (i) Label                        value       >  |  row, 64 px
 *   | (i) Label                                  (==) |  a switch
 *   |     Section                                     |  34 px
 *   | (i) Choice                                   v  |  a picker's choice
 *   +-------------------------------------------------+
 *
 *   - A tap on a row opens it at once: no selection step, no OK.
 *   - A drag scrolls the rows under the finger; let go moving and they keep
 *     going and slow down (touch_list_tick()), springing back at the ends.
 *   - "<" in the header goes back. It is not drawn on a root list.
 *   - The padlock [L] is on the main menu only; pressing it hands over to the
 *     lock screen, which locks once it has been held LOCK_HOLD_US.
 *   - A slider row is dragged sideways; its value goes out live, and once
 *     more as final when the finger lifts.
 *
 * ui.c fills a TouchList (ui_touch_list()) and acts on what comes back; the
 * board draws it (oled-st7796.c) and feeds touches here. Pure: no I/O and no
 * clock of its own, so the host suite drives it.
 */
#ifndef LEEK_TOUCH_LIST_H
#define LEEK_TOUCH_LIST_H

#include <stdbool.h>
#include <stdint.h>

#include "touch-panel.h"

#define TOUCH_LIST_MAX        24
#define TOUCH_LIST_LABEL      22
#define TOUCH_LIST_VALUE      14

/* Geometry, panel pixels (touch-panel.h). */
#define TOUCH_LIST_W          TOUCH_PANEL_W
#define TOUCH_LIST_H          TOUCH_PANEL_H
#define TOUCH_LIST_HEADER_H   52
#define TOUCH_LIST_ROW_H      64
#define TOUCH_LIST_SECTION_H  34
#define TOUCH_LIST_SLIDER_H   120
#define TOUCH_LIST_BACK_W     64     /* the "<" target, top left */
#define TOUCH_LIST_LOCK_W     64     /* the padlock target, top right */
#define TOUCH_LIST_SLIDER_X0  40     /* the slider track, inside its row */
#define TOUCH_LIST_SLIDER_X1  (TOUCH_PANEL_W - 40)

/* A drag starts after this much travel; less is a tap. */
#define TOUCH_LIST_SLOP       10
/* Momentum: velocity kept per 16 ms frame, out of 1000, and the speed
   (px per frame, x16) under which it stops. */
#define TOUCH_LIST_FRICTION   940
#define TOUCH_LIST_STOP_V16   5

typedef enum {
    TOUCH_ITEM_NAV,       /* opens something: label, value, ">" */
    TOUCH_ITEM_ACTION,    /* does something at once: no ">" */
    TOUCH_ITEM_SWITCH,    /* on/off, flipped in place */
    TOUCH_ITEM_CHOICE,    /* one of a picker's options; `on` is the tick */
    TOUCH_ITEM_SECTION,   /* a heading, not a target */
    TOUCH_ITEM_SLIDER,    /* list.slider_value of list.slider_max */
} TouchItemKind;

typedef struct {
    uint8_t kind;          /* TouchItemKind */
    bool on;               /* a switch's state, a choice's tick */
    bool danger;           /* drawn red (Wipe) */
    char label[TOUCH_LIST_LABEL];
    char value[TOUCH_LIST_VALUE];   /* "" for none */
} TouchItem;

typedef struct {
    int id;                /* changes when it is a different list: scroll resets */
    char title[TOUCH_LIST_LABEL];
    bool root;             /* no back arrow */
    bool lock;             /* the padlock in the header */
    int n;
    TouchItem item[TOUCH_LIST_MAX];
    int slider_value, slider_max;
    char slider_text[TOUCH_LIST_VALUE];   /* "71%", drawn above the track */
} TouchList;

/** The row's height (0 for an index out of range). */
int touch_list_item_h(const TouchList *l, int i);

/** Content height of all the rows, and how far they can scroll. */
int touch_list_content_h(const TouchList *l);
int touch_list_max_scroll(const TouchList *l);

/** The top of row `i` on the panel at scroll `scroll`. */
int touch_list_item_y(const TouchList *l, int i, int scroll);

/** What is under (x, y): a row index, or one of these. */
#define TOUCH_LIST_HIT_NONE  (-1)
#define TOUCH_LIST_HIT_BACK  (-2)
#define TOUCH_LIST_HIT_LOCK  (-3)
int touch_list_hit(const TouchList *l, int scroll, int x, int y);

/** The slider's value for a finger at x. */
int touch_list_slider_at(const TouchList *l, int x);

typedef enum {
    TOUCH_LIST_EV_NONE,
    TOUCH_LIST_EV_REDRAW,       /* scroll or the pressed row changed */
    TOUCH_LIST_EV_TAP,          /* arg: the row */
    TOUCH_LIST_EV_BACK,
    TOUCH_LIST_EV_LOCK_DOWN,    /* the padlock was touched */
    TOUCH_LIST_EV_SLIDER,       /* arg: the value, live */
    TOUCH_LIST_EV_SLIDER_DONE,  /* arg: the value, finger up */
} TouchListEvent;

typedef struct {
    int scroll;                 /* px the rows are moved up */
    int pressed;                /* row or HIT under the finger, lit; else NONE */
    /* the gesture */
    bool down, dragging, sliding, ignore;
    int x0, y0, scroll0;
    int x, y;                   /* the finger's last position while down */
    int last_y;
    int64_t last_t;
    int v16;                    /* px per 16 ms, x16, positive scrolls down */
    bool flinging;
    int64_t fling_t;
} TouchListState;

/** A fresh list: scroll at the top, nothing pressed. */
void touch_list_reset(TouchListState *s);

/** Ignore the touch in progress until it lifts (it began on another screen). */
void touch_list_ignore_until_up(TouchListState *s);

/** One touch sample. `arg` gets the row or the slider value. On a lift
 *  (`down` false) x and y are not used: a touch controller reports no
 *  position then, so the finger's last position while down stands for it. */
TouchListEvent touch_list_touch(TouchListState *s, const TouchList *l, bool down, int x, int y,
                                int64_t t_us, int *arg);

/** Advance momentum and the spring at the ends; true if the scroll moved
 *  (redraw). Call while touch_list_moving(). */
bool touch_list_tick(TouchListState *s, const TouchList *l, int64_t t_us);
bool touch_list_moving(const TouchListState *s);

/** Keep the scroll inside the content (after the list changed under it). */
void touch_list_clamp(TouchListState *s, const TouchList *l);

#endif
