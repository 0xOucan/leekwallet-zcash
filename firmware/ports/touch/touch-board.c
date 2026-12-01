/*
 * A touch board's input (the RP2350 and ESP32-S3 touch boards): button.h on
 * the FT6336, through touch-ui.c, and the native PIN pad and seed flow handed
 * to ui.c through its ui_touch_* hooks. See touch-board.h for who runs what.
 *
 * Nothing here logs a key, a digit, a word or the pad's layout.
 */
#include "touch-board.h"

#include <stdio.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "board.h"
#include "button.h"
#include "camera.h"
#include "esp_err.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "look.h"
#include "memzero.h"
#include "oled-core.h"
#include "oled-st7796.h"
#include "oled.h"
#include "pin-pad.h"
#include "pin.h"
#include "rand.h"
#include "scan-keys.h"
#include "seed-flow.h"
#include "st7796.h"
#include "touch-ft6336.h"
#include "touch-list.h"
#include "touch-ui.h"
#include "ui.h"

static const char *TAG = "touch";

#define BUTTON_QUEUE_LEN 32
#define SAMPLE_QUEUE_LEN 64
#define POLL_MS          10
/* The Back key is read every this many polls (an I2C read on the S3). */
#define BACK_KEY_EVERY   3
#define TOUCH_TASK_STACK 2048

typedef struct {
    bool down;
    int16_t x, y;
    int64_t t;
} Sample;

static QueueHandle_t button_queue;
static QueueHandle_t sample_queue;

/* I2C1 carries the FT6336 (this file's touch task) and the OV5640's SCCB
 * (camera-rp2350.c, on the UI task): one transaction at a time. Recursive,
 * as the camera nests its own lock calls. Before the scheduler runs there
 * is only one task, so no lock is needed (or possible). Touch waits for the
 * bus rather than skipping a poll: a skipped read would look like a lift. */
static StaticSemaphore_t i2c_lock_mem;
static SemaphoreHandle_t i2c_lock;

static void bus_lock(void)
{
    if (xTaskGetSchedulerState() == taskSCHEDULER_NOT_STARTED) return;
    if (!i2c_lock) {
#ifdef ESP_PLATFORM
        /* ESP-IDF's SMP FreeRTOS (S3, P4) takes a spinlock for a critical
           section; the RP2350's port does not. */
        static portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
        taskENTER_CRITICAL(&mux);
        if (!i2c_lock) i2c_lock = xSemaphoreCreateRecursiveMutexStatic(&i2c_lock_mem);
        taskEXIT_CRITICAL(&mux);
#else
        taskENTER_CRITICAL();
        if (!i2c_lock) i2c_lock = xSemaphoreCreateRecursiveMutexStatic(&i2c_lock_mem);
        taskEXIT_CRITICAL();
#endif
    }
    xSemaphoreTakeRecursive(i2c_lock, portMAX_DELAY);
}

static void bus_unlock(void)
{
    if (xTaskGetSchedulerState() == taskSCHEDULER_NOT_STARTED || !i2c_lock) return;
    xSemaphoreGiveRecursive(i2c_lock);
}

/* For a board whose camera driver talks on the touch panel's bus. */
void touch_board_bus_lock(void) { bus_lock(); }
void touch_board_bus_unlock(void) { bus_unlock(); }

static bool touch_read(int *x, int *y)
{
    bus_lock();
    const bool down = touch_ft6336_read(x, y);
    bus_unlock();
    return down;
}
static volatile bool poke_pending;
/* A list is flinging or springing back: the touch task wakes the UI every
 * poll, so the animation runs without a finger on the glass. */
static volatile bool list_animating;
/* The padlock was touched on a list and the lock screen took over: Cancel
 * reads as held until the finger lifts (button_is_pressed()). */
static volatile bool list_lock_finger;

/* A physical Back key, where the board has one (touch_board_back_key()):
 * held now, and a press the UI task has not acted on yet. */
static volatile bool back_key_down;
static volatile bool back_key_pressed;

/* The board's Back key: true while it is held. No key by default; a board
 * that has one (the ESP32-S3 touch board's PWR, read through its IO
 * expander) defines this. Called from the touch task only. */
__attribute__((weak)) bool touch_board_back_key(void) { return false; }

/* ----------------------------------------------- UI task state, only */

typedef enum { MODE_TEXT, MODE_PIN, MODE_SEED, MODE_SCAN, MODE_LIST } Mode;

static TouchUi t;
static Mode mode = MODE_TEXT;
static int last_screen = -1;

static PinPad pad;
static char pad_title[22];
static bool pad_new_entry = true;
static int pad_key = -1;            /* the key under the finger, lit */

static SeedFlow seed;
static bool seed_new_flow = true;

/* The phone-style list on screen (touch-list.h), its scroll and press, and
 * what the next service pass has to redraw. */
static TouchList tl;
static TouchListState tls;
static bool list_dirty_body, list_dirty_all, list_bar_shown;
/* Settings' scroll, kept while a picker is open over it. */
static int settings_scroll;

/* The Scan screen's buttons (scan-keys.h): the one under the finger, and
 * what the buttons last showed, so a frame redraws only what changed. */
static int scan_key_down = -1;
static char scan_shown_zoom[8];
static bool scan_shown_mirrored;

/* The key spark after an unlock (look.h): when it began, the step shown. */
static volatile bool spark_active;
static int64_t spark_at;
static int spark_shown = -1;

static TouchHoldTarget shown_hold = TOUCH_HOLD_NONE;
static int shown_permille = -1;
static bool boot_tap_down;

static void post(button_id_t id)
{
    const button_event_t e = {.id = id, .timestamp = esp_timer_get_time()};
    if (xQueueSend(button_queue, &e, 0) != pdTRUE) {
        ESP_LOGW(TAG, "button queue full, event dropped");
    }
}

static void post_all(const TouchEvents *e)
{
    for (int i = 0; i < e->n; i++) post(e->ev[i]);
}

static TouchScreen snapshot(void)
{
    if (mode != MODE_TEXT) {
        /* A widget is not a text screen: no rows, no footer, no hold. */
        return (TouchScreen){.glyphs = NULL, .qr_shown = true, .lock_icon = false};
    }
    bool inverted = false;
    TouchScreen ts = {.glyphs = oled_core_glyphs(),
                      .qr_shown = oled_core_last_qr(&inverted) != NULL,
                      .lock_icon = BOARD_LOCK_ICON};
    if (ts.qr_shown) ui_touch_qr_keys(&ts.qr.back, &ts.qr.ok, &ts.qr.steps);
    return ts;
}

/* ------------------------------------------------------------ PIN pad */

static const char *pad_status(char buf[22])
{
    if (ui_get_screen() == SCREEN_PIN_SETUP ||
        (ui_get_screen() == SCREEN_PIN_CHANGE && strcmp(pad_title, "Current PIN") != 0)) {
        snprintf(buf, 22, "%d to %d digits", PIN_MIN_LENGTH, PIN_MAX_LENGTH);
    } else {
        snprintf(buf, 22, "Tries: %d", (int)pin_get_remaining_attempts());
    }
    return buf;
}

static void pad_draw(int lit, int y0, int y1)
{
    char status[22];
    oled_st7796_draw_pin_pad(&pad, pad_title, pad_status(status), lit, y0, y1);
}

static void pad_draw_key(int key, int lit)
{
    PinPadRect r;
    if (pin_pad_key_rect(key, &r)) pad_draw(lit, r.y, r.y + r.h);
}

static void pad_press(int key)
{
    char pin[PIN_PAD_MAX_LEN + 1];
    const PinPadAction a = pin_pad_press(&pad, key, pin);
    if (a == PIN_PAD_SUBMIT) {
        /* A new entry, a new layout: after a wrong PIN, and for "Confirm". */
        pad_new_entry = true;
        ui_touch_pin_submit(pin);
        memzero(pin, sizeof pin);
        ui_invalidate();
        return;
    }
    memzero(pin, sizeof pin);
    if (a == PIN_PAD_CANCEL) {
        pad_new_entry = true;
        ui_touch_pin_cancel();
        ui_invalidate();
        return;
    }
    pad_draw(-1, 0, ST7796_HEIGHT);   /* the dots and the key states */
}

static void pad_sample(const Sample *s)
{
    if (s->down) {
        if (touch_ui_ignoring(&t)) return;
        const int key = pin_pad_hit(s->x, s->y);
        if (key != pad_key) {
            const int old = pad_key;
            pad_key = key;
            if (old >= 0) pad_draw_key(old, -1);
            if (key >= 0) pad_draw_key(key, key);
        }
        return;
    }
    if (pad_key >= 0) {
        const int key = pad_key;
        pad_key = -1;
        pad_press(key);
    }
}

/* ---------------------------------------------------------- seed flow */

static void seed_sample(const Sample *s)
{
    if (s->down && touch_ui_ignoring(&t)) return;
    const SeedFlowEvent e = seed_flow_touch(&seed, s->down, s->x, s->y, s->t);
    if (e == SEED_FLOW_IMPORT) {
        const bool ok = ui_touch_seed_import(seed.words, seed.count);
        seed_flow_wipe(&seed);
        if (!ok) {
            ESP_LOGW(TAG, "seed import refused; the flow starts over");
        }
        seed_new_flow = true;
        ui_invalidate();
        return;
    }
    if (e == SEED_FLOW_CANCEL) {
        seed_flow_wipe(&seed);
        seed_new_flow = true;
        ui_touch_seed_cancel();
        ui_invalidate();
        return;
    }
    if (seed.dirty_y0 < seed.dirty_y1) {
        oled_st7796_draw_seed_flow(&seed, seed_flow_hold_progress(&seed, s->t), seed.dirty_y0,
                                   seed.dirty_y1);
        seed.dirty_y0 = seed.dirty_y1 = 0;
    }
}

/* ---------------------------------------------------------- lists */

static void list_sample(const Sample *s)
{
    if (s->down && touch_ui_ignoring(&t)) return;
    int arg = 0;
    const int was_pressed = tls.pressed;
    const TouchListEvent ev = touch_list_touch(&tls, &tl, s->down, s->x, s->y, s->t, &arg);
    switch (ev) {
    case TOUCH_LIST_EV_REDRAW:
        if (was_pressed == TOUCH_LIST_HIT_BACK || tls.pressed == TOUCH_LIST_HIT_BACK) {
            list_dirty_all = true;
        } else {
            list_dirty_body = true;
        }
        break;
    case TOUCH_LIST_EV_TAP:
        /* Lit for this frame, then whatever the row opens. */
        oled_st7796_draw_list(&tl, tls.scroll, arg, false, TOUCH_LIST_HEADER_H, ST7796_HEIGHT);
        ui_touch_list_tap(arg);
        ui_invalidate();
        break;
    case TOUCH_LIST_EV_BACK:
        ui_touch_list_back();
        ui_invalidate();
        break;
    case TOUCH_LIST_EV_LOCK_DOWN:
        /* The main menu's Cancel opens the lock screen, which locks once
         * Cancel has been held LOCK_HOLD_US: this finger is that hold. */
        list_lock_finger = true;
        post(BUTTON_CANCEL);
        break;
    case TOUCH_LIST_EV_SLIDER:
        ui_touch_list_slider(arg, false);
        break;
    case TOUCH_LIST_EV_SLIDER_DONE:
        ui_touch_list_slider(arg, true);
        break;
    default:
        break;
    }
}

/* After the samples of one pass: the momentum, then one redraw for all of
 * it, so a drag never queues frames behind the finger. */
static void list_service(void)
{
    if (mode != MODE_LIST) {
        list_animating = false;
        return;
    }
    if (touch_list_moving(&tls) && touch_list_tick(&tls, &tl, esp_timer_get_time())) {
        list_dirty_body = true;
    }
    list_animating = touch_list_moving(&tls);
    const bool bar = tls.dragging || list_animating;
    if (bar != list_bar_shown) list_dirty_body = true;
    if (list_dirty_all) {
        oled_st7796_draw_list(&tl, tls.scroll, tls.pressed, bar, 0, ST7796_HEIGHT);
    } else if (list_dirty_body) {
        oled_st7796_draw_list(&tl, tls.scroll, tls.pressed, bar, TOUCH_LIST_HEADER_H,
                              ST7796_HEIGHT);
    }
    list_bar_shown = bar;
    list_dirty_all = list_dirty_body = false;
}

/* --------------------------------------------------------- scan screen */

/* The preview's quarter turns, clockwise (scan-keys.h): ROTATE's alone,
 * the sensor is not touched by it. */
static int scan_quarter;

static OledScanView scan_view(void)
{
    const uint8_t o = camera_orientation(), d = touch_board_camera_orientation();
    return (OledScanView){.pressed = scan_key_down,
                          .zoom = camera_zoom_label(),
                          .mirrored = scan_keys_mirrored(o, d),
                          .upside_down = scan_keys_upside_down(o, d),
                          .quarter = scan_quarter};
}

static void scan_draw_key(int key)
{
    const OledScanView v = scan_view();
    oled_st7796_draw_scan_key(&v, key);
}

static void scan_note_shown(const OledScanView *v)
{
    snprintf(scan_shown_zoom, sizeof scan_shown_zoom, "%s", v->zoom ? v->zoom : "");
    scan_shown_mirrored = v->mirrored;
}

static void scan_press(int key)
{
    switch (key) {
    case SCAN_KEY_ZOOM:
        post(BUTTON_ACCEPT);    /* ui.c steps the zoom and says if it failed */
        break;
    case SCAN_KEY_BACK:
        post(BUTTON_CANCEL);
        break;
    case SCAN_KEY_ROTATE:
        /* A quarter clockwise per press, as in a photo editor: the preview
           turns; the decoder reads a code at any angle anyway. */
        scan_quarter = scan_keys_quarter_next(scan_quarter);
        ESP_LOGI(TAG, "camera preview turned %d degrees", 90 * scan_quarter);
        scan_draw_key(SCAN_KEY_ROTATE);
        oled_st7796_draw_scan_live();
        break;
    case SCAN_KEY_MIRROR: {
        const uint8_t o = camera_orientation();
        const uint8_t n = scan_keys_mirror(o);
        camera_set_orientation(n);
        ESP_LOGI(TAG, "camera orientation %u -> %u%s", o, n,
                 scan_keys_mirrored(n, touch_board_camera_orientation()) ? " (mirrored)" : "");
        scan_draw_key(SCAN_KEY_MIRROR);
        scan_note_shown(&(OledScanView){.zoom = camera_zoom_label(),
                                        .mirrored = scan_keys_mirrored(
                                            n, touch_board_camera_orientation())});
        ui_invalidate();
        break;
    }
    default:
        break;
    }
}

static void scan_sample(const Sample *s)
{
    if (s->down) {
        if (touch_ui_ignoring(&t)) return;
        const int key = scan_keys_hit(s->x, s->y);
        if (key != scan_key_down) {
            const int old = scan_key_down;
            scan_key_down = key;
            if (old >= 0) scan_draw_key(old);
            if (key >= 0) scan_draw_key(key);
        }
        return;
    }
    if (scan_key_down >= 0) {
        const int key = scan_key_down;
        scan_key_down = -1;
        scan_draw_key(key);
        scan_press(key);
    }
}

/* -------------------------------------------------------- text screens */

static void text_sample(const Sample *s)
{
    TouchScreen snap = snapshot();
    TouchEvents e = {.n = 0};
    /* The splash is a picture with no rows and no buttons: any tap that
     * is not a leftover from the last screen dismisses it (OK). */
    const bool boot = ui_get_screen() == SCREEN_BOOT;
    if (boot && s->down && !t.down) boot_tap_down = true;
    const bool ignoring = touch_ui_ignoring(&t);
    touch_ui_sample(&t, &snap, s->down, s->x, s->y, s->t, &e);
    if (s->down && touch_ui_ignoring(&t)) boot_tap_down = false;
    if (boot) {
        if (!s->down && boot_tap_down && !ignoring) post(BUTTON_ACCEPT);
        if (!s->down) boot_tap_down = false;
        return;
    }
    post_all(&e);
}

static void hold_feedback(void)
{
    const int64_t now = esp_timer_get_time();
    const TouchHoldTarget ht = mode == MODE_TEXT ? touch_ui_hold_target(&t, now) : TOUCH_HOLD_NONE;
    const int pm = ht == TOUCH_HOLD_NONE ? -1 : touch_ui_hold_progress(&t, now) / 25 * 25;
    if (ht != shown_hold || pm != shown_permille) {
        oled_st7796_set_hold(ht, pm < 0 ? 0 : pm);
        if (mode == MODE_TEXT) oled_st7796_flush_hold();
        shown_hold = ht;
        shown_permille = pm;
    }
}

/* The spark's next step, or its end: a touch or another screen ends it at
 * once, so it never holds anything up (as touchdemo's spark_service()). */
static void spark_service(void)
{
    if (!spark_active) return;
    int step = (int)((esp_timer_get_time() - spark_at) / (LOOK_SPARK_STEP_MS * 1000));
    const bool menu = ui_get_screen() == SCREEN_MAIN_MENU && mode == MODE_TEXT;
    if (t.down || !menu || step >= LOOK_SPARK_STEPS) step = -1;
    if (step == spark_shown) return;
    oled_st7796_set_spark(step);
    if (menu) oled_st7796_flush_spark();
    spark_shown = step;
    if (step < 0) spark_active = false;
}

/* The Back key, on the UI task: a list goes back as its "<" would (the
 * main menu, which has none, opens the lock screen, which locks while the
 * key is held, as the padlock does); anything else gets Cancel. */
static void back_key_service(void)
{
    if (!back_key_pressed) return;
    back_key_pressed = false;
    ESP_LOGI(TAG, "back key");
    if (mode == MODE_LIST && !tl.root) {
        ui_touch_list_back();
        ui_invalidate();
    } else {
        post(BUTTON_CANCEL);
    }
}

void touch_board_service(void)
{
    poke_pending = false;
    back_key_service();
    Sample s;
    while (xQueueReceive(sample_queue, &s, 0) == pdTRUE) {
        if (!s.down) list_lock_finger = false;
        if (mode == MODE_TEXT) {
            text_sample(&s);
            continue;
        }
        /* Fed to touch_ui too, for its guards: a touch that began on the
         * previous screen, or inside the settle time, is ignored. */
        TouchScreen snap = snapshot();
        TouchEvents ignored = {.n = 0};
        touch_ui_sample(&t, &snap, s.down, s.x, s.y, s.t, &ignored);
        if (mode == MODE_PIN) pad_sample(&s);
        else if (mode == MODE_SCAN) scan_sample(&s);
        else if (mode == MODE_LIST) list_sample(&s);
        else seed_sample(&s);
    }
    hold_feedback();
    spark_service();
    list_service();
}

/* ------------------------------------------------------------- flush */

void touch_board_flush(bool overlay)
{
    const int screen = (int)ui_get_screen();
    char title[22] = "";
    Mode m = MODE_TEXT;
    if (!overlay && ui_touch_pin_screen(title)) m = MODE_PIN;
    else if (!overlay && ui_touch_seed_screen(title)) m = MODE_SEED;
    else if (!overlay && screen == SCREEN_SCAN && LEEK_HAS_CAMERA) m = MODE_SCAN;
    static TouchList next;
    if (m == MODE_TEXT && !overlay && ui_touch_list(&next)) m = MODE_LIST;

    bool changed = screen != last_screen || m != mode;
    const int64_t now = esp_timer_get_time();

    if (m == MODE_PIN) {
        if (changed || pad_new_entry || strcmp(title, pad_title) != 0) {
            /* A fresh layout for every entry, from the TRNG through the
             * entropy gate (random_buffer, src/rand_esp32.c). */
            pin_pad_begin(&pad, PIN_MIN_LENGTH, PIN_MAX_LENGTH, random_buffer);
            snprintf(pad_title, sizeof pad_title, "%s", title);
            pad_new_entry = false;
            changed = true;
        }
        mode = m;
        pad_key = -1;
        pad_draw(-1, 0, ST7796_HEIGHT);
    } else if (m == MODE_SEED) {
        if (changed || seed_new_flow) {
            seed_flow_begin(&seed);
            seed_new_flow = false;
            changed = true;
        }
        mode = m;
        oled_st7796_draw_seed_flow(&seed, seed_flow_hold_progress(&seed, now), 0, ST7796_HEIGHT);
        seed.dirty_y0 = seed.dirty_y1 = 0;
    } else if (m == MODE_LIST) {
        if (mode == MODE_PIN) {
            pin_pad_wipe(&pad);
            pad_new_entry = true;
        } else if (mode == MODE_SEED) {
            seed_flow_wipe(&seed);
            seed_new_flow = true;
        }
        if (changed) {
            oled_st7796_set_hold(TOUCH_HOLD_NONE, 0);
            shown_hold = TOUCH_HOLD_NONE;
            shown_permille = -1;
        }
        const bool same_list = mode == MODE_LIST && next.id == tl.id;
        const int old_id = mode == MODE_LIST ? tl.id : -1;
        mode = m;
        tl = next;
        if (same_list) {
            touch_list_clamp(&tls, &tl);
        } else {
            /* Settings keeps its place while a picker is open over it. */
            const int keep = old_id == 20 ? tls.scroll : -1;
            const bool from_picker = old_id >= 30 && old_id < 40;
            touch_list_reset(&tls);
            if (keep >= 0) settings_scroll = keep;
            if (tl.id == 20 && from_picker) {
                tls.scroll = settings_scroll;
                touch_list_clamp(&tls, &tl);
            }
        }
        oled_st7796_draw_list(&tl, tls.scroll, TOUCH_LIST_HIT_NONE, false, 0, ST7796_HEIGHT);
        list_bar_shown = false;
    } else if (m == MODE_SCAN) {
        if (mode == MODE_PIN) {
            pin_pad_wipe(&pad);
            pad_new_entry = true;
        } else if (mode == MODE_SEED) {
            seed_flow_wipe(&seed);
            seed_new_flow = true;
        }
        mode = m;
        if (changed) {
            oled_st7796_set_hold(TOUCH_HOLD_NONE, 0);
            shown_hold = TOUCH_HOLD_NONE;
            shown_permille = -1;
            scan_key_down = -1;
            const OledScanView v = scan_view();
            oled_st7796_draw_scan(&v);
            scan_note_shown(&v);
        } else {
            /* A camera frame: the picture and the lines; a button only if
               what it says changed (the zoom stepped, or fell back). */
            const OledScanView v = scan_view();
            if (strcmp(v.zoom ? v.zoom : "", scan_shown_zoom) != 0) {
                oled_st7796_draw_scan_key(&v, SCAN_KEY_ZOOM);
            }
            if (v.mirrored != scan_shown_mirrored) {
                oled_st7796_draw_scan_key(&v, SCAN_KEY_MIRROR);
            }
            scan_note_shown(&v);
            oled_st7796_draw_scan_live();
        }
    } else {
        if (mode == MODE_PIN) {
            pin_pad_wipe(&pad);
            pad_new_entry = true;
        } else if (mode == MODE_SEED) {
            seed_flow_wipe(&seed);
            seed_new_flow = true;
        }
        mode = m;
        if (changed) {
            oled_st7796_set_hold(TOUCH_HOLD_NONE, 0);
            shown_hold = TOUCH_HOLD_NONE;
            shown_permille = -1;
        }
        if (changed && screen == SCREEN_MAIN_MENU && last_screen == SCREEN_PIN_UNLOCK &&
            pin_is_unlocked()) {
            /* Unlocked: the menu's padlock opens in the key spark, stepped
             * by spark_service() on the touch task's wake-ups. */
            spark_at = now;
            spark_shown = 0;
            oled_st7796_set_spark(0);
            spark_active = true;
        }
        if (!changed && screen == SCREEN_LOCK_HOLD) {
            /* Only the big padlock moves: 128 rows instead of 320. */
            oled_st7796_flush_lock_hold();
        } else {
            oled_flush();
        }
    }

    last_screen = screen;
    if (changed) touch_ui_screen_changed(&t, esp_timer_get_time());

    if (mode == MODE_TEXT) {
        TouchScreen snap = snapshot();
        TouchEvents e = {.n = 0};
        touch_ui_on_frame(&t, &snap, esp_timer_get_time(), &e);
        post_all(&e);   /* handled on the next turn of ui_task() */
    }
}

/* ------------------------------------------------- the touch task */

static void touch_task(void *arg)
{
    (void)arg;
    bool delivered_down = false;   /* the last sample the UI got was "down" */
    int key_poll = 0;
    TickType_t wake = xTaskGetTickCount();
    for (;;) {
        vTaskDelayUntil(&wake, pdMS_TO_TICKS(POLL_MS));
        if (++key_poll >= BACK_KEY_EVERY) {
            key_poll = 0;
            const bool k = touch_board_back_key();
            if (k && !back_key_down) {
                back_key_pressed = true;
                if (!poke_pending) {
                    poke_pending = true;
                    const button_event_t e = {.id = BUTTON_NONE, .timestamp = esp_timer_get_time()};
                    if (xQueueSend(button_queue, &e, 0) != pdTRUE) poke_pending = false;
                }
            }
            back_key_down = k;
        }
        int x = 0, y = 0;
        const bool down = touch_read(&x, &y);
        if (!down && !delivered_down) {
            /* Idle: nothing to say, unless the spark wants its next step. */
            if ((spark_active || list_animating) && !poke_pending) {
                poke_pending = true;
                const button_event_t e = {.id = BUTTON_NONE, .timestamp = esp_timer_get_time()};
                if (xQueueSend(button_queue, &e, 0) != pdTRUE) poke_pending = false;
            }
            continue;
        }
        const Sample s = {.down = down, .x = (int16_t)x, .y = (int16_t)y,
                          .t = esp_timer_get_time()};
        if (xQueueSend(sample_queue, &s, 0) != pdTRUE) {
            /* The UI is busy (a key derivation). Moves are dropped; a lift
             * is retried next poll, so no gesture is left hanging. */
            continue;
        }
        delivered_down = down;
        if (!poke_pending) {
            poke_pending = true;
            const button_event_t e = {.id = BUTTON_NONE, .timestamp = s.t};
            if (xQueueSend(button_queue, &e, 0) != pdTRUE) poke_pending = false;
        }
    }
}

/* ------------------------------------------------------------ button.h */

static bool panel_probed, panel_ok;

bool touch_board_probe(void)
{
    if (!panel_probed) {
        bus_lock();
        panel_ok = touch_ft6336_init();
        bus_unlock();
        panel_probed = true;
    }
    return panel_ok;
}

bool touch_board_touched(void)
{
    int x, y;
    return panel_ok && touch_read(&x, &y);
}

esp_err_t button_init(void)
{
    button_queue = xQueueCreate(BUTTON_QUEUE_LEN, sizeof(button_event_t));
    sample_queue = xQueueCreate(SAMPLE_QUEUE_LEN, sizeof(Sample));
    if (!button_queue || !sample_queue) return ESP_ERR_NO_MEM;
    touch_ui_init(&t, ST7796_WIDTH, ST7796_HEIGHT);
    oled_st7796_set_qr_keys(ui_touch_qr_keys);
    if (!touch_board_probe()) {
        /* Carry on: the protocol still answers, and nothing can be
         * approved without a touch anyway. */
        ESP_LOGE(TAG, "FT6336 touch panel not found on I2C1");
    }
    if (xTaskCreate(touch_task, "touch", TOUCH_TASK_STACK, NULL, 6, NULL) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

void button_drain(void)
{
    if (!button_queue) return;
    /* Presses made during a long operation are not replayed, and the touch
     * in progress is ignored until it is lifted. */
    xQueueReset(button_queue);
    xQueueReset(sample_queue);
    poke_pending = false;
    touch_ui_screen_changed(&t, esp_timer_get_time());
    pad_key = -1;
}

QueueHandle_t button_get_queue(void)
{
    return button_queue;
}

bool button_is_pressed(button_id_t id)
{
    /* Only Cancel can be "held": the padlock under the finger, on a text
     * screen's title row or on a list's header. */
    return id == BUTTON_CANCEL &&
           (touch_ui_cancel_held(&t) || list_lock_finger || back_key_down);
}

static bool knob_reversed;
void button_set_knob_reversed(bool reversed) { knob_reversed = reversed; }
bool button_knob_reversed(void) { return knob_reversed; }

const char *button_get_name(button_id_t id)
{
    switch (id) {
    case BUTTON_K1: return "K1";
    case BUTTON_K2: return "K2";
    case BUTTON_K3: return "K3";
    case BUTTON_K4: return "K4";
    default: return "NONE";
    }
}

const char *button_get_action_name(button_id_t id)
{
    switch (id) {
    case BUTTON_UP: return "UP";
    case BUTTON_DOWN: return "DOWN";
    case BUTTON_CANCEL: return "CANCEL";
    case BUTTON_ACCEPT: return "ACCEPT";
    default: return "NONE";
    }
}
