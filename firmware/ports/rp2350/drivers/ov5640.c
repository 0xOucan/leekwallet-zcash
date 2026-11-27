/* OV5640 over SCCB on I2C1: see ov5640.h. */
#include "ov5640.h"

#include "board.h"
#include "hardware/gpio.h"
#include "hardware/i2c.h"
#include "pico/stdlib.h"

#define SCCB_I2C        i2c1
#define SCCB_HZ         (400 * 1000)
#define SCCB_TIMEOUT_US 5000

static uint8_t cur_orientation;
static bool    cur_binning = true;

/* Nine clocks and a STOP: a slave that a reset caught mid-reply lets go of
   SDA. Only when SDA is actually held, so a healthy shared bus (the touch
   panel is on it) is never disturbed. */
static void bus_recover(void)
{
    if (gpio_get(PIN_I2C_SDA)) {
        return;
    }
    gpio_init(PIN_I2C_SDA);
    gpio_init(PIN_I2C_SCL);
    gpio_pull_up(PIN_I2C_SDA);
    gpio_pull_up(PIN_I2C_SCL);
    gpio_set_dir(PIN_I2C_SDA, GPIO_IN);
    gpio_put(PIN_I2C_SCL, 0);
    for (int i = 0; i < 9 && !gpio_get(PIN_I2C_SDA); i++) {
        gpio_set_dir(PIN_I2C_SCL, GPIO_OUT);   /* low */
        sleep_us(5);
        gpio_set_dir(PIN_I2C_SCL, GPIO_IN);    /* released: high */
        sleep_us(5);
    }
    gpio_put(PIN_I2C_SDA, 0);
    gpio_set_dir(PIN_I2C_SDA, GPIO_OUT);       /* SDA low while SCL high */
    sleep_us(5);
    gpio_set_dir(PIN_I2C_SDA, GPIO_IN);        /* then high: STOP */
    sleep_us(5);
    gpio_set_function(PIN_I2C_SDA, GPIO_FUNC_I2C);
    gpio_set_function(PIN_I2C_SCL, GPIO_FUNC_I2C);
}

void ov5640_bus_init(void)
{
    bus_recover();
    if ((i2c_get_hw(SCCB_I2C)->enable & 1u) == 0) {
        i2c_init(SCCB_I2C, SCCB_HZ);
        gpio_set_function(PIN_I2C_SDA, GPIO_FUNC_I2C);
        gpio_set_function(PIN_I2C_SCL, GPIO_FUNC_I2C);
        gpio_pull_up(PIN_I2C_SDA);
        gpio_pull_up(PIN_I2C_SCL);
    }
}

bool ov5640_write(uint16_t reg, uint8_t val)
{
    const uint8_t b[3] = {(uint8_t)(reg >> 8), (uint8_t)reg, val};
    return i2c_write_timeout_us(SCCB_I2C, OV5640_SCCB_ADDR, b, 3, false, SCCB_TIMEOUT_US) == 3;
}

int ov5640_read(uint16_t reg)
{
    const uint8_t a[2] = {(uint8_t)(reg >> 8), (uint8_t)reg};
    uint8_t v = 0;
    /* SCCB: a STOP between the address and the read, not a repeated start. */
    if (i2c_write_timeout_us(SCCB_I2C, OV5640_SCCB_ADDR, a, 2, false, SCCB_TIMEOUT_US) != 2) {
        return -1;
    }
    if (i2c_read_timeout_us(SCCB_I2C, OV5640_SCCB_ADDR, &v, 1, false, SCCB_TIMEOUT_US) != 1) {
        return -1;
    }
    return v;
}

bool ov5640_set_reg(uint16_t reg, uint16_t mask, uint16_t val)
{
    if (mask > 0xFF) {
        const int hi = ov5640_read(reg), lo = ov5640_read((uint16_t)(reg + 1));
        if (hi < 0 || lo < 0) {
            return false;
        }
        const uint16_t old = (uint16_t)((hi << 8) | lo);
        const uint16_t v = (uint16_t)((old & ~mask) | (val & mask));
        return ov5640_write(reg, (uint8_t)(v >> 8)) &&
               ov5640_write((uint16_t)(reg + 1), (uint8_t)v);
    }
    if (mask == 0xFF) {
        return ov5640_write(reg, (uint8_t)val);
    }
    const int old = ov5640_read(reg);
    if (old < 0) {
        return false;
    }
    return ov5640_write(reg, (uint8_t)((old & ~mask) | (val & mask)));
}

static bool write_table(const Ov5640Reg *t)
{
    for (; t->reg != OV5640_REG_END; t++) {
        if (t->reg == OV5640_REG_DELAY) {
            sleep_ms(t->val);
            continue;
        }
        if (!ov5640_write(t->reg, (uint8_t)t->val)) {
            return false;
        }
    }
    return true;
}

uint16_t ov5640_read_id(void)
{
    const int h = ov5640_read(0x300A), l = ov5640_read(0x300B);
    if (h < 0 || l < 0) {
        return 0;
    }
    return (uint16_t)((h << 8) | l);
}

static bool image_opts(void)
{
    Ov5640ImageOpts o;
    ov5640_image_opts(cur_binning, (cur_orientation & 2) != 0, (cur_orientation & 1) != 0, &o);
    return ov5640_write(0x3820, o.reg3820) && ov5640_write(0x3821, o.reg3821) &&
           ov5640_write(0x4514, o.reg4514) && ov5640_write(0x4520, o.reg4520) &&
           ov5640_write(0x3814, o.reg3814) && ov5640_write(0x3815, o.reg3815);
}

bool ov5640_set_window(const CameraZoom *z)
{
    Ov5640Reg w[OV5640_WINDOW_WRITES];
    const size_t n = ov5640_window_regs(z, w, OV5640_WINDOW_WRITES);
    if (n == 0) {
        return false;
    }
    for (size_t i = 0; i + 1 < n; i++) {
        if (!ov5640_write(w[i].reg, (uint8_t)w[i].val)) {
            return false;
        }
    }
    if (!ov5640_set_reg(w[n - 1].reg, 0x20, w[n - 1].val)) {
        return false;
    }
    cur_binning = z->binning;
    return image_opts();
}

bool ov5640_set_orientation(uint8_t orientation)
{
    cur_orientation = (uint8_t)(orientation & 3u);
    return image_opts();
}

bool ov5640_set_ae_level(int level)
{
    uint8_t v[OV5640_AE_REGS];
    ov5640_ae_level_regs(level, v);
    for (int i = 0; i < OV5640_AE_REGS; i++) {
        if (!ov5640_write(OV5640_AE_REG_ADDR[i], v[i])) {
            return false;
        }
    }
    return true;
}

bool ov5640_init_y8(const CameraZoom *z, uint8_t orientation)
{
    cur_orientation = (uint8_t)(orientation & 3u);
    /* esp32-camera's order: reset() (100 ms, 0x82, 100 ms, the table, 100
       ms), set_framesize(), then set_pixformat(). */
    sleep_ms(100);
    if (!ov5640_write(0x3008, 0x82)) {
        return false;
    }
    sleep_ms(100);
    if (!write_table(OV5640_DEFAULT_REGS)) {
        return false;
    }
    sleep_ms(100);
    if (!ov5640_set_window(z) || !write_table(OV5640_PLL_QVGA) ||
        !write_table(OV5640_FMT_Y8)) {
        return false;
    }
    return true;
}

void ov5640_exposure(unsigned *lines, unsigned *gain_x10)
{
    *lines = 0;
    *gain_x10 = 0;
    const int e0 = ov5640_read(0x3500), e1 = ov5640_read(0x3501), e2 = ov5640_read(0x3502);
    const int g0 = ov5640_read(0x350A), g1 = ov5640_read(0x350B);
    if (e0 < 0 || e1 < 0 || e2 < 0 || g0 < 0 || g1 < 0) {
        return;
    }
    ov5640_exposure_decode((uint8_t)e0, (uint8_t)e1, (uint8_t)e2, (uint8_t)g0, (uint8_t)g1,
                           lines, gain_x10);
}
