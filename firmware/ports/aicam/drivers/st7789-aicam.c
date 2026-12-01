/*
 * The AI Camera's 1.83" ST7789 (240x284, portrait) behind the touch UI's
 * panel API (ports/touch/st7796.h: the renderer's, whatever the chip). SPI3,
 * write-only, CS on GPIO10, no reset line: a software reset first. The
 * panel runs on the AW9523's switched rail and its backlight is the
 * AW9523's LED pin, so aicam_power_up() comes before anything here.
 *
 * Init: Elecrow's own (LovyanGFX's Panel_ST7789 table, inverted, RGB).
 * MADCTL 0x08 (BGR off in the panel's sense, portrait) put the probe's
 * corners where they belong. No RAM offset: 240x284 from (0, 0).
 */
#include "st7796.h"

#include "aicam-i2c.h"
#include "aicam-pins.h"
#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "st7789";

#define MAX_XFER (32 * 1024)

static spi_device_handle_t dev;
static bool ready;

static void send(bool data, const void *buf, size_t n)
{
    if (!n) return;
    gpio_set_level(AICAM_LCD_DC, data);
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
static void cmdn(uint8_t c, const uint8_t *d, size_t n) { cmd(c); send(true, d, n); }
#define CMD(c, ...) do { const uint8_t d_[] = {__VA_ARGS__}; cmdn(c, d_, sizeof d_); } while (0)

static void window(uint16_t x0, uint16_t y0, uint16_t x1, uint16_t y1)
{
    CMD(0x2A, x0 >> 8, x0 & 0xff, x1 >> 8, x1 & 0xff);
    CMD(0x2B, y0 >> 8, y0 & 0xff, y1 >> 8, y1 & 0xff);
    cmd(0x2C);
}

bool st7796_init(void)
{
    if (ready) return true;
    if (!aicam_power_up()) {
        ESP_LOGE(TAG, "no panel power (AW9523)");
        return false;
    }
    const gpio_config_t dc = {.pin_bit_mask = 1ULL << AICAM_LCD_DC, .mode = GPIO_MODE_OUTPUT};
    gpio_config(&dc);
    const spi_bus_config_t bc = {
        .mosi_io_num = AICAM_LCD_MOSI,
        .miso_io_num = -1,
        .sclk_io_num = AICAM_LCD_SCLK,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = MAX_XFER,
    };
    esp_err_t e = spi_bus_initialize(SPI3_HOST, &bc, SPI_DMA_CH_AUTO);
    if (e != ESP_OK) {
        ESP_LOGE(TAG, "bus: %s", esp_err_to_name(e));
        return false;
    }
    const spi_device_interface_config_t ic = {
        .clock_speed_hz = LEEK_ST7796_SPI_HZ,
        .mode = 0,
        .spics_io_num = AICAM_LCD_CS,
        .queue_size = 1,
    };
    e = spi_bus_add_device(SPI3_HOST, &ic, &dev);
    if (e != ESP_OK) {
        ESP_LOGE(TAG, "device: %s", esp_err_to_name(e));
        return false;
    }

    cmd(0x01);                                     /* software reset */
    vTaskDelay(pdMS_TO_TICKS(120));
    CMD(0xB2, 0x0C, 0x0C, 0x00, 0x33, 0x33);       /* porch */
    CMD(0xB7, 0x35);                               /* gate voltages */
    CMD(0xBB, 0x28);                               /* VCOM */
    CMD(0xC0, 0x0C);
    CMD(0xC2, 0x01, 0xFF);
    CMD(0xC3, 0x10);
    CMD(0xC4, 0x20);
    CMD(0xC6, 0x0F);                               /* 60 Hz */
    CMD(0xD0, 0xA4, 0xA1);                         /* power control */
    CMD(0xB0, 0x00, 0xC0);
    CMD(0xE0, 0xD0, 0x00, 0x02, 0x07, 0x0A, 0x28, 0x32, 0x44, 0x42, 0x06, 0x0E, 0x12, 0x14, 0x17);
    CMD(0xE1, 0xD0, 0x00, 0x02, 0x07, 0x0A, 0x28, 0x31, 0x54, 0x47, 0x0E, 0x1C, 0x17, 0x1B, 0x1E);
    cmd(0x11);                                     /* sleep out */
    vTaskDelay(pdMS_TO_TICKS(130));
    cmd(0x38);                                     /* idle off */
    CMD(0x3A, 0x55);                               /* 16 bits per pixel */
    CMD(0x36, LEEK_ST7796_MADCTL);
    cmd(0x21);                                     /* inversion on (IPS) */
    cmd(0x29);                                     /* display on */
    vTaskDelay(pdMS_TO_TICKS(20));
    ready = true;
    ESP_LOGI(TAG, "ST7789 240x284 up: SPI %d MHz, MADCTL 0x%02X", LEEK_ST7796_SPI_HZ / 1000000,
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

void st7796_backlight(uint16_t permille) { aicam_backlight(permille); }
