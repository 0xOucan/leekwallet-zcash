/*
 * LeekWallet RP2350 bring-up probe 2.
 *
 * Checks the board's peripherals one by one and reports over USB serial:
 *   - I2C1 scan (expect 0x18 ES8311, 0x34 AXP2101, 0x38 FT6336, 0x3C OV5640,
 *     0x51 PCF85063, 0x6A/0x6B QMI8658);
 *   - ST7796 LCD: colour bars and a white frame (orientation check);
 *   - FT6336 touch: each touch is printed and drawn as a square;
 *   - PWR key on GP40: its level, printed on change.
 *
 * Reads and draws only. No flash writes, no OTP, no PMIC register writes.
 */
#include <stdio.h>
#include <string.h>
#include "pico/stdlib.h"
#include "pico/unique_id.h"
#include "hardware/i2c.h"
#include "hardware/spi.h"
#include "hardware/gpio.h"

#define I2C i2c1

/* ------------------------------------------------------------------ LCD */

/* The ST7796 needs DC set up before chip select falls and a minimum CS-high
 * time between frames (tens of ns). At 150 MHz two gpio_put calls are only a
 * few ns apart, so every edge gets an explicit gap. */
static inline void edge_gap(void) { busy_wait_at_least_cycles(40); }

static inline void cs_low(void)  { edge_gap(); gpio_put(LEEK_LCD_CS, 0); edge_gap(); }
static inline void cs_high(void) { edge_gap(); gpio_put(LEEK_LCD_CS, 1); edge_gap(); }

static void lcd_cmd(uint8_t c)
{
    gpio_put(LEEK_LCD_DC, 0);
    cs_low();
    spi_write_blocking(LEEK_LCD_SPI, &c, 1);
    cs_high();
}

/* Command parameters go one byte per chip-select frame. With all of a
 * command's parameters in one frame, this panel kept only single-byte
 * commands: the window (2A/2B) and gamma settings were ignored and every
 * write started at row 0. Pixel data (after 2C) streams in one frame. */
static void lcd_data(const uint8_t *d, size_t n)
{
    gpio_put(LEEK_LCD_DC, 1);
    for (size_t i = 0; i < n; i++) {
        cs_low();
        spi_write_blocking(LEEK_LCD_SPI, &d[i], 1);
        cs_high();
    }
}

static void lcd_cmd1(uint8_t c, uint8_t v) { lcd_cmd(c); lcd_data(&v, 1); }

static void lcd_window(uint16_t x0, uint16_t y0, uint16_t x1, uint16_t y1)
{
    uint8_t ca[4] = {x0 >> 8, x0 & 0xff, x1 >> 8, x1 & 0xff};
    uint8_t ra[4] = {y0 >> 8, y0 & 0xff, y1 >> 8, y1 & 0xff};
    lcd_cmd(0x2A); lcd_data(ca, 4);
    lcd_cmd(0x2B); lcd_data(ra, 4);
    lcd_cmd(0x2C);
}

static void lcd_fill(uint16_t x, uint16_t y, uint16_t w, uint16_t h, uint16_t rgb565)
{
    if (!w || !h) return;
    static uint8_t line[LEEK_LCD_W * 2];
    for (uint16_t i = 0; i < w; i++) { line[2 * i] = rgb565 >> 8; line[2 * i + 1] = rgb565 & 0xff; }
    lcd_window(x, y, x + w - 1, y + h - 1);
    gpio_put(LEEK_LCD_DC, 1);
    cs_low();
    for (uint16_t r = 0; r < h; r++) spi_write_blocking(LEEK_LCD_SPI, line, 2u * w);
    cs_high();
}

static void lcd_init(void)
{
    printf("LCD SPI %u Hz\n", spi_init(LEEK_LCD_SPI, 20 * 1000 * 1000));
    gpio_set_function(LEEK_LCD_SCK, GPIO_FUNC_SPI);
    gpio_set_function(LEEK_LCD_MOSI, GPIO_FUNC_SPI);
    const uint pins[] = {LEEK_LCD_DC, LEEK_LCD_CS, LEEK_LCD_RST, LEEK_LCD_BL};
    for (unsigned i = 0; i < 4; i++) { gpio_init(pins[i]); gpio_set_dir(pins[i], GPIO_OUT); }
    gpio_put(LEEK_LCD_CS, 1);
    gpio_put(LEEK_LCD_BL, 0);

    gpio_put(LEEK_LCD_RST, 1); sleep_ms(100);
    gpio_put(LEEK_LCD_RST, 0); sleep_ms(100);
    gpio_put(LEEK_LCD_RST, 1); sleep_ms(100);

    /* The panel's own power, VCOM and gamma settings, in the order this
     * board's vendor sequence uses (sleep out and MADCTL first). Without
     * them the first write landed and later ones did not. */
    lcd_cmd(0x11); sleep_ms(120);          /* sleep out */
    lcd_cmd1(0x36, 0x48);                  /* MADCTL: portrait, MX, BGR */
    lcd_cmd1(0x3A, 0x05);                  /* 16 bits per pixel */
    lcd_cmd1(0xF0, 0xC3);                  /* command set control: enable part 1 */
    lcd_cmd1(0xF0, 0x96);                  /* enable part 2 */
    lcd_cmd1(0xB4, 0x01);                  /* 1-dot inversion */
    lcd_cmd1(0xB7, 0xC6);                  /* entry mode */
    { const uint8_t d[] = {0x80, 0x45}; lcd_cmd(0xC0); lcd_data(d, 2); }
    lcd_cmd1(0xC1, 0x13);
    lcd_cmd1(0xC2, 0xA7);
    lcd_cmd1(0xC5, 0x0A);                  /* VCOM */
    { const uint8_t d[] = {0x40, 0x8A, 0x00, 0x00, 0x29, 0x19, 0xA5, 0x33};
      lcd_cmd(0xE8); lcd_data(d, sizeof d); }
    { const uint8_t d[] = {0xD0, 0x08, 0x0F, 0x06, 0x06, 0x33, 0x30, 0x33,
                           0x47, 0x17, 0x13, 0x13, 0x2B, 0x31};
      lcd_cmd(0xE0); lcd_data(d, sizeof d); }   /* positive gamma */
    { const uint8_t d[] = {0xD0, 0x0A, 0x11, 0x0B, 0x09, 0x07, 0x2F, 0x33,
                           0x47, 0x38, 0x15, 0x16, 0x2C, 0x32};
      lcd_cmd(0xE1); lcd_data(d, sizeof d); }   /* negative gamma */
    lcd_cmd1(0xF0, 0x3C);
    lcd_cmd1(0xF0, 0x69);
    sleep_ms(120);
    lcd_cmd(0x21);                         /* display inversion on (IPS) */
    lcd_cmd(0x29); sleep_ms(20);           /* display on */
    gpio_put(LEEK_LCD_BL, 1);
}

static void lcd_test_pattern(void)
{
    const uint16_t bars[] = {0xF800, 0x07E0, 0x001F, 0xFFFF, 0x0000, 0xFFE0};
    const uint16_t bh = LEEK_LCD_H / 6;
    for (unsigned i = 0; i < 6; i++) lcd_fill(0, i * bh, LEEK_LCD_W, bh, bars[i]);
    /* A white frame and a magenta corner mark the top-left. */
    lcd_fill(0, 0, LEEK_LCD_W, 3, 0xFFFF);
    lcd_fill(0, LEEK_LCD_H - 3, LEEK_LCD_W, 3, 0xFFFF);
    lcd_fill(0, 0, 3, LEEK_LCD_H, 0xFFFF);
    lcd_fill(LEEK_LCD_W - 3, 0, 3, LEEK_LCD_H, 0xFFFF);
    lcd_fill(0, 0, 40, 40, 0xF81F);
}

/* ---------------------------------------------------------------- touch */

static bool touch_read(uint16_t *x, uint16_t *y)
{
    uint8_t reg = 0x02, b[5];
    if (i2c_write_blocking(I2C, LEEK_TOUCH_ADDR, &reg, 1, true) != 1) return false;
    if (i2c_read_blocking(I2C, LEEK_TOUCH_ADDR, b, 5, false) != 5) return false;
    if ((b[0] & 0x0f) == 0) return false;
    *x = ((b[1] & 0x0f) << 8) | b[2];
    *y = ((b[3] & 0x0f) << 8) | b[4];
    return true;
}

/* ----------------------------------------------------------------- main */

int main(void)
{
    stdio_init_all();

    i2c_init(I2C, 100 * 1000);
    gpio_set_function(PICO_DEFAULT_I2C_SDA_PIN, GPIO_FUNC_I2C);
    gpio_set_function(PICO_DEFAULT_I2C_SCL_PIN, GPIO_FUNC_I2C);
    gpio_pull_up(PICO_DEFAULT_I2C_SDA_PIN);
    gpio_pull_up(PICO_DEFAULT_I2C_SCL_PIN);

    gpio_init(LEEK_TOUCH_RST); gpio_set_dir(LEEK_TOUCH_RST, GPIO_OUT);
    gpio_put(LEEK_TOUCH_RST, 0); sleep_ms(10);
    gpio_put(LEEK_TOUCH_RST, 1); sleep_ms(300);
    gpio_init(LEEK_TOUCH_INT); gpio_set_dir(LEEK_TOUCH_INT, GPIO_IN);

    gpio_init(LEEK_PWR_KEY); gpio_set_dir(LEEK_PWR_KEY, GPIO_IN);

    lcd_init();
    lcd_test_pattern();

    absolute_time_t next_scan = get_absolute_time();
    int last_key = -1;
    for (;;) {
        if (absolute_time_diff_us(next_scan, get_absolute_time()) >= 0) {
            next_scan = make_timeout_time_ms(5000);
            pico_unique_board_id_t id;
            pico_get_unique_board_id(&id);
            printf("LEEKPROBE2 id=");
            for (int i = 0; i < PICO_UNIQUE_BOARD_ID_SIZE_BYTES; i++) printf("%02x", id.id[i]);
            printf(" i2c:");
            for (int a = 0x08; a < 0x78; a++) {
                uint8_t d;
                if (i2c_read_timeout_us(I2C, a, &d, 1, false, 2000) >= 0) printf(" %02x", a);
            }
            printf(" pwrkey=%d\n", gpio_get(LEEK_PWR_KEY));
        }
        int key = gpio_get(LEEK_PWR_KEY);
        if (key != last_key) { printf("PWRKEY %d\n", key); last_key = key; }

        uint16_t x, y;
        if (touch_read(&x, &y)) {
            printf("TOUCH x=%u y=%u\n", x, y);
            if (x < LEEK_LCD_W - 8 && y < LEEK_LCD_H - 8) lcd_fill(x, y, 8, 8, 0xFFFF);
        }
        sleep_ms(20);
    }
}
