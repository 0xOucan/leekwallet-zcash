/*
 * The AI Camera's CST816T touch panel (I2C0, 0x15) behind the touch UI's
 * touch API (ports/touch/touch-ft6336.h: the name is the first board's).
 * Polled; INT (GPIO11) is not used.
 *
 * Two habits of this chip, both seen on the probe:
 *   - it sleeps a few seconds after the last touch and then NAKs until the
 *     next one wakes it: a failed read is "no finger";
 *   - now and then it reports (4095, 4095) mid-touch: that sample is
 *     replaced by the last good point, so it neither jumps nor lifts.
 *
 * Calibration: five taps on known targets in portrait (2026-11-30). Raw X
 * is nearly the panel's; raw Y counts up from the bottom and spans less
 * than the glass (about 260 at y 30, 51 at y 254).
 */
#include "touch-ft6336.h"

#include "aicam-i2c.h"
#include "aicam-pins.h"
#include "esp_log.h"
#include "st7796.h"

static const char *TAG = "cst816";

static i2c_master_dev_handle_t dev;
static bool down_before;
static int last_x, last_y, last_raw_x = -1, last_raw_y = -1;

static bool read_regs(uint8_t reg, uint8_t *out, size_t n)
{
    aicam_i2c_lock();
    const bool ok = i2c_master_transmit_receive(dev, &reg, 1, out, n, 20) == ESP_OK;
    aicam_i2c_unlock();
    return ok;
}

bool touch_ft6336_init(void)
{
    if (!aicam_power_up()) return false;
    if (!dev) dev = aicam_i2c_device(AICAM_ADDR_CST816);
    if (!dev) return false;
    aicam_touch_reset();
    uint8_t id = 0, ver[2] = {0};
    if (!read_regs(0xA7, &id, 1)) {
        /* Asleep already, or slow to boot: the first touch wakes it. */
        ESP_LOGW(TAG, "no answer at 0x%02X yet", AICAM_ADDR_CST816);
        return true;
    }
    read_regs(0xA8, ver, 2);
    ESP_LOGI(TAG, "CST816 chip 0x%02X, project 0x%02X, fw 0x%02X", id, ver[0], ver[1]);
    return true;
}

static int clamp(int v, int hi) { return v < 0 ? 0 : v > hi ? hi : v; }

bool touch_ft6336_read(int *x, int *y)
{
    if (!dev) return false;
    /* 0x02 fingers, 0x03-0x06 X and Y (event bits on top). */
    uint8_t b[5];
    if (!read_regs(0x02, b, sizeof b) || (b[0] & 0x0f) == 0) {
        down_before = false;
        return false;
    }
    const int rx = ((b[1] & 0x0f) << 8) | b[2];
    const int ry = ((b[3] & 0x0f) << 8) | b[4];
    if (rx >= 0xfff || ry >= 0xfff || rx > 400 || ry > 400) {
        if (!down_before) return false;
        *x = last_x;
        *y = last_y;
        return true;
    }
    last_raw_x = rx;
    last_raw_y = ry;
    last_x = clamp(30 + (rx - 31) * 180 / 185, ST7796_WIDTH - 1);
    last_y = clamp(30 + (260 - ry) * 224 / 209, ST7796_HEIGHT - 1);
    down_before = true;
    *x = last_x;
    *y = last_y;
    return true;
}

void touch_ft6336_last_raw(int *x, int *y)
{
    *x = last_raw_x;
    *y = last_raw_y;
}
