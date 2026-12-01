/*
 * FT6336 on the ESP32-P4 3.5" touch board (shared I2C0, 0x38), polled
 * (its INT, GPIO50, is not used). Its own reset, GPIO29, is pulsed here.
 * ports/esp32s3t/drivers/touch-ft6336-idf.c otherwise.
 *
 * The axis mapping below is the S3 board's, for the same 320x480 panel;
 * Waveshare's BSP mirrors X on this board (MADCTL 0x48 in portrait), so
 * LEEK_TOUCH_FLIP and LEEK_ST7796_MADCTL are to be checked on a working
 * screen (the bench board's is broken).
 *
 * The controller reports in the panel's portrait frame (x 0..319, y
 * 0..479). The UI is landscape (MADCTL 0x28, MV), mapped as on the RP2350
 * board: X = y, Y = 319 - x; LEEK_TOUCH_FLIP turns both axes (MADCTL 0xE8).
 */
#include "touch-ft6336.h"

#include "driver/gpio.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "p4t-i2c.h"
#include "p4t-pins.h"

#ifndef LEEK_TOUCH_FLIP
#  define LEEK_TOUCH_FLIP 0
#endif

static const char *TAG = "ft6336";

static i2c_master_dev_handle_t dev;
static int last_raw_x = -1, last_raw_y = -1;

static bool read_regs(uint8_t reg, uint8_t *out, size_t n)
{
    p4t_i2c_lock();
    const bool ok = i2c_master_transmit_receive(dev, &reg, 1, out, n, 20) == ESP_OK;
    p4t_i2c_unlock();
    return ok;
}

bool touch_ft6336_init(void)
{
    if (!p4t_i2c_init()) return false;
    static bool reset_done;
    if (!reset_done) {
        reset_done = true;
        gpio_config_t rst = {.pin_bit_mask = 1ULL << P4T_TP_RST, .mode = GPIO_MODE_OUTPUT};
        gpio_config(&rst);
        gpio_set_level(P4T_TP_RST, 0);
        vTaskDelay(pdMS_TO_TICKS(10));
        gpio_set_level(P4T_TP_RST, 1);
        vTaskDelay(pdMS_TO_TICKS(300));   /* FT6x36 boot */
    }
    if (!dev) dev = p4t_i2c_device(P4T_ADDR_FT6336);
    if (!dev) return false;
    uint8_t id = 0;
    if (!read_regs(0xA8, &id, 1)) {
        ESP_LOGW(TAG, "no answer at 0x%02X", P4T_ADDR_FT6336);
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
