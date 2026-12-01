/*
 * FT6336 on the ESP32-S3 touch board (shared I2C0, 0x38), polled: its INT
 * is on the IO expander. Reset is shared with the LCD and pulsed by
 * s3t_tca9554_reset_panel() before this runs.
 *
 * The controller reports in the panel's portrait frame (x 0..319, y
 * 0..479). The UI is landscape (MADCTL 0x28, MV), mapped as on the RP2350
 * board: X = y, Y = 319 - x; LEEK_TOUCH_FLIP turns both axes (MADCTL 0xE8).
 */
#include "touch-ft6336.h"

#include "esp_log.h"
#include "s3t-i2c.h"
#include "s3t-pins.h"

#ifndef LEEK_TOUCH_FLIP
#  define LEEK_TOUCH_FLIP 0
#endif

static const char *TAG = "ft6336";

static i2c_master_dev_handle_t dev;
static int last_raw_x = -1, last_raw_y = -1;

static bool read_regs(uint8_t reg, uint8_t *out, size_t n)
{
    s3t_i2c_lock();
    const bool ok = i2c_master_transmit_receive(dev, &reg, 1, out, n, 20) == ESP_OK;
    s3t_i2c_unlock();
    return ok;
}

bool touch_ft6336_init(void)
{
    if (!s3t_i2c_init()) return false;
    if (!dev) dev = s3t_i2c_device(S3T_ADDR_FT6336);
    if (!dev) return false;
    uint8_t id = 0;
    if (!read_regs(0xA8, &id, 1)) {
        ESP_LOGW(TAG, "no answer at 0x%02X", S3T_ADDR_FT6336);
        return false;
    }
    ESP_LOGI(TAG, "FT6336 vendor id 0x%02X", id);
    return true;
}

bool touch_ft6336_read(int *x, int *y)
{
    if (!dev) return false;
    uint8_t b[5];
    if (!read_regs(0x02, b, sizeof b)) return false;
    const int n = b[0] & 0x0f;
    if (n < 1 || n > 2) return false;
    const int px = ((b[1] & 0x0f) << 8) | b[2];
    const int py = ((b[3] & 0x0f) << 8) | b[4];
    last_raw_x = px;
    last_raw_y = py;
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

void touch_ft6336_last_raw(int *x, int *y)
{
    *x = last_raw_x;
    *y = last_raw_y;
}
