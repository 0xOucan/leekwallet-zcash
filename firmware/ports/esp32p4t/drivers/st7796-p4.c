/*
 * ST7796 on the ESP32-P4 3.5" touch board: SPI2, write-only, 480x320
 * landscape. ports/esp32s3t/drivers/st7796-idf.c with this board's own CS
 * and RESET GPIOs (no IO expander here). The init table is the one the
 * S3 and RP2350 boards run, which is also Waveshare's own table for this
 * board (BSP v2.0.2, kept there under #if 0 in favour of esp_lcd_st7796's
 * defaults). Waveshare's BSP drives SPI mode 3 at 80 MHz; so does this.
 */
#include "st7796.h"

#include <string.h>

#include "driver/gpio.h"
#include "driver/ledc.h"
#include "driver/spi_master.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "p4t-pins.h"

static const char *TAG = "st7796";

/* One transaction at most this many bytes; pixel writes are split. */
#define MAX_XFER (32 * 1024)

#define BL_TIMER   LEDC_TIMER_1
#define BL_CHANNEL LEDC_CHANNEL_1

static spi_device_handle_t dev;
static bool ready;

static void send(bool data, const void *buf, size_t n)
{
    if (!n) return;
    gpio_set_level(P4T_LCD_DC, data);
    const uint8_t *p = buf;
    while (n) {
        const size_t k = n > MAX_XFER ? MAX_XFER : n;
        spi_transaction_t t = {.length = k * 8, .tx_buffer = p};
        spi_device_polling_transmit(dev, &t);
        p += k;
        n -= k;
    }
}

static void cmd(uint8_t c) { send(false, &c, 1); }

static void cmdn(uint8_t c, const uint8_t *d, size_t n)
{
    cmd(c);
    send(true, d, n);
}

static void cmd1(uint8_t c, uint8_t v) { cmdn(c, &v, 1); }

static void window(uint16_t x0, uint16_t y0, uint16_t x1, uint16_t y1)
{
    const uint8_t ca[4] = {x0 >> 8, x0 & 0xff, x1 >> 8, x1 & 0xff};
    const uint8_t ra[4] = {y0 >> 8, y0 & 0xff, y1 >> 8, y1 & 0xff};
    cmdn(0x2A, ca, 4);
    cmdn(0x2B, ra, 4);
    cmd(0x2C);
}

static void backlight_init(void)
{
    const ledc_timer_config_t tc = {
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .duty_resolution = LEDC_TIMER_10_BIT,
        .timer_num = BL_TIMER,
        .freq_hz = 5000,
        .clk_cfg = LEDC_AUTO_CLK,
    };
    ledc_timer_config(&tc);
    const ledc_channel_config_t cc = {
        .gpio_num = P4T_LCD_BL,
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .channel = BL_CHANNEL,
        .timer_sel = BL_TIMER,
        .duty = 0,
    };
    ledc_channel_config(&cc);
}

bool st7796_init(void)
{
    if (ready) return true;
    gpio_config_t out = {.pin_bit_mask = (1ULL << P4T_LCD_DC) | (1ULL << P4T_LCD_RST),
                         .mode = GPIO_MODE_OUTPUT};
    gpio_config(&out);
    /* Hardware reset, as Waveshare's BSP times it. */
    gpio_set_level(P4T_LCD_RST, 0);
    vTaskDelay(pdMS_TO_TICKS(10));
    gpio_set_level(P4T_LCD_RST, 1);
    vTaskDelay(pdMS_TO_TICKS(120));
    backlight_init();

    const spi_bus_config_t bc = {
        .mosi_io_num = P4T_LCD_MOSI,
        .miso_io_num = -1,
        .sclk_io_num = P4T_LCD_SCLK,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = MAX_XFER,
    };
    esp_err_t e = spi_bus_initialize(SPI2_HOST, &bc, SPI_DMA_CH_AUTO);
    if (e != ESP_OK) {
        ESP_LOGE(TAG, "bus: %s", esp_err_to_name(e));
        return false;
    }
    const spi_device_interface_config_t ic = {
        .clock_speed_hz = LEEK_ST7796_SPI_HZ,
        .mode = 3,
        .spics_io_num = P4T_LCD_CS,
        .queue_size = 1,
    };
    e = spi_bus_add_device(SPI2_HOST, &ic, &dev);
    if (e != ESP_OK) {
        ESP_LOGE(TAG, "device: %s", esp_err_to_name(e));
        return false;
    }

    cmd(0x01);                                     /* and a software reset */
    vTaskDelay(pdMS_TO_TICKS(120));
    cmd(0x11);
    vTaskDelay(pdMS_TO_TICKS(120));
    cmd1(0x36, LEEK_ST7796_MADCTL);
    cmd1(0x3A, 0x05);                              /* 16 bits per pixel */
    cmd1(0xF0, 0xC3);
    cmd1(0xF0, 0x96);
    cmd1(0xB4, 0x01);
    cmd1(0xB7, 0xC6);
    { const uint8_t d[] = {0x80, 0x45}; cmdn(0xC0, d, 2); }
    cmd1(0xC1, 0x13);
    cmd1(0xC2, 0xA7);
    cmd1(0xC5, 0x0A);
    { const uint8_t d[] = {0x40, 0x8A, 0x00, 0x00, 0x29, 0x19, 0xA5, 0x33};
      cmdn(0xE8, d, sizeof d); }
    { const uint8_t d[] = {0xD0, 0x08, 0x0F, 0x06, 0x06, 0x33, 0x30, 0x33,
                           0x47, 0x17, 0x13, 0x13, 0x2B, 0x31};
      cmdn(0xE0, d, sizeof d); }
    { const uint8_t d[] = {0xD0, 0x0A, 0x11, 0x0B, 0x09, 0x07, 0x2F, 0x33,
                           0x47, 0x38, 0x15, 0x16, 0x2C, 0x32};
      cmdn(0xE1, d, sizeof d); }
    cmd1(0xF0, 0x3C);
    cmd1(0xF0, 0x69);
    vTaskDelay(pdMS_TO_TICKS(120));
    cmd(0x21);                                     /* inversion on (IPS) */
    cmd(0x29);                                     /* display on */
    vTaskDelay(pdMS_TO_TICKS(20));
    ready = true;
    ESP_LOGI(TAG, "ST7796 up: SPI %d MHz, MADCTL 0x%02X", LEEK_ST7796_SPI_HZ / 1000000,
             LEEK_ST7796_MADCTL);
    return true;
}

bool st7796_ready(void) { return ready; }

void st7796_write_rows(uint16_t y, uint16_t rows, const uint16_t *px)
{
    st7796_write_rect(0, y, ST7796_WIDTH, rows, px);
}

void st7796_write_rect(uint16_t x, uint16_t y, uint16_t w, uint16_t h, const uint16_t *px)
{
    if (!ready || !w || !h) return;
    window(x, y, x + w - 1, y + h - 1);
    send(true, px, (size_t)w * h * 2);
}

void st7796_backlight(uint16_t permille)
{
    if (permille > 1000) permille = 1000;
    ledc_set_duty(LEDC_LOW_SPEED_MODE, BL_CHANNEL, (uint32_t)permille * 1023 / 1000);
    ledc_update_duty(LEDC_LOW_SPEED_MODE, BL_CHANNEL);
}
