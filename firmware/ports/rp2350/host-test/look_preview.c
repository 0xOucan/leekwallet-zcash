/*
 * The RP2350 touch board's look, on the host: the real backend
 * (oled-st7796.c, oled-core.c, panel-color.c) drawing the touch demo's key
 * screens into fake_st7796.c's frame, each written as a PPM, so the look can
 * be judged before anything is flashed.
 *
 *   make -C firmware/ports/rp2350/host-test preview OUT=<dir>
 *
 * It also checks what must hold whatever the look: the key spark never
 * reaches a protected screen, and the spark's last frame is gone again.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "look.h"
#include "oled-core.h"
#include "oled-st7796.h"
#include "oled.h"
#include "pin-pad.h"
#include "scan-keys.h"
#include "touch-list.h"
#include "seed-flow.h"
#include "seed-keys.h"
#include "st7796.h"

extern uint16_t fake_st7796_fb[ST7796_HEIGHT][ST7796_WIDTH];

static const char *out_dir = ".";
static int failures;

static void preview_receive_keys(const char **back, const char **ok, bool *steps)
{
    *back = "BACK";
    *ok = "TEXT";
    *steps = true;
}

static void save(const char *name)
{
    char path[512];
    snprintf(path, sizeof path, "%s/%s.ppm", out_dir, name);
    FILE *f = fopen(path, "wb");
    if (!f) {
        perror(path);
        exit(1);
    }
    fprintf(f, "P6\n%d %d\n255\n", ST7796_WIDTH, ST7796_HEIGHT);
    for (int y = 0; y < ST7796_HEIGHT; y++) {
        for (int x = 0; x < ST7796_WIDTH; x++) {
            const uint16_t c = fake_st7796_fb[y][x];
            const int r5 = c >> 11, g6 = (c >> 5) & 63, b5 = c & 31;
            const unsigned char px[3] = {(unsigned char)(r5 << 3 | r5 >> 2), (unsigned char)(g6 << 2 | g6 >> 4),
                                         (unsigned char)(b5 << 3 | b5 >> 2)};
            fwrite(px, 1, 3, f);
        }
    }
    fclose(f);
    printf("wrote %s\n", path);
}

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

/* The touch demo's screens (touchdemo/main.c), as it draws them. */
static const char *const menu_items[] = {"Receive", "Sign a send", "PIN pad", "Seed word",
                                         "Settings", "About"};
static const char *const set_items[] = {"Screen", "Language", "Auto lock", "PIN",
                                        "Camera", "QR speed", "Wipe", "Firmware"};

static void menu(int sel, int top)
{
    oled_clear();
    title("LeekWallet Zcash");
    for (int i = 0; i < 5; i++)
        if (top + i < 6) item(2 + i, top + i == sel, menu_items[top + i]);
    oled_set_scroll(top, 5, 6);
    oled_draw_string(7, 0, "X:LOCK  TURN  OK:SEL");
    oled_flush();
}

static void settings(int sel, int top)
{
    oled_clear();
    title("Settings");
    for (int i = 0; i < 5; i++)
        if (top + i < 8) item(2 + i, top + i == sel, set_items[top + i]);
    oled_set_scroll(top, 5, 8);
    oled_draw_string(7, 0, "X:BACK  TURN  OK:SEL");
    oled_flush();
}

static void sign(void)
{
    oled_clear();
    title("Sign this send?");
    oled_draw_string(2, 0, "To  utest1qz...k8f3");
    oled_set_role(OLED_ROLE_WARN);
    oled_draw_string(3, 0, "Amt 0.0010 TAZ");
    oled_set_role(OLED_ROLE_AUTO);
    oled_draw_string(5, 0, "Hold SIGN to sign");
    oled_draw_string(7, 0, "X:REJECT     OK:SIGN");
    oled_flush();
}

static void about(void)
{
    oled_clear();
    title("About");
    oled_draw_string(2, 0, "RP2350 Touch 3.5");
    oled_draw_string(3, 0, "Touch demo build");
    oled_draw_string(4, 0, "Tap rows; BACK and");
    oled_draw_string(5, 0, "OK are buttons");
    oled_draw_string(7, 0, "X:BACK");
    oled_flush();
}

static void signed_screen(void)
{
    oled_clear();
    oled_set_role(OLED_ROLE_OK);
    title("Signed (demo)");
    oled_set_role(OLED_ROLE_AUTO);
    oled_draw_string(3, 0, "Nothing was signed:");
    oled_draw_string(4, 0, "this is the demo.");
    oled_draw_string(7, 0, "X:BACK");
    oled_flush();
}

static uint32_t lcg = 12345;
static void fake_rng(uint8_t *buf, size_t len)
{
    for (size_t i = 0; i < len; i++) {
        lcg = lcg * 1103515245u + 12345u;
        buf[i] = (uint8_t)(lcg >> 16);
    }
}

static const LookBootLine BOOT[] = {
    {"Display", "OK", OLED_ROLE_OK},  {"Touch", "OK", OLED_ROLE_OK},
    {"RNG", "OK", OLED_ROLE_OK},      {"Flash*", "OK", OLED_ROLE_OK},
    {"Vault*", "OK", OLED_ROLE_OK},   {"Zcash*", "OK", OLED_ROLE_OK},
};
#define BOOT_N (int)(sizeof BOOT / sizeof BOOT[0])

static void check(bool ok, const char *what)
{
    if (!ok) {
        fprintf(stderr, "FAIL: %s\n", what);
        failures++;
    }
}

int main(int argc, char **argv)
{
    if (argc > 1) out_dir = argv[1];
    oled_init();

    oled_st7796_draw_boot(BOOT, BOOT_N, 3, 500, "* demo only");
    save("01-boot-mid");
    oled_st7796_draw_boot(BOOT, BOOT_N, BOOT_N, 1000, "* demo only");
    save("02-boot-done");

    menu(0, 0);
    save("03-menu");
    static uint16_t plain[ST7796_HEIGHT][ST7796_WIDTH];
    memcpy(plain, fake_st7796_fb, sizeof plain);
    for (int k = 0; k < LOOK_SPARK_STEPS; k++) {
        oled_st7796_set_spark(k);
        oled_st7796_flush_spark();
        char name[32];
        snprintf(name, sizeof name, "04-unlock-spark-%d", k);
        save(name);
    }
    oled_st7796_set_spark(-1);
    oled_st7796_flush_spark();
    check(memcmp(plain, fake_st7796_fb, sizeof plain) == 0, "the spark leaves nothing behind");

    menu(3, 1);
    save("05-menu-scrolled");
    settings(6, 3);
    save("06-settings");

    /* A protected screen with the spark still set: drawn exactly as without. */
    sign();
    memcpy(plain, fake_st7796_fb, sizeof plain);
    oled_st7796_set_spark(0);
    sign();
    check(memcmp(plain, fake_st7796_fb, sizeof plain) == 0, "no spark on a protected screen");
    oled_st7796_set_spark(-1);
    save("07-sign");
    oled_st7796_set_hold(TOUCH_HOLD_OK, 600);
    oled_st7796_flush_hold();
    save("08-sign-holding");
    oled_st7796_set_hold(TOUCH_HOLD_NONE, 0);

    /* The lock screen mid-hold, as ui.c draws it: the big padlock. */
    oled_clear();
    oled_draw_string_centered(0, "Lock device");
    oled_draw_string_centered(2, "Keep holding");
    oled_draw_string_centered(4, "[######      ]");
    oled_set_lock_hold(500);
    oled_draw_string_centered(6, "Let go to cancel");
    oled_flush();
    save("08b-lock-hold");

    signed_screen();
    save("09-signed");
    about();
    save("10-about");

    PinPad pad;
    pin_pad_begin(&pad, 4, PIN_PAD_MAX_LEN, fake_rng);
    char pin[PIN_PAD_MAX_LEN + 1];
    for (int k = 0; k < 3; k++) {
        int key = 0;
        while (!pin_pad_key_enabled(&pad, key) || pin_pad_key_label(&pad, key)[0] < '0' ||
               pin_pad_key_label(&pad, key)[0] > '9')
            key++;
        pin_pad_press(&pad, key, pin);
    }
    oled_st7796_draw_pin_pad(&pad, "Unlock", "Any 4-8", -1, 0, ST7796_HEIGHT);
    save("11-pin-unlock");

    SeedFlow seed;
    seed_flow_begin(&seed);
    oled_st7796_draw_seed_flow(&seed, -1, 0, ST7796_HEIGHT);
    save("12-seed-count");

    /* The seed keyboard with "ab" typed: letters dimmed past it, the words
       that start with it offered. */
    SeedKeys sk;
    seed_keys_reset(&sk);
    int word = -1;
    seed_keys_press(&sk, SEED_KEY_LETTER('a'), &word);
    seed_keys_press(&sk, SEED_KEY_LETTER('b'), &word);
    seed_keys_press(&sk, SEED_KEY_LETTER('o'), &word);
    oled_st7796_draw_seed_keys(&sk, "Word 3 of 12", -1, 0, ST7796_HEIGHT);
    save("12b-seed-keys");
    seed_keys_wipe(&sk);

    /* The review: twelve words (not a real seed: made-up indices), the
       checksum taken as good, IMPORT half held. */
    seed_flow_begin(&seed);
    seed.phase = SEED_FLOW_REVIEW;
    seed.count = 12;
    for (int i = 0; i < 12; i++) seed.words[i] = (uint16_t)(i * 157 + 3);
    seed.checksum_ok = true;
    seed.recheck[4] = true;
    oled_st7796_draw_seed_flow(&seed, 500, 0, ST7796_HEIGHT);
    save("12c-seed-review");
    seed_flow_wipe(&seed);

    /* The Scan screen: a made-up picture (a gradient with a code-like
       block), the two lines ui.c puts on rows 7 and 6, the buttons. */
    static uint8_t gray[SCAN_VIEW_SRC_W * SCAN_VIEW_SRC_H];
    for (int y = 0; y < SCAN_VIEW_SRC_H; y++) {
        for (int x = 0; x < SCAN_VIEW_SRC_W; x++) {
            int v = 60 + x / 2;
            if (x >= 60 && x < 140 && y >= 35 && y < 115) {
                v = (((x - 60) / 8 + (y - 35) / 8) % 3 == 0) ? 20 : 235;
            }
            gray[y * SCAN_VIEW_SRC_W + x] = (uint8_t)v;
        }
    }
    oled_clear();
    oled_show_panel_gray(gray, 60, 0, SCAN_VIEW_SRC_W, SCAN_VIEW_SRC_H);
    oled_set_role(OLED_ROLE_OK);
    oled_draw_string_centered(7, "33/56 parts");
    oled_set_role(OLED_ROLE_DIM);
    oled_draw_string_centered(6, "2x 6fps s:99 r:99");
    oled_set_role(OLED_ROLE_AUTO);
    OledScanView sv = {.pressed = -1, .zoom = "2x", .mirrored = false};
    check(oled_st7796_draw_scan(&sv) == ESP_OK, "scan screen drawn");
    save("13-scan");

    /* A frame's redraw touches the picture and the lines, never a button:
       the column right of SCAN_KEY_X on 480 px, the rows from SCAN_KEY_Y0
       down on a portrait panel. */
    static uint16_t keys_before[ST7796_HEIGHT][ST7796_WIDTH];
    memcpy(keys_before, fake_st7796_fb, sizeof keys_before);
    for (size_t i = 0; i < sizeof gray; i++) gray[i] = (uint8_t)(255 - gray[i]);
    check(oled_st7796_draw_scan_live() == ESP_OK, "scan live frame drawn");
    bool keys_same = true;
    for (int y = 0; y < ST7796_HEIGHT; y++)
        for (int x = 0; x < ST7796_WIDTH; x++) {
            const bool key_area = SCAN_KEY_COLS > 1 ? y >= SCAN_KEY_Y0 - SCAN_KEY_GAP / 2 : x >= SCAN_KEY_X;
            if (key_area && keys_before[y][x] != fake_st7796_fb[y][x]) keys_same = false;
        }
    check(keys_same, "a live frame leaves the buttons alone");
    check(fake_st7796_fb[SCAN_VIEW_Y + 5][SCAN_VIEW_X + 5] !=
              fake_st7796_fb[SCAN_VIEW_Y + 5][SCAN_VIEW_X + SCAN_VIEW_W - 5],
          "the picture is drawn");

    /* MIRROR on (amber), ROTATE under the finger. */
    sv.mirrored = true;
    sv.pressed = SCAN_KEY_ROTATE;
    oled_st7796_draw_scan_key(&sv, SCAN_KEY_MIRROR);
    oled_st7796_draw_scan_key(&sv, SCAN_KEY_ROTATE);
    save("14-scan-mirrored");
    {
        OledScanView rv = {.pressed = -1, .zoom = "2x", .quarter = 1};
        oled_st7796_draw_scan(&rv);
        save("22-scan-turned-90");
        rv.quarter = 0;
        oled_st7796_draw_scan(&rv);   /* back to upright for what follows */
    }

    /* Turned screens on glass: the step arrows between the footer's keys. */
    oled_clear();
    oled_draw_string(0, 0, "Review 2/4");
    oled_draw_string(2, 0, "To   utest1qz...k8f3");
    oled_draw_string(3, 0, "Amt  0.0010 TAZ");
    oled_draw_string(7, 0, "X:REJECT TURN OK:NEXT");
    oled_flush();
    save("20-review-pages");
    oled_clear();
    oled_draw_string(0, 0, "Temporary seed");
    oled_draw_string(2, 0, "Used for this session");
    oled_draw_string(3, 0, "only. Never stored.");
    oled_draw_string(7, 0, "X:BACK TURN:more   OK");
    oled_flush();
    save("21-temp-seed");

    /* Receive's QR on glass: BACK left of the code, the arrows and TEXT
       right of it (ui_touch_qr_keys()). */
    oled_st7796_set_qr_keys(preview_receive_keys);
    oled_clear();
    oled_draw_qrcode_at("tmZ1abcdefghijklmnopqrstuvwxyz0123", 3, 2);
    oled_flush();
    save("23-receive-qr");
    oled_st7796_set_qr_keys(NULL);

    /* The phone-style lists. */
    {
        TouchList l;
        memset(&l, 0, sizeof l);
        snprintf(l.title, sizeof l.title, "LeekWallet");
        l.root = l.lock = true;
        const char *menu_rows[] = {"Wallet Info", "Receive", "View key", "Scan", "Check address",
                                   "Temp Seed", "Settings"};
        for (int i = 0; i < 7; i++) {
            l.item[l.n].kind = TOUCH_ITEM_NAV;
            snprintf(l.item[l.n++].label, TOUCH_LIST_LABEL, "%s", menu_rows[i]);
        }
        check(oled_st7796_draw_list(&l, 0, 1, false, 0, ST7796_HEIGHT) == ESP_OK, "menu drawn");
        save("15-list-menu");

        memset(&l, 0, sizeof l);
        snprintf(l.title, sizeof l.title, "Settings");
        const struct { int kind; const char *label, *value; bool on, danger; } rows[] = {
            {TOUCH_ITEM_SECTION, "Wallet", "", false, false},
            {TOUCH_ITEM_NAV, "Show Seed", "", false, false},
            {TOUCH_ITEM_NAV, "Account", "#0", false, false},
            {TOUCH_ITEM_NAV, "Network", "Mainnet", false, false},
            {TOUCH_ITEM_SECTION, "Device", "", false, false},
            {TOUCH_ITEM_NAV, "Brightness", "100%", false, false},
            {TOUCH_ITEM_SWITCH, "True preview", "", true, false},
            {TOUCH_ITEM_NAV, "Auto-lock", "5 min", false, false},
            {TOUCH_ITEM_SWITCH, "Word blocks", "", false, false},
            {TOUCH_ITEM_SECTION, "Danger zone", "", false, false},
            {TOUCH_ITEM_NAV, "Wipe Device", "", false, true},
        };
        for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
            TouchItem *it = &l.item[l.n++];
            it->kind = (uint8_t)rows[i].kind;
            it->on = rows[i].on;
            it->danger = rows[i].danger;
            snprintf(it->label, sizeof it->label, "%s", rows[i].label);
            snprintf(it->value, sizeof it->value, "%s", rows[i].value);
        }
        oled_st7796_draw_list(&l, 0, TOUCH_LIST_HIT_NONE, false, 0, ST7796_HEIGHT);
        save("16-list-settings");
        oled_st7796_draw_list(&l, 180, TOUCH_LIST_HIT_NONE, true, 0, ST7796_HEIGHT);
        save("17-list-settings-scrolled");

        memset(&l, 0, sizeof l);
        snprintf(l.title, sizeof l.title, "Account");
        for (int i = 0; i < 10; i++) {
            l.item[l.n].kind = TOUCH_ITEM_CHOICE;
            l.item[l.n].on = i == 2;
            snprintf(l.item[l.n++].label, TOUCH_LIST_LABEL, "Account %d", i);
        }
        oled_st7796_draw_list(&l, 0, TOUCH_LIST_HIT_NONE, false, 0, ST7796_HEIGHT);
        save("18-list-account");

        memset(&l, 0, sizeof l);
        snprintf(l.title, sizeof l.title, "Brightness");
        l.n = 1;
        l.item[0].kind = TOUCH_ITEM_SLIDER;
        l.slider_max = 26;
        l.slider_value = 20;
        snprintf(l.slider_text, sizeof l.slider_text, "40%%");
        oled_st7796_draw_list(&l, 0, TOUCH_LIST_HIT_NONE, false, 0, ST7796_HEIGHT);
        save("19-list-brightness");
    }

    if (failures) {
        fprintf(stderr, "%d check(s) failed\n", failures);
        return 1;
    }
    printf("look preview: all checks passed\n");
    return 0;
}
