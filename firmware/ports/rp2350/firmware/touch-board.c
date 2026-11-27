/*
 * The RP2350 touch board's input: button.h on the FT6336, through
 * touch-ui.c, and the native PIN pad and seed flow handed to ui.c through
 * its ui_touch_* hooks. See touch-board.h for who runs what.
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
#include "camera-rp2350.h"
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
#include "touch-ui.h"
#include "ui.h"

static const char *TAG = "touch";

#define BUTTON_QUEUE_LEN 32
#define SAMPLE_QUEUE_LEN 64
#define POLL_MS          10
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
        taskENTER_CRITICAL();
        if (!i2c_lock) i2c_lock = xSemaphoreCreateRecursiveMutexStatic(&i2c_lock_mem);
        taskEXIT_CRITICAL();
    }
    xSemaphoreTakeRecursive(i2c_lock, portMAX_DELAY);
}

static void bus_unlock(void)
{
    if (xTaskGetSchedulerState() == taskSCHEDULER_NOT_STARTED || !i2c_lock) return;
    xSemaphoreGiveRecursive(i2c_lock);
}

/* camera-rp2350.h's weak hooks. */
void camera_rp2350_bus_lock(void) { bus_lock(); }
void camera_rp2350_bus_unlock(void) { bus_unlock(); }

static bool touch_read(int *x, int *y)
{
    bus_lock();
    const bool down = touch_ft6336_read(x, y);
    bus_unlock();
    return down;
}
static volatile bool poke_pending;

/* ----------------------------------------------- UI task state, only */

typedef enum { MODE_TEXT, MODE_PIN, MODE_SEED, MODE_SCAN } Mode;

static TouchUi t;
static Mode mode = MODE_TEXT;
static int last_screen = -1;

static PinPad pad;
static char pad_title[22];
static bool pad_new_entry = true;
static int pad_key = -1;            /* the key under the finger, lit */

static SeedFlow seed;
static bool seed_new_flow = true;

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
    return (TouchScreen){.glyphs = oled_core_glyphs(),
                         .qr_shown = oled_core_last_qr(&inverted) != NULL,
                         .lock_icon = BOARD_LOCK_ICON};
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

/* --------------------------------------------------------- scan screen */

static OledScanView scan_view(void)
{
    const uint8_t o = camera_orientation(), d = camera_rp2350_default_orientation();
    return (OledScanView){.pressed = scan_key_down,
                          .zoom = camera_zoom_label(),
                          .mirrored = scan_keys_mirrored(o, d),
                          .upside_down = scan_keys_upside_down(o, d)};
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
    case SCAN_KEY_MIRROR: {
        const uint8_t o = camera_orientation();
        const uint8_t n = key == SCAN_KEY_ROTATE ? scan_keys_rotated(o) : scan_keys_mirror(o);
        camera_set_orientation(n);
        ESP_LOGI(TAG, "camera orientation %u -> %u%s", o, n,
                 scan_keys_mirrored(n, camera_rp2350_default_orientation()) ? " (mirrored)" : "");
        scan_draw_key(SCAN_KEY_MIRROR);
        scan_note_shown(&(OledScanView){.zoom = camera_zoom_label(),
                                        .mirrored = scan_keys_mirrored(
                                            n, camera_rp2350_default_orientation())});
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

void touch_board_service(void)
{
    poke_pending = false;
    Sample s;
    while (xQueueReceive(sample_queue, &s, 0) == pdTRUE) {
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
        else seed_sample(&s);
    }
    hold_feedback();
    spark_service();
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
    TickType_t wake = xTaskGetTickCount();
    for (;;) {
        vTaskDelayUntil(&wake, pdMS_TO_TICKS(POLL_MS));
        int x = 0, y = 0;
        const bool down = touch_read(&x, &y);
        if (!down && !delivered_down) {
            /* Idle: nothing to say, unless the spark wants its next step. */
            if (spark_active && !poke_pending) {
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
    /* Only Cancel can be "held": the padlock under the finger. */
    return id == BUTTON_CANCEL && touch_ui_cancel_held(&t);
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
