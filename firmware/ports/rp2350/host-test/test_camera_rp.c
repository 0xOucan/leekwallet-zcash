/**
 * The RP2350 camera's pure parts (drivers/ov5640-regs.c): the register
 * values must be the ones esp32-camera writes on the S3 kit, whose tuning
 * (camera-tune.h, scan-autoexp.h) was measured against them, and the
 * capture arithmetic (XCLK divider, the exposure search's raw sample and
 * box) must land where the frame says.
 *
 *   make -C firmware/ports/rp2350/host-test test
 */
#include "ov5640-regs.h"

#include <stdio.h>
#include <string.h>

static int failures;
#define CHECK(c, ...) do { if (!(c)) { printf("  FAIL %s:%d: ", __FILE__, __LINE__); \
    printf(__VA_ARGS__); printf("\n"); failures++; } } while (0)

static int find(const Ov5640Reg *w, size_t n, uint16_t reg)
{
    for (size_t i = 0; i < n; i++) {
        if (w[i].reg == reg) return (int)w[i].val;
    }
    return -1;
}

static int find_table(const Ov5640Reg *t, uint16_t reg)
{
    int v = -1;
    for (; t->reg != OV5640_REG_END; t++) {
        if (t->reg == reg) v = t->val;   /* the last write wins */
    }
    return v;
}

static void test_window(void)
{
    /* 1x is esp32-camera's own QVGA: ratio_table[4:3], binned, offsets and
       HTS/VTS as set_framesize() writes them for 320x240. */
    Ov5640Reg w[OV5640_WINDOW_WRITES];
    CHECK(ov5640_window_regs(camera_tune_zoom(0), w, 3) == 0, "short buffer refused");
    const size_t n = ov5640_window_regs(camera_tune_zoom(0), w, OV5640_WINDOW_WRITES);
    CHECK(n == OV5640_WINDOW_WRITES, "21 writes, got %zu", n);
    const struct { uint16_t reg; int val; } want[] = {
        {0x3800, 0x00}, {0x3801, 0x00}, {0x3802, 0x00}, {0x3803, 0x00},
        {0x3804, 0x0A}, {0x3805, 0x3F}, {0x3806, 0x07}, {0x3807, 0x9F},   /* 2623, 1951 */
        {0x3808, 0x01}, {0x3809, 0x40}, {0x380A, 0x00}, {0x380B, 0xF0},   /* 320 x 240 */
        {0x380C, 0x08}, {0x380D, 0x0C}, {0x380E, 0x03}, {0x380F, 0xD8},   /* 2060, 984 */
        {0x3810, 0x00}, {0x3811, 0x10}, {0x3812, 0x00}, {0x3813, 0x08},   /* 16, 8 */
    };
    for (size_t i = 0; i < sizeof want / sizeof want[0]; i++) {
        CHECK(find(w, n, want[i].reg) == want[i].val, "reg 0x%04x = 0x%02x, got 0x%02x",
              want[i].reg, want[i].val, find(w, n, want[i].reg));
    }
    CHECK(w[n - 1].reg == 0x5001 && w[n - 1].val == 0x20, "scale bit last");

    /* 2x: the window camera-tune.h names, output still 320x240. */
    const size_t n2 = ov5640_window_regs(camera_tune_zoom(1), w, OV5640_WINDOW_WRITES);
    CHECK(n2 == OV5640_WINDOW_WRITES, "2x writes");
    CHECK(find(w, n2, 0x3800) == 0x02 && find(w, n2, 0x3801) == 0x80, "2x x start 640");
    CHECK(find(w, n2, 0x3804) == 0x07 && find(w, n2, 0x3805) == 0xBF, "2x x end 1983");
    CHECK(find(w, n2, 0x3809) == 0x40 && find(w, n2, 0x380B) == 0xF0, "2x output QVGA");
}

static void test_image_opts(void)
{
    Ov5640ImageOpts o;
    ov5640_image_opts(true, false, false, &o);
    CHECK(o.reg3820 == 0x01 && o.reg3821 == 0x01 && o.reg4514 == 0xaa, "binned, upright");
    CHECK(o.reg4520 == 0x0b && o.reg3814 == 0x31 && o.reg3815 == 0x31, "binned increments");
    ov5640_image_opts(true, true, false, &o);   /* the S3's orientation 2 */
    CHECK(o.reg3820 == 0x07 && o.reg3821 == 0x01 && o.reg4514 == 0xbb, "vflip");
    ov5640_image_opts(true, false, true, &o);
    CHECK(o.reg3820 == 0x01 && o.reg3821 == 0x07 && o.reg4514 == 0xbb, "hmirror");
    ov5640_image_opts(true, true, true, &o);
    CHECK(o.reg3820 == 0x07 && o.reg3821 == 0x07 && o.reg4514 == 0xaa, "both: a rotation");
    ov5640_image_opts(false, false, false, &o);
    CHECK(o.reg3820 == 0x40 && o.reg3821 == 0x00 && o.reg4514 == 0x88 && o.reg4520 == 0x10 &&
          o.reg3814 == 0x11, "unbinned");
}

static void test_ae(void)
{
    uint8_t v[OV5640_AE_REGS];
    /* bias -4 + offset 3 = -1: target 45 */
    ov5640_ae_level_regs(camera_tune_ae_level(-4, true, 3), v);
    CHECK(v[0] == 48 && v[1] == 41 && v[2] == 48 && v[3] == 41 && v[4] == 96 && v[5] == 20,
          "level -1: %u %u %u %u %u %u", v[0], v[1], v[2], v[3], v[4], v[5]);
    ov5640_ae_level_regs(5, v);   /* target 105 */
    CHECK(v[0] == 113 && v[1] == 96 && v[4] == 226 && v[5] == 48, "level 5");
    uint8_t c[OV5640_AE_REGS];
    ov5640_ae_level_regs(9, c);
    CHECK(memcmp(v, c, sizeof v) == 0, "clamped to 5");
    ov5640_ae_level_regs(-5, v);  /* target 5 */
    CHECK(v[0] == 5 && v[1] == 4 && v[4] == 10 && v[5] == 2, "level -5");
    CHECK(OV5640_AE_REG_ADDR[0] == 0x3A0F && OV5640_AE_REG_ADDR[5] == 0x3A1F, "AE addresses");
}

static void test_tables(void)
{
    CHECK(OV5640_DEFAULT_REGS[0].reg == 0x3008 && OV5640_DEFAULT_REGS[0].val == 0x82,
          "starts with the software reset");
    CHECK(find_table(OV5640_DEFAULT_REGS, 0x4740) == 0x21, "polarity the PIO expects");
    CHECK(find_table(OV5640_DEFAULT_REGS, 0x3008) == 0x02, "ends powered on");
    size_t n = 0, delay = 0;
    for (const Ov5640Reg *t = OV5640_DEFAULT_REGS; t->reg != OV5640_REG_END; t++, n++) {
        if (t->reg == OV5640_REG_DELAY) delay += t->val;
        else CHECK(t->val <= 0xFF, "a byte at 0x%04x", t->reg);
    }
    CHECK(n == 138 && delay == 320, "%zu entries, %zu ms of delays", n, delay);
    CHECK(find_table(OV5640_FMT_Y8, 0x4300) == 0x10 && find_table(OV5640_FMT_Y8, 0x501F) == 0,
          "Y8");
    CHECK(find_table(OV5640_PLL_QVGA, 0x3036) == 8 && find_table(OV5640_PLL_QVGA, 0x3035) == 0x11 &&
          find_table(OV5640_PLL_QVGA, 0x3824) == 4 && find_table(OV5640_PLL_QVGA, 0x3108) == 0x16,
          "the driver's QVGA PLL");
}

static void test_clocks(void)
{
    CHECK(ov5640_pclk_hz(20000000) == 8000000, "20 MHz XCLK: 8 MHz PCLK (the S3)");
    CHECK(ov5640_pclk_hz(18750000) == 7500000, "18.75 MHz XCLK: 7.5 MHz");
    CHECK(dvp_xclk_div(150000000, 20000000) == 8, "150/20 -> 8");
    CHECK(dvp_xclk_div(150000000, 25000000) == 6, "150/25 -> 6");
    CHECK(dvp_xclk_div(150000000, 24000000) == 8, "never above, always even");
    CHECK(dvp_xclk_div(150000000, 200000000) == 2, "at least 2");
    CHECK(dvp_xclk_div(150000000, 0) == 2, "0 is not a divide by zero");
    unsigned lines, gain;
    ov5640_exposure_decode(0x00, 0x06, 0x00, 0x00, 0x20, &lines, &gain);
    CHECK(lines == 96 && gain == 20, "96 lines, 2.0x: %u %u", lines, gain);
    ov5640_exposure_decode(0xFF, 0xFF, 0xF0, 0xFF, 0xFF, &lines, &gain);
    CHECK(lines == 0xFFFF && gain == 0x3FF * 10 / 16, "masks");
}

static void test_sample(void)
{
    uint8_t f[8 * 8], s[4];
    for (int i = 0; i < 64; i++) f[i] = (uint8_t)i;
    f[4 * 8 + 4] = 255;   /* a clipped pixel on the grid survives */
    dvp_subsample(f, 8, 8, 4, s);
    CHECK(s[0] == 0 && s[1] == 4 && s[2] == 32 && s[3] == 255, "%u %u %u %u", s[0], s[1], s[2], s[3]);

    int a, b, c, d;
    dvp_box_scale(0, 0, 320, 240, 4, 80, 60, &a, &c, &b, &d);
    CHECK(a == 0 && c == 0 && b == 80 && d == 60, "whole frame");
    dvp_box_scale(5, 5, 6, 6, 4, 80, 60, &a, &c, &b, &d);
    CHECK(a == 1 && c == 1 && b == 2 && d == 2, "one pixel is one sample");
    dvp_box_scale(100, 40, 101, 41, 4, 80, 60, &a, &c, &b, &d);
    CHECK(b > a && d > c, "never empty");
    dvp_box_scale(-20, -20, 400, 300, 4, 80, 60, &a, &c, &b, &d);
    CHECK(a == 0 && c == 0 && b == 80 && d == 60, "clamped");
}

int main(void)
{
    test_window();
    test_image_opts();
    test_ae();
    test_tables();
    test_clocks();
    test_sample();
    if (failures) {
        printf("test_camera_rp: %d FAILED\n", failures);
        return 1;
    }
    printf("test_camera_rp: all passed\n");
    return 0;
}
