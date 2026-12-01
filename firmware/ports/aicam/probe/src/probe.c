/*
 * Bring-up probe for the ELECROW AI Camera V1.1. Not a wallet: no seed, no
 * flash writes beyond the image itself.
 *
 * Wiring from Elecrow's own V1.1 Arduino source (LovyanGFX_Driver.h,
 * AICamera_V1.h, BoardControl.h, elecrow_aw9523.cpp):
 *   I2C0 SDA 16, SCL 15: AW9523B IO expander 0x5A, CST816S touch 0x15.
 *   ST7789 240x284 on SPI: SCLK 14, MOSI 13, DC 9, CS 10, no reset line
 *     (an RC on the chip's EN). Backlight: AW9523 P1_3 in LED (current
 *     sink) mode.
 *   AW9523 P1_0 = PWR_EN for the switched 3V3 rail (LCD, SD, camera LDOs,
 *     mic, amp): must be high. P1_4 = touch reset (high = run). P1_5 = amp
 *     power, LOW = on: kept HIGH (muted). P1_1 = white fill light: off.
 *   BOOT key: GPIO0, low = pressed. The only key besides RESET.
 *
 * What it does:
 *   - lists what answers on I2C0 (address-only probes);
 *   - reads the AW9523 ID, then writes only P1_0/P1_1/P1_3/P1_4/P1_5;
 *   - draws a frame and four corner squares: red top-left, green
 *     top-right, blue bottom-left, white bottom-right;
 *   - draws a dot under each touch and logs raw coordinates;
 *   - logs the BOOT key.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "driver/spi_master.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "probe";

#define I2C_SDA   16
#define I2C_SCL   15
#define I2C_HZ    400000
#define ADDR_AW   0x5A
#define ADDR_TP   0x15

#define LCD_SCLK  14
#define LCD_MOSI  13
#define LCD_DC    9
#define LCD_CS    10
#define LCD_HZ    40000000

#define KEY_BOOT  0

/* The panel is 240x284, portrait. BOOT turns the probe between portrait
 * (MADCTL 0x08, as Elecrow drives it) and landscape (0x68: MV|MX, BGR), to
 * see which the wallet should use. */
#define PW 240
#define PH 284
#define MADCTL_PORTRAIT  0x08
#define MADCTL_LANDSCAPE 0x68
static bool landscape;
static int W = PW, H = PH;

/* ---- I2C ---------------------------------------------------------------- */

static i2c_master_bus_handle_t bus;
static i2c_master_dev_handle_t aw, tp;

static i2c_master_dev_handle_t device(uint8_t addr)
{
    const i2c_device_config_t dc = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = addr,
        .scl_speed_hz = I2C_HZ,
    };
    i2c_master_dev_handle_t d = NULL;
    return i2c_master_bus_add_device(bus, &dc, &d) == ESP_OK ? d : NULL;
}

static int rd(i2c_master_dev_handle_t d, uint8_t reg, uint8_t *out, size_t n)
{
    return i2c_master_transmit_receive(d, &reg, 1, out, n, 20) == ESP_OK;
}

static int aw_rd(uint8_t reg)
{
    uint8_t v = 0;
    return rd(aw, reg, &v, 1) ? v : -1;
}

static bool aw_wr(uint8_t reg, uint8_t v)
{
    const uint8_t b[2] = {reg, v};
    return i2c_master_transmit(aw, b, 2, 20) == ESP_OK;
}

static void survey(void)
{
    char line[160];
    int n = snprintf(line, sizeof line, "I2C answers:");
    for (int a = 0x08; a < 0x78; a++)
        if (i2c_master_probe(bus, a, 20) == ESP_OK) n += snprintf(line + n, sizeof line - n, " %02x", a);
    ESP_LOGI(TAG, "%s", line);
}

/* AW9523B registers. P1 is always push-pull. */
#define AW_IN1     0x01
#define AW_OUT1    0x03
#define AW_CFG1    0x05   /* 1 = input */
#define AW_ID      0x10   /* reads 0x23 */
#define AW_LEDMODE1 0x13  /* 0 = LED (current sink) mode */
#define AW_DIM_P1_3 0x23

#define P1_PWR_EN  (1u << 0)
#define P1_FILL    (1u << 1)
#define P1_BL      (1u << 3)
#define P1_TP_RST  (1u << 4)
#define P1_AMP_OFF (1u << 5)

static bool power_up(void)
{
    aw = device(ADDR_AW);
    const int id = aw ? aw_rd(AW_ID) : -1;
    ESP_LOGI(TAG, "AW9523 id 0x%02x (expect 0x23); before: OUT1 0x%02x CFG1 0x%02x LED1 0x%02x",
             id, aw_rd(AW_OUT1), aw_rd(AW_CFG1), aw_rd(AW_LEDMODE1));
    if (id != 0x23) return false;
    /* Outputs: rail on, touch out of reset, amp muted, fill light off. */
    const uint8_t outs = P1_PWR_EN | P1_FILL | P1_TP_RST | P1_AMP_OFF;
    bool ok = aw_wr(AW_OUT1, P1_PWR_EN | P1_TP_RST | P1_AMP_OFF);
    ok = ok && aw_wr(AW_CFG1, (uint8_t)~outs & (uint8_t)~P1_BL);
    /* Backlight: P1_3 in LED mode, dark until the pattern is drawn. */
    ok = ok && aw_wr(AW_LEDMODE1, (uint8_t)~P1_BL);
    ok = ok && aw_wr(AW_DIM_P1_3, 0);
    vTaskDelay(pdMS_TO_TICKS(50));   /* the rail settles, the panel powers on */
    return ok;
}

static void backlight(uint8_t level) { aw_wr(AW_DIM_P1_3, level); }

/* ---- ST7789 ------------------------------------------------------------- */

static spi_device_handle_t lcd;

static void send(bool data, const void *buf, size_t n)
{
    if (!n) return;
    gpio_set_level(LCD_DC, data);
    const uint8_t *p = buf;
    while (n) {
        const size_t k = n > 4096 ? 4096 : n;
        spi_transaction_t t = {.length = k * 8, .tx_buffer = p};
        spi_device_polling_transmit(lcd, &t);
        p += k;
        n -= k;
    }
}

static void cmd(uint8_t c) { send(false, &c, 1); }
static void cmdn(uint8_t c, const uint8_t *d, size_t n) { cmd(c); send(true, d, n); }
#define CMD(c, ...) do { const uint8_t d_[] = {__VA_ARGS__}; cmdn(c, d_, sizeof d_); } while (0)

static bool lcd_init(void)
{
    const gpio_config_t dc = {.pin_bit_mask = 1ULL << LCD_DC, .mode = GPIO_MODE_OUTPUT};
    gpio_config(&dc);
    const spi_bus_config_t bc = {
        .mosi_io_num = LCD_MOSI, .miso_io_num = -1, .sclk_io_num = LCD_SCLK,
        .quadwp_io_num = -1, .quadhd_io_num = -1, .max_transfer_sz = 4096,
    };
    if (spi_bus_initialize(SPI3_HOST, &bc, SPI_DMA_CH_AUTO) != ESP_OK) return false;
    const spi_device_interface_config_t ic = {
        .clock_speed_hz = LCD_HZ, .mode = 0, .spics_io_num = LCD_CS, .queue_size = 1,
    };
    if (spi_bus_add_device(SPI3_HOST, &ic, &lcd) != ESP_OK) return false;

    /* No reset line of our own: a software reset first. */
    cmd(0x01);
    vTaskDelay(pdMS_TO_TICKS(120));
    /* Elecrow's (LovyanGFX's Panel_ST7789) table. */
    CMD(0xB2, 0x0C, 0x0C, 0x00, 0x33, 0x33);
    CMD(0xB7, 0x35);
    CMD(0xBB, 0x28);
    CMD(0xC0, 0x0C);
    CMD(0xC2, 0x01, 0xFF);
    CMD(0xC3, 0x10);
    CMD(0xC4, 0x20);
    CMD(0xC6, 0x0F);
    CMD(0xD0, 0xA4, 0xA1);
    CMD(0xB0, 0x00, 0xC0);
    CMD(0xE0, 0xD0, 0x00, 0x02, 0x07, 0x0A, 0x28, 0x32, 0x44, 0x42, 0x06, 0x0E, 0x12, 0x14, 0x17);
    CMD(0xE1, 0xD0, 0x00, 0x02, 0x07, 0x0A, 0x28, 0x31, 0x54, 0x47, 0x0E, 0x1C, 0x17, 0x1B, 0x1E);
    cmd(0x11);
    vTaskDelay(pdMS_TO_TICKS(130));
    cmd(0x38);
    CMD(0x3A, 0x55);
    CMD(0x36, MADCTL_PORTRAIT);
    cmd(0x21);
    cmd(0x29);
    vTaskDelay(pdMS_TO_TICKS(20));
    ESP_LOGI(TAG, "ST7789 up: SPI %d MHz, MADCTL 0x%02X", LCD_HZ / 1000000, MADCTL_PORTRAIT);
    return true;
}

static uint16_t buf[PH * 16];

static void fill(int x, int y, int w, int h, uint16_t rgb565)
{
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > W) w = W - x;
    if (y + h > H) h = H - y;
    if (w <= 0 || h <= 0) return;
    const uint16_t c = (uint16_t)(rgb565 >> 8 | rgb565 << 8);
    const int per = (int)(sizeof buf / sizeof buf[0]) / w;
    for (int i = 0; i < w * (per < h ? per : h); i++) buf[i] = c;
    for (int r = 0; r < h; r += per) {
        const int n = h - r < per ? h - r : per;
        const int x1 = x + w - 1, y0 = y + r, y1 = y + r + n - 1;
        CMD(0x2A, x >> 8, x & 0xff, x1 >> 8, x1 & 0xff);
        CMD(0x2B, y0 >> 8, y0 & 0xff, y1 >> 8, y1 & 0xff);
        cmd(0x2C);
        send(true, buf, (size_t)w * n * 2);
    }
}

#define RED    0xF800
#define GREEN  0x07E0
#define BLUE   0x001F
#define WHITE  0xFFFF
#define YELLOW 0xFFE0
#define DARK   0x1082
#define PINK   0xF81F

static void set_orientation(bool land)
{
    landscape = land;
    W = land ? PH : PW;
    H = land ? PW : PH;
    CMD(0x36, land ? MADCTL_LANDSCAPE : MADCTL_PORTRAIT);
    ESP_LOGI(TAG, "%s %dx%d, MADCTL 0x%02X", land ? "landscape" : "portrait", W, H,
             land ? MADCTL_LANDSCAPE : MADCTL_PORTRAIT);
}

static void pattern(void)
{
    fill(0, 0, W, H, DARK);
    fill(0, 0, W, 2, YELLOW);
    fill(0, H - 2, W, 2, YELLOW);
    fill(0, 0, 2, H, YELLOW);
    fill(W - 2, 0, 2, H, YELLOW);
    fill(4, 4, 40, 40, RED);
    fill(W - 44, 4, 40, 40, GREEN);
    fill(4, H - 44, 40, 40, BLUE);
    fill(W - 44, H - 44, 40, 40, WHITE);
    /* Calibration targets: a cross at each, tapped once in turn. */
    if (!landscape) {
        static const int tx[5] = {30, 210, 30, 210, 120}, ty[5] = {30, 30, 254, 254, 142};
        for (int i = 0; i < 5; i++) {
            fill(tx[i] - 12, ty[i] - 1, 25, 3, PINK);
            fill(tx[i] - 1, ty[i] - 12, 3, 25, PINK);
        }
    }
}

/* ---- CST816S ------------------------------------------------------------ */

static int last_rx, last_ry;

static bool touch_read(int *x, int *y)
{
    /* 0x01 gesture, 0x02 fingers, 0x03-0x06 X/Y (event bits in 0x03 and
       0x05's top bits). Every change is logged raw, to find the bottom
       strip's report. */
    uint8_t r[6];
    if (!tp || !rd(tp, 0x01, r, sizeof r)) return false;   /* asleep when idle */
    const uint8_t *b = r + 1;
    if ((b[0] & 0x0f) == 0) return false;
    const int rx = ((b[1] & 0x0f) << 8) | b[2];
    const int ry = ((b[3] & 0x0f) << 8) | b[4];
    if (rx >= PW || ry >= PH) return false;   /* the odd 4095,4095 */
    /* Portrait, fitted to five taps on known targets (2026-11-30): raw Y
       counts up from the bottom and spans less than the panel (about 260
       at y 30, 51 at y 254); X is nearly as reported. */
    int px = 30 + (rx - 31) * 180 / 185;
    int py = 30 + (260 - ry) * 224 / 209;
    if (px < 0) px = 0;
    if (px > PW - 1) px = PW - 1;
    if (py < 0) py = 0;
    if (py > PH - 1) py = PH - 1;
    if (!landscape) {
        *x = px;
        *y = py;
    } else {
        /* MV|MX: a guess; the dots say whether it is right. */
        *x = py;
        *y = PW - 1 - px;
    }
    last_rx = rx;
    last_ry = ry;
    return true;
}

void app_main(void)
{
    ESP_LOGI(TAG, "ELECROW AI Camera V1.1 bring-up probe");
    const i2c_master_bus_config_t cfg = {
        .i2c_port = I2C_NUM_0, .sda_io_num = I2C_SDA, .scl_io_num = I2C_SCL,
        .clk_source = I2C_CLK_SRC_DEFAULT, .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    if (i2c_new_master_bus(&cfg, &bus) != ESP_OK) {
        ESP_LOGE(TAG, "I2C bus failed");
        return;
    }
    survey();
    if (!power_up()) {
        ESP_LOGE(TAG, "AW9523 power-up failed");
        return;
    }
    survey();
    if (!lcd_init()) {
        ESP_LOGE(TAG, "panel init failed");
        return;
    }
    pattern();
    backlight(200);
    ESP_LOGI(TAG, "pattern drawn: red TL, green TR, blue BL, white BR, yellow frame");

    tp = device(ADDR_TP);
    uint8_t id = 0;
    ESP_LOGI(TAG, "CST816 chip id %s 0x%02x (it may sleep until touched)",
             tp && rd(tp, 0xA7, &id, 1) ? "read" : "no answer,", id);
    {
        uint8_t v[4] = {0};
        rd(tp, 0xA8, v, 2);                       /* project id, fw version */
        uint8_t m = 0, irq = 0;
        rd(tp, 0xEC, &m, 1);                      /* MotionMask */
        rd(tp, 0xFA, &irq, 1);                    /* IrqCtl */
        ESP_LOGI(TAG, "CST816 project 0x%02x fw 0x%02x MotionMask 0x%02x IrqCtl 0x%02x",
                 v[0], v[1], m, irq);
        /* Volatile settings (a reset restores them): never auto-sleep, so
           every read is a real answer; an interrupt on touch, change and
           gesture. */
        const uint8_t nosleep[2] = {0xFE, 0x01}, irqs[2] = {0xFA, 0x70};
        i2c_master_transmit(tp, nosleep, 2, 20);
        i2c_master_transmit(tp, irqs, 2, 20);
        rd(tp, 0xFA, &irq, 1);
        ESP_LOGI(TAG, "CST816 auto-sleep off, IrqCtl now 0x%02x", irq);
    }
    const gpio_config_t ti = {.pin_bit_mask = 1ULL << 11, .mode = GPIO_MODE_INPUT,
                              .pull_up_en = GPIO_PULLUP_ENABLE};
    gpio_config(&ti);

    const gpio_config_t k = {.pin_bit_mask = 1ULL << KEY_BOOT, .mode = GPIO_MODE_INPUT,
                             .pull_up_en = GPIO_PULLUP_ENABLE};
    gpio_config(&k);

    bool was_down = false;
    int last_key = -1;
    for (;;) {
        int x, y;
        const bool down = touch_read(&x, &y);
        if (down && !was_down)
            ESP_LOGI(TAG, "down raw (%d,%d) -> %s (%d,%d)", last_rx, last_ry, landscape ? "L" : "P", x, y);
        if (down) {
            fill(x - 3, y - 3, 7, 7, YELLOW);
        } else if (was_down) {
            ESP_LOGI(TAG, "lift raw (%d,%d)", last_rx, last_ry);
        }
        was_down = down;
        const int key = gpio_get_level(KEY_BOOT);
        if (key != last_key) {
            ESP_LOGI(TAG, "BOOT key %s", key ? "up" : "pressed");
            if (last_key == 1 && key == 0) {
                set_orientation(!landscape);
                pattern();
            }
            last_key = key;
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}
