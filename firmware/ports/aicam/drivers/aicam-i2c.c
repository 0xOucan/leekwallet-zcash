/* See aicam-i2c.h. */
#include "aicam-i2c.h"

#include "aicam-pins.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

static const char *TAG = "aicam";

#define XFER_MS 20

static i2c_master_bus_handle_t bus;
static i2c_master_dev_handle_t aw;
static SemaphoreHandle_t lock;
static bool powered;

bool aicam_i2c_init(void)
{
    if (bus) return true;
    lock = xSemaphoreCreateRecursiveMutex();
    const i2c_master_bus_config_t cfg = {
        .i2c_port = I2C_NUM_0,
        .sda_io_num = AICAM_I2C_SDA,
        .scl_io_num = AICAM_I2C_SCL,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    const esp_err_t e = i2c_new_master_bus(&cfg, &bus);
    if (e != ESP_OK) {
        ESP_LOGE(TAG, "I2C bus: %s", esp_err_to_name(e));
        bus = NULL;
        return false;
    }
    return true;
}

i2c_master_dev_handle_t aicam_i2c_device(uint8_t addr)
{
    if (!bus) return NULL;
    const i2c_device_config_t dc = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = addr,
        .scl_speed_hz = AICAM_I2C_HZ,
    };
    i2c_master_dev_handle_t d = NULL;
    return i2c_master_bus_add_device(bus, &dc, &d) == ESP_OK ? d : NULL;
}

void aicam_i2c_lock(void)
{
    if (lock && xTaskGetSchedulerState() != taskSCHEDULER_NOT_STARTED)
        xSemaphoreTakeRecursive(lock, portMAX_DELAY);
}

void aicam_i2c_unlock(void)
{
    if (lock && xTaskGetSchedulerState() != taskSCHEDULER_NOT_STARTED)
        xSemaphoreGiveRecursive(lock);
}

/* AW9523B registers. */
#define AW_OUT1      0x03
#define AW_CFG0      0x04   /* 1 = input; both ports power up as OUTPUTS */
#define AW_CFG1      0x05   /* 1 = input */
#define AW_INTEN0    0x06   /* 1 = interrupt off */
#define AW_INTEN1    0x07
#define AW_ID        0x10   /* reads 0x23 */
#define AW_LEDMODE1  0x13   /* 0 = LED (current sink) mode */
#define AW_DIM_P1_3  0x23   /* P1_3's LED current, 0..255 */

static int aw_read(uint8_t reg)
{
    uint8_t v = 0;
    aicam_i2c_lock();
    const bool ok = i2c_master_transmit_receive(aw, &reg, 1, &v, 1, XFER_MS) == ESP_OK;
    aicam_i2c_unlock();
    return ok ? v : -1;
}

static bool aw_write(uint8_t reg, uint8_t v)
{
    const uint8_t b[2] = {reg, v};
    aicam_i2c_lock();
    const bool ok = i2c_master_transmit(aw, b, 2, XFER_MS) == ESP_OK;
    aicam_i2c_unlock();
    return ok;
}

bool aicam_power_up(void)
{
    if (powered) return true;
    if (!aicam_i2c_init()) return false;
    if (!aw) aw = aicam_i2c_device(AICAM_ADDR_AW9523);
    const int id = aw ? aw_read(AW_ID) : -1;
    if (id != 0x23) {
        ESP_LOGE(TAG, "AW9523 id 0x%02x, expected 0x23", id);
        return false;
    }
    /* Was the switched rail already on (a warm reset: the AW9523 is on the
       always-on supply and keeps its state), or is this a cold start? */
    const int out_before = aw_read(AW_OUT1), cfg_before = aw_read(AW_CFG1);
    const int cfg0_before = aw_read(AW_CFG0);
    ESP_LOGI(TAG, "AW9523 before: CFG0 0x%02x OUT1 0x%02x CFG1 0x%02x", cfg0_before, out_before,
             cfg_before);
    const bool rail_was_on = out_before >= 0 && cfg_before >= 0 &&
                             (out_before & AICAM_P1_PWR_EN) && !(cfg_before & AICAM_P1_PWR_EN);
    /* The latch first, then the directions: rail on, touch running, amp
       muted, fill light off. Every other port-1 pin stays an input. */
    const uint8_t outs = AICAM_P1_PWR_EN | AICAM_P1_FILL | AICAM_P1_TP_RST | AICAM_P1_AMP_OFF;
    /* Port 0 all inputs first, as Elecrow's firmware (Adafruit's begin())
       leaves it. The chip powers up with every pin an output, and one of
       port 0's holds the panel dark: the first wallet boot only worked
       because Elecrow's setting survived in the chip until the first
       unplug (2026-12-01). No interrupts. */
    bool ok = aw_write(AW_CFG0, 0xFF) && aw_write(AW_INTEN0, 0xFF) && aw_write(AW_INTEN1, 0xFF);
    ok = ok && aw_write(AW_OUT1, AICAM_P1_PWR_EN | AICAM_P1_TP_RST | AICAM_P1_AMP_OFF);
    ok = ok && aw_write(AW_CFG1, (uint8_t)(~outs & ~AICAM_P1_BL));
    /* The backlight pin in LED mode, dark until the first frame is drawn. */
    ok = ok && aw_write(AW_LEDMODE1, (uint8_t)~AICAM_P1_BL);
    ok = ok && aw_write(AW_DIM_P1_3, 0);
    if (!ok) {
        ESP_LOGE(TAG, "AW9523 power-up writes failed");
        return false;
    }
    /* The panel's reset is an RC on the switched rail: from cold it needs
       time to come out of reset before it takes a command, or it ignores
       the whole init and stays black (seen after the first unplug,
       2026-12-01). Elecrow's firmware waits ~400 ms here. */
    vTaskDelay(pdMS_TO_TICKS(rail_was_on ? 50 : 400));
    ESP_LOGI(TAG, "3V3 rail %s", rail_was_on ? "was on (warm reset)" : "switched on (cold start)");
    powered = true;
    return true;
}

bool aicam_touch_reset(void)
{
    if (!powered) return false;
    const int out = aw_read(AW_OUT1);
    if (out < 0) return false;
    bool ok = aw_write(AW_OUT1, (uint8_t)(out & ~AICAM_P1_TP_RST));
    vTaskDelay(pdMS_TO_TICKS(10));
    ok = aw_write(AW_OUT1, (uint8_t)(out | AICAM_P1_TP_RST)) && ok;
    vTaskDelay(pdMS_TO_TICKS(60));
    return ok;
}

void aicam_backlight(uint16_t permille)
{
    if (!powered) return;
    if (permille > 1000) permille = 1000;
    /* Elecrow's mapping: anything on is at least 55 of 255, below which
       this panel is as good as dark. */
    aw_write(AW_DIM_P1_3, permille ? (uint8_t)(55 + (uint32_t)permille * 200 / 1000) : 0);
}
