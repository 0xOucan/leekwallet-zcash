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
#include "seed-flow.h"
#include "st7796.h"

extern uint16_t fake_st7796_fb[ST7796_HEIGHT][ST7796_WIDTH];

static const char *out_dir = ".";
static int failures;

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

    if (failures) {
        fprintf(stderr, "%d check(s) failed\n", failures);
        return 1;
    }
    printf("look preview: all checks passed\n");
    return 0;
}
