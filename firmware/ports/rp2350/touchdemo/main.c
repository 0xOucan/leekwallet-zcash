/*
 * LeekWallet RP2350 touch demo.
 *
 * A mock wallet drawn by the firmware's own screen code (oled-core.c and
 * panel-color.c at 480x320) and driven by its touch layer (touch-ui.c), so
 * the gestures can be tried on the glass before the wallet itself is ported.
 * Nothing here holds a key: the QR is a fixed string and "Sign" signs
 * nothing.
 *
 * Every gesture's events are printed over USB serial ("EV ...").
 */
#include <stdio.h>
#include <string.h>

#include "pico/stdlib.h"
#include "hardware/i2c.h"

#include "board.h"

#include "oled.h"
#include "oled-core.h"
#include "st7796.h"
#include "touch-ft6336.h"
#include "touch-ui.h"

typedef enum { S_MENU, S_SETTINGS, S_QR, S_SIGN, S_SIGNED, S_ABOUT } Screen;

static Screen screen = S_MENU;
static int menu_sel = 0;        /* index into menu_items */
static int set_sel = 0, set_top = 0;
static int sign_sel = 1;        /* 0 Approve, 1 Reject: start on the safe one */

static const char *const menu_items[] = {"Receive", "Sign a send", "Settings", "About"};
#define MENU_N 4
static const char *const set_items[] = {"Screen", "Language", "Auto lock", "PIN",
                                        "Camera", "QR speed", "Wipe", "Firmware"};
#define SET_N 8
#define SET_VISIBLE 5           /* rows 2..6 */

static void title(const char *t)
{
    oled_set_role(OLED_ROLE_ACCENT);
    oled_draw_string(0, 0, t);
    oled_set_role(OLED_ROLE_AUTO);
}

static void item(int page, bool selected, const char *text)
{
    char buf[22];
    snprintf(buf, sizeof buf, "%c %s", selected ? '>' : ' ', text);
    oled_draw_string((uint8_t)page, 0, buf);
}

static void draw(void)
{
    oled_clear();
    switch (screen) {
    case S_MENU:
        title("LeekWallet Zcash");
        for (int i = 0; i < MENU_N; i++) item(2 + i, i == menu_sel, menu_items[i]);
        oled_draw_string(7, 0, "X:LOCK  TURN  OK:SEL");
        break;
    case S_SETTINGS:
        title("Settings");
        for (int i = 0; i < SET_VISIBLE; i++) {
            const int k = set_top + i;
            if (k < SET_N) item(2 + i, k == set_sel, set_items[k]);
        }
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
        item(4, sign_sel == 0, "Approve");
        item(5, sign_sel == 1, "Reject");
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
        oled_draw_string(4, 0, "Tap rows, swipe,");
        oled_draw_string(5, 0, "swipe right = back");
        oled_draw_string(7, 0, "X:BACK");
        break;
    }
    oled_flush();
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

static void handle(button_id_t b)
{
    printf("EV %s on screen %d\n", ev_name(b), (int)screen);
    switch (screen) {
    case S_MENU:
        if (b == BUTTON_UP && menu_sel > 0) menu_sel--;
        else if (b == BUTTON_DOWN && menu_sel < MENU_N - 1) menu_sel++;
        else if (b == BUTTON_ACCEPT) {
            const Screen to[MENU_N] = {S_QR, S_SIGN, S_SETTINGS, S_ABOUT};
            screen = to[menu_sel];
            sign_sel = 1;
        }
        break;
    case S_SETTINGS:
        if (b == BUTTON_UP && set_sel > 0) set_sel--;
        else if (b == BUTTON_DOWN && set_sel < SET_N - 1) set_sel++;
        else if (b == BUTTON_CANCEL) screen = S_MENU;
        if (set_sel < set_top) set_top = set_sel;
        if (set_sel >= set_top + SET_VISIBLE) set_top = set_sel - SET_VISIBLE + 1;
        break;
    case S_QR:
        if (b == BUTTON_CANCEL || b == BUTTON_ACCEPT) screen = S_MENU;
        break;
    case S_SIGN:
        if (b == BUTTON_UP) sign_sel = 0;
        else if (b == BUTTON_DOWN) sign_sel = 1;
        else if (b == BUTTON_CANCEL) screen = S_MENU;
        else if (b == BUTTON_ACCEPT) screen = sign_sel == 0 ? S_SIGNED : S_MENU;
        break;
    case S_SIGNED:
    case S_ABOUT:
        if (b == BUTTON_CANCEL) screen = S_MENU;
        break;
    }
}

/* The PWR key belongs to the AXP2101 PMIC (I2C 0x34), not a GPIO. Its IRQ
 * status registers 0x48-0x4A are read here, never written, to learn which
 * bits a short and a long press set: the first step to locking from it. */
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
    const TouchScreen s = {.glyphs = oled_core_glyphs(), .qr_shown = screen == S_QR,
                           .lock_key = BOARD_HAS_LOCK_KEY};
    return s;
}

int main(void)
{
    stdio_init_all();
    oled_init();
    const bool touch = touch_ft6336_init();
    draw();
    uint8_t en[3] = {0};
    for (int i = 0; i < 3; i++) axp_read((uint8_t)(0x40 + i), &en[i]);
    printf("AXP irq-enable 40=%02x 41=%02x 42=%02x\n", en[0], en[1], en[2]);

    TouchUi t;
    touch_ui_init(&t, ST7796_WIDTH, ST7796_HEIGHT);
    absolute_time_t hello = make_timeout_time_ms(2000);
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
        if (down && !t.down) printf("TOUCH %d,%d\n", x, y);
        touch_ui_sample(&t, &s, down, x, y, now, &e);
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
        static int tick;
        if (++tick % 5 == 0) axp_poll();
        sleep_ms(10);
    }
}
