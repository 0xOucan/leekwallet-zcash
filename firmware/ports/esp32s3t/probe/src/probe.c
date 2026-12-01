/*
 * Bring-up probe for the Waveshare ESP32-S3-Touch-LCD-3.5C. Not a wallet:
 * no seed, no flash writes beyond the image itself.
 *
 *  - lists what answers on the shared I2C bus (address-only probes);
 *  - READS the AXP2101's rail enables and LDO voltages, writes none;
 *  - pulses the LCD/touch reset through the TCA9554 (its only output);
 *  - draws a frame and four corner squares: red top-left, green top-right,
 *    blue bottom-left, white bottom-right, as the UI expects landscape;
 *  - draws a dot under each touch and logs raw and mapped coordinates.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "s3t-i2c.h"
#include "s3t-pins.h"
#include "st7796.h"
#include "touch-ft6336.h"

void touch_ft6336_last_raw(int *x, int *y);

static const char *TAG = "probe";

#define W ST7796_WIDTH
#define H ST7796_HEIGHT

static uint16_t buf[W * 16];

static uint16_t wire(uint16_t rgb565) { return (uint16_t)(rgb565 >> 8 | rgb565 << 8); }

static void fill(int x, int y, int w, int h, uint16_t rgb565)
{
    const uint16_t c = wire(rgb565);
    const int per = (int)(sizeof buf / sizeof buf[0]) / w;
    for (int i = 0; i < w * (per < h ? per : h); i++) buf[i] = c;
    for (int r = 0; r < h; r += per) {
        const int n = h - r < per ? h - r : per;
        st7796_write_rect((uint16_t)x, (uint16_t)(y + r), (uint16_t)w, (uint16_t)n, buf);
    }
}

#define RED    0xF800
#define GREEN  0x07E0
#define BLUE   0x001F
#define WHITE  0xFFFF
#define YELLOW 0xFFE0
#define DARK   0x1082
#define PINK   0xF81F

static void pattern(void)
{
    fill(0, 0, W, H, DARK);
    fill(0, 0, W, 2, YELLOW);
    fill(0, H - 2, W, 2, YELLOW);
    fill(0, 0, 2, H, YELLOW);
    fill(W - 2, 0, 2, H, YELLOW);
    fill(4, 4, 60, 60, RED);
    fill(W - 64, 4, 60, 60, GREEN);
    fill(4, H - 64, 60, 60, BLUE);
    fill(W - 64, H - 64, 60, 60, WHITE);
}

static int axp_read(i2c_master_dev_handle_t d, uint8_t reg)
{
    uint8_t v = 0;
    s3t_i2c_lock();
    const bool ok = i2c_master_transmit_receive(d, &reg, 1, &v, 1, 20) == ESP_OK;
    s3t_i2c_unlock();
    return ok ? v : -1;
}

static void survey(void)
{
    char line[160];
    int n = snprintf(line, sizeof line, "I2C answers:");
    for (int a = 0x08; a < 0x78; a++)
        if (s3t_i2c_present((uint8_t)a)) n += snprintf(line + n, sizeof line - n, " %02x", a);
    ESP_LOGI(TAG, "%s", line);

    /* Read only: which rails are on, and the camera's LDO voltages. */
    i2c_master_dev_handle_t axp = s3t_i2c_device(S3T_ADDR_AXP2101);
    if (!axp) return;
    const int id = axp_read(axp, 0x03), dc = axp_read(axp, 0x80), ldo = axp_read(axp, 0x90);
    const int b1 = axp_read(axp, 0x96), b2 = axp_read(axp, 0x97);
    ESP_LOGI(TAG, "AXP2101 (read only): id 0x%02x, DCDC enables 0x%02x, LDO enables 0x%02x "
             "(BLDO1 %s, BLDO2 %s), BLDO1 code %d (%d mV), BLDO2 code %d (%d mV)",
             id, dc, ldo, ldo >= 0 && (ldo & 0x10) ? "on" : "off",
             ldo >= 0 && (ldo & 0x20) ? "on" : "off", b1 & 0x1f, 500 + 100 * (b1 & 0x1f),
             b2 & 0x1f, 500 + 100 * (b2 & 0x1f));
}

void app_main(void)
{
    ESP_LOGI(TAG, "ESP32-S3-Touch-LCD-3.5C bring-up probe");
    if (!s3t_i2c_init()) {
        ESP_LOGE(TAG, "I2C bus failed");
        return;
    }
    survey();
    ESP_LOGI(TAG, "panel reset via TCA9554: %s", s3t_tca9554_reset_panel() ? "ok" : "FAILED");
    if (!st7796_init()) {
        ESP_LOGE(TAG, "panel init failed");
        return;
    }
    pattern();
    st7796_backlight(800);
    ESP_LOGI(TAG, "pattern drawn: red TL, green TR, blue BL, white BR, yellow frame");
    ESP_LOGI(TAG, "touch: %s", touch_ft6336_init() ? "ok" : "FAILED");

    bool was_down = false;
    int last_x = -100, last_y = -100, last_inputs = -2;
    for (;;) {
        int x, y;
        const bool down = touch_ft6336_read(&x, &y);
        if (down) {
            fill(x > 3 ? x - 3 : 0, y > 3 ? y - 3 : 0, 7, 7, PINK);
            if (!was_down || abs(x - last_x) + abs(y - last_y) > 40) {
                int rx, ry;
                touch_ft6336_last_raw(&rx, &ry);
                ESP_LOGI(TAG, "touch raw (%d,%d) -> UI (%d,%d)", rx, ry, x, y);
                last_x = x;
                last_y = y;
            }
        } else if (was_down) {
            ESP_LOGI(TAG, "lift");
        }
        was_down = down;
        const int in = s3t_tca9554_inputs();
        if (in != last_inputs) {
            ESP_LOGI(TAG, "TCA9554 inputs 0x%02x (PWR key %s)", in,
                     in >= 0 && (in & (1 << S3T_EXIO_PWR_KEY)) ? "pressed" : "up");
            last_inputs = in;
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}
