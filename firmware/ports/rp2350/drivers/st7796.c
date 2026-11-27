/* ST7796 on the RP2350 touch board: see st7796.h. */
#include "st7796.h"

#include "board.h"
#include "hardware/gpio.h"
#include "hardware/pwm.h"
#include "hardware/spi.h"
#include "pico/stdlib.h"

#define LCD_SPI spi0

static bool ready;

static inline void edge_gap(void) { busy_wait_at_least_cycles(40); }
static inline void cs_low(void)  { edge_gap(); gpio_put(PIN_DISPLAY_CS, 0); edge_gap(); }
static inline void cs_high(void) { edge_gap(); gpio_put(PIN_DISPLAY_CS, 1); edge_gap(); }

static void cmd(uint8_t c)
{
    gpio_put(PIN_DISPLAY_DC, 0);
    cs_low();
    spi_write_blocking(LCD_SPI, &c, 1);
    cs_high();
}

static void params(const uint8_t *d, size_t n)
{
    gpio_put(PIN_DISPLAY_DC, 1);
    for (size_t i = 0; i < n; i++) {
        cs_low();
        spi_write_blocking(LCD_SPI, &d[i], 1);
        cs_high();
    }
}

static void cmd1(uint8_t c, uint8_t v) { cmd(c); params(&v, 1); }

static void window(uint16_t x0, uint16_t y0, uint16_t x1, uint16_t y1)
{
    const uint8_t ca[4] = {x0 >> 8, x0 & 0xff, x1 >> 8, x1 & 0xff};
    const uint8_t ra[4] = {y0 >> 8, y0 & 0xff, y1 >> 8, y1 & 0xff};
    cmd(0x2A); params(ca, 4);
    cmd(0x2B); params(ra, 4);
    cmd(0x2C);
}

static uint pwm_slice;

void st7796_backlight(uint16_t permille)
{
    if (permille > 1000) permille = 1000;
    pwm_set_gpio_level(PIN_DISPLAY_BLK, permille);
    (void)pwm_slice;
}

bool st7796_init(void)
{
    spi_init(LCD_SPI, LEEK_ST7796_SPI_HZ);
    gpio_set_function(PIN_DISPLAY_SCLK, GPIO_FUNC_SPI);
    gpio_set_function(PIN_DISPLAY_MOSI, GPIO_FUNC_SPI);
    const uint pins[] = {PIN_DISPLAY_DC, PIN_DISPLAY_CS, PIN_DISPLAY_RESET};
    for (unsigned i = 0; i < 3; i++) { gpio_init(pins[i]); gpio_set_dir(pins[i], GPIO_OUT); }
    gpio_put(PIN_DISPLAY_CS, 1);

    /* Backlight off until the first frame, then on through PWM (~1.2 kHz). */
    gpio_set_function(PIN_DISPLAY_BLK, GPIO_FUNC_PWM);
    pwm_slice = pwm_gpio_to_slice_num(PIN_DISPLAY_BLK);
    pwm_set_wrap(pwm_slice, 1000);
    pwm_set_clkdiv(pwm_slice, 125.0f);
    pwm_set_gpio_level(PIN_DISPLAY_BLK, 0);
    pwm_set_enabled(pwm_slice, true);

    gpio_put(PIN_DISPLAY_RESET, 1); sleep_ms(100);
    gpio_put(PIN_DISPLAY_RESET, 0); sleep_ms(100);
    gpio_put(PIN_DISPLAY_RESET, 1); sleep_ms(100);

    cmd(0x11); sleep_ms(120);                      /* sleep out */
    cmd1(0x36, LEEK_ST7796_MADCTL);
    cmd1(0x3A, 0x05);                              /* 16 bits per pixel */
    cmd1(0xF0, 0xC3);
    cmd1(0xF0, 0x96);
    cmd1(0xB4, 0x01);
    cmd1(0xB7, 0xC6);
    { const uint8_t d[] = {0x80, 0x45}; cmd(0xC0); params(d, 2); }
    cmd1(0xC1, 0x13);
    cmd1(0xC2, 0xA7);
    cmd1(0xC5, 0x0A);
    { const uint8_t d[] = {0x40, 0x8A, 0x00, 0x00, 0x29, 0x19, 0xA5, 0x33};
      cmd(0xE8); params(d, sizeof d); }
    { const uint8_t d[] = {0xD0, 0x08, 0x0F, 0x06, 0x06, 0x33, 0x30, 0x33,
                           0x47, 0x17, 0x13, 0x13, 0x2B, 0x31};
      cmd(0xE0); params(d, sizeof d); }
    { const uint8_t d[] = {0xD0, 0x0A, 0x11, 0x0B, 0x09, 0x07, 0x2F, 0x33,
                           0x47, 0x38, 0x15, 0x16, 0x2C, 0x32};
      cmd(0xE1); params(d, sizeof d); }
    cmd1(0xF0, 0x3C);
    cmd1(0xF0, 0x69);
    sleep_ms(120);
    cmd(0x21);                                     /* inversion on (IPS) */
    cmd(0x29); sleep_ms(20);                       /* display on */
    ready = true;
    return true;
}

bool st7796_ready(void) { return ready; }

void st7796_write_rect(uint16_t x, uint16_t y, uint16_t w, uint16_t h, const uint16_t *px)
{
    if (!ready || w == 0 || h == 0) return;
    window(x, y, x + w - 1, y + h - 1);
    gpio_put(PIN_DISPLAY_DC, 1);
    cs_low();
    spi_write_blocking(LCD_SPI, (const uint8_t *)px, (size_t)w * h * 2);
    cs_high();
}

void st7796_write_rows(uint16_t y, uint16_t rows, const uint16_t *px)
{
    if (!ready || rows == 0) return;
    window(0, y, ST7796_WIDTH - 1, y + rows - 1);
    gpio_put(PIN_DISPLAY_DC, 1);
    cs_low();
    spi_write_blocking(LCD_SPI, (const uint8_t *)px, (size_t)rows * ST7796_WIDTH * 2);
    cs_high();
}
