/*
 * LeekWallet RP2350 touch demo.
 *
 * A mock wallet drawn by the firmware's own screen code (oled-core.c and
 * panel-color.c at 480x320) and driven by its touch layer (touch-ui.c), so
 * the gestures can be tried on the glass before the wallet itself is ported.
 * Nothing here holds a key: the QR is a fixed string, "Sign" signs nothing,
 * the PIN pad checks nothing and the seed flow stores nothing.
 *
 * What it shows:
 *   - Main menu: a list longer than the screen (scrollbar), and LOCK as a
 *     padlock top right, held LOCK_HOLD_US (3 s) through a lock screen like
 *     ui.c's, where a big padlock fills green as the hold goes on;
 *   - Sign a send: OK must be held 1.5 s ("HOLD SIGN" fills);
 *   - PIN pad: the shuffled pad, its order drawn from the RP2350 TRNG through
 *     random_buffer() and the entropy gate (compat/src/trng.c), new for every
 *     entry;
 *   - Seed word: the touch seed flow (seed-flow.h): 12 or 24, the keyboard
 *     word by word (a suggestion moves on at once), the review with the
 *     checksum, a word tapped to fix it, IMPORT held 1.5 s;
 *   - Settings: a scrolling list.
 *
 * Events are printed over USB serial ("EV ..."), PIN pad taps as "PAD key"
 * with no key named, the seed flow only as "SEED import" / "SEED exit": the
 * pad's layout, the digits and the words never leave the board.
 */
#include <stdio.h>
#include <string.h>

#include "pico/stdlib.h"
#include "hardware/i2c.h"

#include "board.h"

#include "lock-hold.h"
#include "memzero.h"
#include "oled.h"
#include "oled-core.h"
#include "oled-st7796.h"
#include "pin-pad.h"
#include "rand.h"
#include "seed-flow.h"
#include "seed-keys.h"
#include "st7796.h"
#include "touch-ft6336.h"
#include "touch-ui.h"

typedef enum {
    S_MENU, S_SETTINGS, S_QR, S_SIGN, S_SIGNED, S_ABOUT,
    S_LOCK_HOLD, S_LOCKED, S_PIN, S_PIN_DONE, S_SEED, S_SEED_DONE,
} Screen;

static Screen screen = S_MENU;
static int menu_sel = 0, menu_top = 0;
static int set_sel = 0, set_top = 0;

static const char *const menu_items[] = {"Receive", "Sign a send", "PIN pad", "Seed word",
                                         "Settings", "About"};
#define MENU_N 6
#define MENU_VISIBLE 5          /* rows 2..6 */
static const char *const set_items[] = {"Screen", "Language", "Auto lock", "PIN",
                                        "Camera", "QR speed", "Wipe", "Firmware"};
#define SET_N 8
#define SET_VISIBLE 5

/* The widgets' state. */
static PinPad pad;
static bool pad_unlock;          /* the pad is the unlock after a lock */
static SeedFlow seed;
static int64_t lock_hold_at;

static TouchUi t;

static void title(const char *s)
{
    oled_set_role(OLED_ROLE_ACCENT);
    oled_draw_string(0, 0, s);
    oled_set_role(OLED_ROLE_AUTO);
}

static void item(int page, bool selected, const char *text)
{
    char buf[22];
    snprintf(buf, sizeof buf, "%c %s", selected ? '>' : ' ', text);
    oled_draw_string((uint8_t)page, 0, buf);
}

static bool is_widget(Screen s) { return s == S_PIN || s == S_SEED; }

static void draw_lock_hold(void)
{
    int64_t held = (int64_t)time_us_64() - lock_hold_at;
    if (held < 0) held = 0;
    int filled = (int)(held * 16 / LOCK_HOLD_US);
    if (filled > 16) filled = 16;
    char bar[19];
    bar[0] = '[';
    for (int i = 0; i < 16; i++) bar[i + 1] = i < filled ? '#' : ' ';
    bar[17] = ']';
    bar[18] = '\0';
    title("Lock device");
    oled_draw_string(2, 0, "Keep holding");
    oled_draw_string(4, 0, bar);
    oled_draw_string(6, 0, "Let go to cancel");
    oled_set_lock_hold((int)(held * 1000 / LOCK_HOLD_US));   /* the big padlock */
}

static Screen drawn = (Screen)-1;
static int widget_key = -1;      /* the widget key under the finger, lit */

static void draw(void)
{
    if (screen == S_PIN) {
        char status[22];
        snprintf(status, sizeof status, "%s", pad_unlock ? "Any 4-8" : "Demo: 4-8");
        oled_st7796_draw_pin_pad(&pad, pad_unlock ? "Unlock" : "Enter PIN", status, -1, 0, ST7796_HEIGHT);
    } else if (screen == S_SEED) {
        oled_st7796_draw_seed_flow(&seed, seed_flow_hold_progress(&seed, (int64_t)time_us_64()),
                                   0, ST7796_HEIGHT);
        seed.dirty_y0 = seed.dirty_y1 = 0;
    } else {
        oled_clear();
        switch (screen) {
        case S_MENU:
            title("LeekWallet Zcash");
            for (int i = 0; i < MENU_VISIBLE; i++) {
                const int k = menu_top + i;
                if (k < MENU_N) item(2 + i, k == menu_sel, menu_items[k]);
            }
            oled_set_scroll(menu_top, MENU_VISIBLE, MENU_N);
            oled_draw_string(7, 0, "X:LOCK  TURN  OK:SEL");
            break;
        case S_SETTINGS:
            title("Settings");
            for (int i = 0; i < SET_VISIBLE; i++) {
                const int k = set_top + i;
                if (k < SET_N) item(2 + i, k == set_sel, set_items[k]);
            }
            oled_set_scroll(set_top, SET_VISIBLE, SET_N);
            oled_draw_string(7, 0, "X:BACK  TURN  OK:SEL");
            break;
        case S_QR:
            oled_set_qr_caption("Receive (demo)");
            oled_draw_qrcode("utest1demo0nothing0to0see0here0this0is0the0rp2350"
                             "0touch0demo0qr0code0please0do0not0send0funds");
            break;
        case S_SIGN:
            title("Sign this send?");
            oled_draw_string(2, 0, "To  utest1qz...k8f3");
            oled_draw_string(3, 0, "Amt 0.0010 TAZ");
            oled_draw_string(5, 0, "Hold SIGN to sign");
            oled_draw_string(7, 0, "X:REJECT     OK:SIGN");
            break;
        case S_SIGNED:
            oled_set_role(OLED_ROLE_OK);
            title("Signed (demo)");
            oled_set_role(OLED_ROLE_AUTO);
            oled_draw_string(3, 0, "Nothing was signed:");
            oled_draw_string(4, 0, "this is the demo.");
            oled_draw_string(7, 0, "X:BACK");
            break;
        case S_ABOUT:
            title("About");
            oled_draw_string(2, 0, "RP2350 Touch 3.5");
            oled_draw_string(3, 0, "Touch demo build");
            oled_draw_string(4, 0, "Tap rows; BACK and");
            oled_draw_string(5, 0, "OK are buttons");
            oled_draw_string(7, 0, "X:BACK");
            break;
        case S_LOCK_HOLD:
            draw_lock_hold();
            break;
        case S_LOCKED:
            title("Locked (demo)");
            oled_draw_string(3, 0, "Tap OK to unlock");
            oled_draw_string(7, 0, "OK:UNLOCK");
            break;
        case S_PIN_DONE:
            oled_set_role(OLED_ROLE_OK);
            title("PIN taken");
            oled_set_role(OLED_ROLE_AUTO);
            oled_draw_string(3, 0, "Checked nothing,");
            oled_draw_string(4, 0, "and wiped it.");
            oled_draw_string(7, 0, "X:BACK");
            break;
        case S_SEED_DONE:
            oled_set_role(OLED_ROLE_OK);
            title("Imported (demo)");
            oled_set_role(OLED_ROLE_AUTO);
            oled_draw_string(3, 0, "Checksum good;");
            oled_draw_string(4, 0, "nothing was stored.");
            oled_draw_string(7, 0, "X:BACK");
            break;
        default:
            break;
        }
        oled_flush();
    }
    if (screen != drawn) {
        /* A different screen: the touch guards start over. */
        drawn = screen;
        widget_key = -1;
        touch_ui_screen_changed(&t, (int64_t)time_us_64());
    }
}

static const char *ev_name(button_id_t b)
{
    switch (b) {
    case BUTTON_UP: return "UP";
    case BUTTON_DOWN: return "DOWN";
    case BUTTON_CANCEL: return "CANCEL";
    case BUTTON_ACCEPT: return "ACCEPT";
    default: return "?";
    }
}

static void open_pin(bool unlock)
{
    /* A fresh layout for every entry, from the TRNG via the entropy gate. */
    pin_pad_begin(&pad, 4, PIN_PAD_MAX_LEN, random_buffer);
    pad_unlock = unlock;
    screen = S_PIN;
}

static void open_seed(void)
{
    seed_flow_begin(&seed);
    screen = S_SEED;
}

static void scroll_window(int sel, int *top, int visible)
{
    if (sel < *top) *top = sel;
    if (sel >= *top + visible) *top = sel - visible + 1;
}

static void handle(button_id_t b)
{
    printf("EV %s on screen %d\n", ev_name(b), (int)screen);
    switch (screen) {
    case S_MENU:
        if (b == BUTTON_UP && menu_sel > 0) menu_sel--;
        else if (b == BUTTON_DOWN && menu_sel < MENU_N - 1) menu_sel++;
        else if (b == BUTTON_CANCEL) {
            /* LOCK, held: as ui.c's SCREEN_LOCK_HOLD. */
            screen = S_LOCK_HOLD;
            lock_hold_at = (int64_t)time_us_64();
        } else if (b == BUTTON_ACCEPT) {
            switch (menu_sel) {
            case 0: screen = S_QR; break;
            case 1: screen = S_SIGN; break;
            case 2: open_pin(false); break;
            case 3: open_seed(); break;
            case 4: screen = S_SETTINGS; break;
            default: screen = S_ABOUT; break;
            }
        }
        scroll_window(menu_sel, &menu_top, MENU_VISIBLE);
        break;
    case S_SETTINGS:
        if (b == BUTTON_UP && set_sel > 0) set_sel--;
        else if (b == BUTTON_DOWN && set_sel < SET_N - 1) set_sel++;
        else if (b == BUTTON_CANCEL) screen = S_MENU;
        scroll_window(set_sel, &set_top, SET_VISIBLE);
        break;
    case S_QR:
        if (b == BUTTON_CANCEL || b == BUTTON_ACCEPT) screen = S_MENU;
        break;
    case S_SIGN:
        if (b == BUTTON_CANCEL) screen = S_MENU;
        else if (b == BUTTON_ACCEPT) screen = S_SIGNED;   /* only after the hold */
        break;
    case S_LOCK_HOLD:
        screen = S_MENU;   /* any other event abandons it, as in ui.c */
        break;
    case S_LOCKED:
        if (b == BUTTON_ACCEPT) open_pin(true);
        break;
    case S_SIGNED:
    case S_ABOUT:
    case S_PIN_DONE:
    case S_SEED_DONE:
        if (b == BUTTON_CANCEL) screen = S_MENU;
        break;
    default:
        break;
    }
}

/* ------------------------------------------------- the widgets' touches */

static void widget_redraw_key(int key, int lit)
{
    PinPadRect r;
    pin_pad_key_rect(key, &r);
    oled_st7796_draw_pin_pad(&pad, pad_unlock ? "Unlock" : "Enter PIN",
                             pad_unlock ? "Any 4-8" : "Demo: 4-8", lit, r.y, r.y + r.h);
}

static void widget_press(int key)
{
    char pin[PIN_PAD_MAX_LEN + 1];
    const PinPadAction a = pin_pad_press(&pad, key, pin);
    printf("PAD key\n");   /* never which key: the layout is secret */
    memzero(pin, sizeof pin);   /* the demo checks nothing */
    if (a == PIN_PAD_SUBMIT) screen = pad_unlock ? S_MENU : S_PIN_DONE;
    else if (a == PIN_PAD_CANCEL) screen = pad_unlock ? S_LOCKED : S_MENU;
    if (a != PIN_PAD_NONE) draw();
    else widget_redraw_key(key, -1);
}

/* The seed flow takes its touches whole (taps, the review's drag, the
 * IMPORT hold) and says which rows changed. */
static void seed_sample(bool down, int x, int y)
{
    if (down && touch_ui_ignoring(&t)) return;
    const int64_t now = (int64_t)time_us_64();
    const SeedFlowEvent e = seed_flow_touch(&seed, down, x, y, now);
    if (e == SEED_FLOW_IMPORT) {
        printf("SEED import\n");   /* never the words */
        seed_flow_wipe(&seed);       /* the wallet would hand them to ui_touch_seed_import() */
        screen = S_SEED_DONE;
        draw();
        return;
    }
    if (e == SEED_FLOW_CANCEL) {
        printf("SEED exit\n");
        screen = S_MENU;
        draw();
        return;
    }
    if (seed.dirty_y0 < seed.dirty_y1) {
        oled_st7796_draw_seed_flow(&seed, seed_flow_hold_progress(&seed, now), seed.dirty_y0, seed.dirty_y1);
        seed.dirty_y0 = seed.dirty_y1 = 0;
    }
}

/* One touch sample on the PIN pad: light the key under the finger, act
 * on lift if the finger is still on it. The touch guards come from touch-ui
 * (fed the same samples): nothing that began before the screen counts. */
static void widget_sample(bool down, int x, int y)
{
    if (down) {
        if (touch_ui_ignoring(&t)) return;
        const int key = pin_pad_hit(x, y);
        if (key != widget_key) {
            const int old = widget_key;
            widget_key = key;
            if (old >= 0) widget_redraw_key(old, -1);
            if (key >= 0) widget_redraw_key(key, key);
        }
        return;
    }
    if (widget_key >= 0) {
        const int key = widget_key;
        widget_key = -1;
        widget_press(key);
    }
}

/* ------------------------------------------------------------------ AXP */

/* The PWR key belongs to the AXP2101 PMIC (I2C 0x34), not a GPIO. Its IRQ
 * status registers 0x48-0x4A are read here, never written, to learn which
 * bits a short and a long press set. */
#define AXP_ADDR 0x34
static bool axp_read(uint8_t reg, uint8_t *v)
{
    if (i2c_write_blocking(i2c1, AXP_ADDR, &reg, 1, true) != 1) return false;
    return i2c_read_blocking(i2c1, AXP_ADDR, v, 1, false) == 1;
}

static void axp_poll(void)
{
    static uint8_t last[3];
    static bool have;
    uint8_t now[3];
    for (int i = 0; i < 3; i++) {
        if (!axp_read((uint8_t)(0x48 + i), &now[i])) return;
    }
    if (!have || memcmp(now, last, 3)) {
        printf("AXP irq 48=%02x 49=%02x 4a=%02x\n", now[0], now[1], now[2]);
        memcpy(last, now, 3);
        have = true;
    }
}

static TouchScreen snapshot(void)
{
    /* A widget screen is not a text screen: no rows, no footer, no hold. */
    const TouchScreen s = {.glyphs = is_widget(screen) ? NULL : oled_core_glyphs(),
                           .qr_shown = screen == S_QR || is_widget(screen),
                           .lock_icon = BOARD_LOCK_ICON};
    return s;
}

int main(void)
{
    stdio_init_all();
    oled_init();
    const bool touch = touch_ft6336_init();
    touch_ui_init(&t, ST7796_WIDTH, ST7796_HEIGHT);
    draw();
    uint8_t en[3] = {0};
    for (int i = 0; i < 3; i++) axp_read((uint8_t)(0x40 + i), &en[i]);
    printf("AXP irq-enable 40=%02x 41=%02x 42=%02x\n", en[0], en[1], en[2]);

    absolute_time_t hello = make_timeout_time_ms(2000);
    TouchHoldTarget shown_hold = TOUCH_HOLD_NONE;
    int shown_permille = -1;
    int64_t lock_drawn_at = 0;
    for (;;) {
        if (absolute_time_diff_us(hello, get_absolute_time()) >= 0) {
            printf("LEEKTOUCHDEMO touch=%s\n", touch ? "ok" : "MISSING");
            hello = make_timeout_time_ms(10000);
        }
        int x = 0, y = 0;
        const bool down = touch_ft6336_read(&x, &y);
        TouchScreen s = snapshot();
        TouchEvents e = {.n = 0};
        const int64_t now = (int64_t)time_us_64();
        const bool widget = is_widget(screen);
        touch_ui_sample(&t, &s, down, x, y, now, &e);
        if (screen == S_SEED) {
            seed_sample(down, x, y);
        } else if (widget) {
            widget_sample(down, x, y);
        } else {
            bool redraw = false;
            for (int i = 0; i < e.n; i++) { handle(e.ev[i]); redraw = true; }
            if (redraw) {
                draw();
                s = snapshot();
                TouchEvents f = {.n = 0};
                touch_ui_on_frame(&t, &s, (int64_t)time_us_64(), &f);
                for (int i = 0; i < f.n; i++) handle(f.ev[i]);
                if (f.n) draw();
            }
        }

        /* The lock screen, as ui.c's service_lock_hold(): the padlock held
         * is the Cancel key held. */
        if (screen == S_LOCK_HOLD) {
            const int64_t at = (int64_t)time_us_64();
            if (!touch_ui_cancel_held(&t)) {
                screen = S_MENU;
                draw();
            } else if (at - lock_hold_at >= LOCK_HOLD_US) {
                printf("LOCKED (demo)\n");
                screen = S_LOCKED;
                draw();
            } else if (at - lock_drawn_at > 40000) {
                /* Advance the big padlock: its rows only. */
                lock_drawn_at = at;
                oled_set_lock_hold((int)((at - lock_hold_at) * 1000 / LOCK_HOLD_US));
                oled_st7796_flush_lock_hold();
            }
        }

        /* Hold feedback: the OK button's bar, the padlock's fill. */
        const int64_t hn = (int64_t)time_us_64();
        const TouchHoldTarget ht = widget ? TOUCH_HOLD_NONE : touch_ui_hold_target(&t, hn);
        const int pm = ht == TOUCH_HOLD_NONE ? -1 : touch_ui_hold_progress(&t, hn) / 25 * 25;
        if (ht != shown_hold || pm != shown_permille) {
            oled_st7796_set_hold(ht, pm < 0 ? 0 : pm);
            if (!widget) oled_st7796_flush_hold();
            shown_hold = ht;
            shown_permille = pm;
        }

        static int tick;
        if (++tick % 5 == 0) axp_poll();
        sleep_ms(10);
    }
}
