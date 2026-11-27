/* See ov5640-regs.h. Values from esp32-camera sensors/ov5640.c and
   private_include/ov5640_settings.h (MIT, OpenMV / Espressif). */
#include "ov5640-regs.h"

const Ov5640Reg OV5640_DEFAULT_REGS[] = {
    {0x3008, 0x82},             /* software reset */
    {OV5640_REG_DELAY, 10},
    {0x3008, 0x42},             /* power down while loading */
    {0x3103, 0x13},             /* PLL */
    {0x3017, 0xff},             /* DVP outputs */
    {0x3018, 0xff},
    {0x302c, 0xc3},             /* drive capability */
    {0x4740, 0x21},             /* polarity */
    {0x4713, 0x02},
    {0x5001, 0x83},
    {0x3000, 0x20},             /* reset the MCU */
    {OV5640_REG_DELAY, 10},
    {0x3002, 0x1c},
    {0x3004, 0xff},             /* clocks */
    {0x3006, 0xc3},
    {0x5000, 0xa7},             /* ISP */
    {0x5001, 0xa3},
    {0x5003, 0x08},
    {0x370c, 0x02},
    {0x3634, 0x40},
    /* AEC/AGC */
    {0x3a02, 0x03}, {0x3a03, 0xd8}, {0x3a08, 0x01}, {0x3a09, 0x27},
    {0x3a0a, 0x00}, {0x3a0b, 0xf6}, {0x3a0d, 0x04}, {0x3a0e, 0x03},
    {0x3a0f, 0x30}, {0x3a10, 0x28}, {0x3a11, 0x60}, {0x3a13, 0x43},
    {0x3a14, 0x03}, {0x3a15, 0xd8}, {0x3a18, 0x00}, {0x3a19, 0xf8},
    {0x3a1b, 0x30}, {0x3a1e, 0x26}, {0x3a1f, 0x14},
    /* VCM */
    {0x3600, 0x08}, {0x3601, 0x33},
    /* 50/60 Hz */
    {0x3c01, 0xa4}, {0x3c04, 0x28}, {0x3c05, 0x98}, {0x3c06, 0x00},
    {0x3c07, 0x08}, {0x3c08, 0x00}, {0x3c09, 0x1c}, {0x3c0a, 0x9c},
    {0x3c0b, 0x40},
    {0x460c, 0x22},
    /* BLC */
    {0x4001, 0x02}, {0x4004, 0x02},
    /* AWB */
    {0x5180, 0xff}, {0x5181, 0xf2}, {0x5182, 0x00}, {0x5183, 0x14},
    {0x5184, 0x25}, {0x5185, 0x24}, {0x5186, 0x09}, {0x5187, 0x09},
    {0x5188, 0x09}, {0x5189, 0x75}, {0x518a, 0x54}, {0x518b, 0xe0},
    {0x518c, 0xb2}, {0x518d, 0x42}, {0x518e, 0x3d}, {0x518f, 0x56},
    {0x5190, 0x46}, {0x5191, 0xf8}, {0x5192, 0x04}, {0x5193, 0x70},
    {0x5194, 0xf0}, {0x5195, 0xf0}, {0x5196, 0x03}, {0x5197, 0x01},
    {0x5198, 0x04}, {0x5199, 0x12}, {0x519a, 0x04}, {0x519b, 0x00},
    {0x519c, 0x06}, {0x519d, 0x82}, {0x519e, 0x38},
    /* colour matrix */
    {0x5381, 0x1e}, {0x5382, 0x5b}, {0x5383, 0x08}, {0x5384, 0x0a},
    {0x5385, 0x7e}, {0x5386, 0x88}, {0x5387, 0x7c}, {0x5388, 0x6c},
    {0x5389, 0x10}, {0x538a, 0x01}, {0x538b, 0x98},
    /* CIP (sharpness, denoise) */
    {0x5300, 0x10}, {0x5301, 0x10}, {0x5302, 0x18}, {0x5303, 0x19},
    {0x5304, 0x10}, {0x5305, 0x10}, {0x5306, 0x08}, {0x5307, 0x16},
    {0x5308, 0x40}, {0x5309, 0x10}, {0x530a, 0x10}, {0x530b, 0x04},
    {0x530c, 0x06},
    /* gamma */
    {0x5480, 0x01}, {0x5481, 0x00}, {0x5482, 0x1e}, {0x5483, 0x3b},
    {0x5484, 0x58}, {0x5485, 0x66}, {0x5486, 0x71}, {0x5487, 0x7d},
    {0x5488, 0x83}, {0x5489, 0x8f}, {0x548a, 0x98}, {0x548b, 0xa6},
    {0x548c, 0xb8}, {0x548d, 0xca}, {0x548e, 0xd7}, {0x548f, 0xe3},
    {0x5490, 0x1d},
    /* SDE: brightness and contrast */
    {0x5580, 0x06}, {0x5583, 0x40}, {0x5584, 0x10}, {0x5586, 0x20},
    {0x5587, 0x00}, {0x5588, 0x00}, {0x5589, 0x10}, {0x558a, 0x00},
    {0x558b, 0xf8}, {0x501d, 0x40},
    {0x3008, 0x02},             /* power on */
    {0x3c00, 0x04},             /* 50 Hz; camera-rp2350.c sets the mains */
    {OV5640_REG_DELAY, 300},
    {OV5640_REG_END, 0x00},
};

const Ov5640Reg OV5640_FMT_Y8[] = {
    {0x501F, 0x00},             /* YUV422 path */
    {0x4300, 0x10},             /* Y8 */
    {OV5640_REG_END, 0x00},
};

const Ov5640Reg OV5640_PLL_QVGA[] = {
    {0x3039, 0x00},             /* PLL not bypassed */
    {0x3034, 0x1A},
    {0x3035, 0x11},             /* sys_div 1 */
    {0x3036, 0x08},             /* multiplier 8 */
    {0x3037, 0x01},             /* pre_div 1, no root 2x */
    {0x3108, 0x16},             /* pclk root div 1 (/2) */
    {0x3824, 0x04},             /* pclk div 4 */
    {0x460C, 0x22},             /* manual pclk */
    {0x3103, 0x13},
    {OV5640_REG_END, 0x00},
};

const uint16_t OV5640_AE_REG_ADDR[OV5640_AE_REGS] = {
    0x3A0F, 0x3A10, 0x3A1B, 0x3A1E, 0x3A11, 0x3A1F,
};

static size_t put16(Ov5640Reg *out, size_t n, uint16_t reg, uint16_t v)
{
    out[n++] = (Ov5640Reg){reg, (uint8_t)(v >> 8)};
    out[n++] = (Ov5640Reg){(uint16_t)(reg + 1), (uint8_t)(v & 0xFF)};
    return n;
}

size_t ov5640_window_regs(const CameraZoom *z, Ov5640Reg *out, size_t cap)
{
    if (z == 0 || out == 0 || cap < OV5640_WINDOW_WRITES) {
        return 0;
    }
    size_t n = 0;
    n = put16(out, n, 0x3800, z->sx);
    n = put16(out, n, 0x3802, z->sy);
    n = put16(out, n, 0x3804, z->ex);
    n = put16(out, n, 0x3806, z->ey);
    n = put16(out, n, 0x3810, z->ox);
    n = put16(out, n, 0x3812, z->oy);
    n = put16(out, n, 0x380C, z->tx);
    n = put16(out, n, 0x380E, z->ty);
    n = put16(out, n, 0x3808, z->ow);
    n = put16(out, n, 0x380A, z->oh);
    out[n++] = (Ov5640Reg){0x5001, (uint8_t)(z->scale ? 0x20 : 0x00)};
    return n;
}

void ov5640_image_opts(bool binning, bool vflip, bool hmirror, Ov5640ImageOpts *o)
{
    uint8_t r20 = 0, r21 = 0, test = 0;
    if (!binning) {
        r20 |= 0x40;
    } else {
        r20 |= 0x01;
        r21 |= 0x01;
        test |= 4;
    }
    if (vflip) {
        r20 |= 0x06;
        test |= 1;
    }
    if (hmirror) {
        r21 |= 0x06;
        test |= 2;
    }
    static const uint8_t R4514[8] = {0x88, 0x00, 0xbb, 0x00, 0xaa, 0xbb, 0xbb, 0xaa};
    o->reg3820 = r20;
    o->reg3821 = r21;
    o->reg4514 = R4514[test];
    o->reg4520 = binning ? 0x0b : 0x10;
    o->reg3814 = binning ? 0x31 : 0x11;
    o->reg3815 = binning ? 0x31 : 0x11;
}

void ov5640_ae_level_regs(int level, uint8_t out[OV5640_AE_REGS])
{
    if (level < -5) level = -5;
    if (level > 5) level = 5;
    const int target = ((level + 5) * 10) + 5;
    const int low = target * 23 / 25, high = target * 27 / 25;
    int fast_high = high << 1;
    const int fast_low = low >> 1;
    if (fast_high > 255) fast_high = 255;
    out[0] = (uint8_t)high;
    out[1] = (uint8_t)low;
    out[2] = (uint8_t)high;
    out[3] = (uint8_t)low;
    out[4] = (uint8_t)fast_high;
    out[5] = (uint8_t)fast_low;
}

uint32_t ov5640_pclk_hz(uint32_t xclk_hz)
{
    /* pre_div 1 -> /1, mult 8, sys_div 1, x2/5 (10-bit), root div /2, pclk /4 */
    const uint64_t vco = (uint64_t)xclk_hz * 8u;
    const uint64_t pll = vco * 2u / 5u;
    return (uint32_t)(pll / 2u / 4u);
}

void ov5640_exposure_decode(uint8_t e0, uint8_t e1, uint8_t e2, uint8_t g0, uint8_t g1,
                            unsigned *lines, unsigned *gain_x10)
{
    *lines = ((unsigned)(e0 & 0x0F) << 12) | ((unsigned)e1 << 4) | ((unsigned)e2 >> 4);
    *gain_x10 = ((((unsigned)(g0 & 0x03)) << 8) | (unsigned)g1) * 10u / 16u;
}

uint32_t dvp_xclk_div(uint32_t sys_hz, uint32_t want_hz)
{
    if (want_hz == 0) {
        return 2;
    }
    uint32_t div = (sys_hz + want_hz - 1) / want_hz;   /* ceil: not above want */
    if (div < 2) div = 2;
    if (div & 1u) div++;
    return div;
}

void dvp_subsample(const uint8_t *frame, uint16_t w, uint16_t h, uint8_t step, uint8_t *out)
{
    if (step == 0) step = 1;
    const uint16_t sw = (uint16_t)(w / step), sh = (uint16_t)(h / step);
    for (uint16_t y = 0; y < sh; y++) {
        const uint8_t *row = frame + (size_t)y * step * w;
        for (uint16_t x = 0; x < sw; x++) {
            *out++ = row[(size_t)x * step];
        }
    }
}

static int clampi(int v, int lo, int hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
}

void dvp_box_scale(int x0, int y0, int x1, int y1, uint8_t step, uint16_t sw, uint16_t sh,
                   int *ox0, int *oy0, int *ox1, int *oy1)
{
    if (step == 0) step = 1;
    int a = clampi(x0 / step, 0, sw), b = clampi((x1 + step - 1) / step, 0, sw);
    int c = clampi(y0 / step, 0, sh), d = clampi((y1 + step - 1) / step, 0, sh);
    if (b <= a && a < sw) b = a + 1;
    if (d <= c && c < sh) d = c + 1;
    *ox0 = a;
    *ox1 = b;
    *oy0 = c;
    *oy1 = d;
}
