/*
 * FT6336U touch panel. The controller reports in the panel's native portrait
 * frame (x 0..319, y 0..479). The UI is landscape (st7796.h, MADCTL 0x28:
 * MV), so a point maps as X = y, Y = 319 - x. LEEK_TOUCH_FLIP turns both
 * axes for a panel mounted the other way up (MADCTL 0xE8).
 */
#include "touch-ft6336.h"

#include "board.h"
#include "hardware/gpio.h"
#include "hardware/i2c.h"
#include "pico/stdlib.h"

#define I2C i2c1

#ifndef LEEK_TOUCH_FLIP
#  define LEEK_TOUCH_FLIP 0
#endif

static bool ready;

bool touch_ft6336_init(void)
{
    i2c_init(I2C, 400 * 1000);
    gpio_set_function(PIN_I2C_SDA, GPIO_FUNC_I2C);
    gpio_set_function(PIN_I2C_SCL, GPIO_FUNC_I2C);
    gpio_pull_up(PIN_I2C_SDA);
    gpio_pull_up(PIN_I2C_SCL);

    gpio_init(PIN_TOUCH_RESET);
    gpio_set_dir(PIN_TOUCH_RESET, GPIO_OUT);
    gpio_put(PIN_TOUCH_RESET, 0);
    sleep_ms(10);
    gpio_put(PIN_TOUCH_RESET, 1);
    sleep_ms(300);
    gpio_init(PIN_TOUCH_INT);
    gpio_set_dir(PIN_TOUCH_INT, GPIO_IN);

    uint8_t reg = 0xA8, id = 0;   /* vendor id */
    ready = i2c_write_timeout_us(I2C, BOARD_TOUCH_ADDR, &reg, 1, true, 5000) == 1 &&
            i2c_read_timeout_us(I2C, BOARD_TOUCH_ADDR, &id, 1, false, 5000) == 1;
    return ready;
}

bool touch_ft6336_read(int *x, int *y)
{
    if (!ready) return false;
    uint8_t reg = 0x02, b[5];
    if (i2c_write_timeout_us(I2C, BOARD_TOUCH_ADDR, &reg, 1, true, 5000) != 1) return false;
    if (i2c_read_timeout_us(I2C, BOARD_TOUCH_ADDR, b, 5, false, 5000) != 5) return false;
    const int n = b[0] & 0x0f;
    if (n < 1 || n > 2) return false;
    const int px = ((b[1] & 0x0f) << 8) | b[2];
    const int py = ((b[3] & 0x0f) << 8) | b[4];
    int X = py, Y = 319 - px;
    if (LEEK_TOUCH_FLIP) { X = 479 - X; Y = 319 - Y; }
    if (X < 0) X = 0;
    if (X > 479) X = 479;
    if (Y < 0) Y = 0;
    if (Y > 319) Y = 319;
    *x = X;
    *y = Y;
    return true;
}
