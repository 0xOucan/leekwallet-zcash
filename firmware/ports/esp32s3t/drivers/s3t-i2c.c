#include "s3t-i2c.h"

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "s3t-pins.h"

static const char *TAG = "s3t-i2c";

#define XFER_MS 20

static i2c_master_bus_handle_t bus;
static i2c_master_dev_handle_t tca;
static SemaphoreHandle_t lock;

bool s3t_i2c_init(void)
{
    if (bus) return true;
    lock = xSemaphoreCreateRecursiveMutex();
    const i2c_master_bus_config_t cfg = {
        .i2c_port = I2C_NUM_0,
        .sda_io_num = S3T_I2C_SDA,
        .scl_io_num = S3T_I2C_SCL,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    esp_err_t e = i2c_new_master_bus(&cfg, &bus);
    if (e != ESP_OK) {
        ESP_LOGE(TAG, "bus: %s", esp_err_to_name(e));
        bus = NULL;
        return false;
    }
    return true;
}

i2c_master_bus_handle_t s3t_i2c_bus(void) { return bus; }

i2c_master_dev_handle_t s3t_i2c_device(uint8_t addr)
{
    if (!bus) return NULL;
    const i2c_device_config_t dc = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = addr,
        .scl_speed_hz = S3T_I2C_HZ,
    };
    i2c_master_dev_handle_t d = NULL;
    return i2c_master_bus_add_device(bus, &dc, &d) == ESP_OK ? d : NULL;
}

bool s3t_i2c_present(uint8_t addr)
{
    if (!bus) return false;
    s3t_i2c_lock();
    const bool ok = i2c_master_probe(bus, addr, XFER_MS) == ESP_OK;
    s3t_i2c_unlock();
    return ok;
}

void s3t_i2c_lock(void)
{
    if (lock && xTaskGetSchedulerState() != taskSCHEDULER_NOT_STARTED)
        xSemaphoreTakeRecursive(lock, portMAX_DELAY);
}

void s3t_i2c_unlock(void)
{
    if (lock && xTaskGetSchedulerState() != taskSCHEDULER_NOT_STARTED)
        xSemaphoreGiveRecursive(lock);
}

/* TCA9554 registers. */
#define TCA_IN   0x00
#define TCA_OUT  0x01
#define TCA_CFG  0x03   /* 1 = input */

static bool tca_write(uint8_t reg, uint8_t v)
{
    const uint8_t b[2] = {reg, v};
    s3t_i2c_lock();
    const bool ok = i2c_master_transmit(tca, b, 2, XFER_MS) == ESP_OK;
    s3t_i2c_unlock();
    return ok;
}

int s3t_tca9554_inputs(void)
{
    if (!tca) tca = s3t_i2c_device(S3T_ADDR_TCA9554);
    if (!tca) return -1;
    uint8_t reg = TCA_IN, v = 0;
    s3t_i2c_lock();
    const bool ok = i2c_master_transmit_receive(tca, &reg, 1, &v, 1, XFER_MS) == ESP_OK;
    s3t_i2c_unlock();
    return ok ? v : -1;
}

bool s3t_tca9554_reset_panel(void)
{
    if (!tca) tca = s3t_i2c_device(S3T_ADDR_TCA9554);
    if (!tca) return false;
    const uint8_t rst = 1u << S3T_EXIO_LCD_RST;
    /* Output latch first (all high but reset), then make only EXIO1 an
       output: no other pin is ever driven. */
    if (!tca_write(TCA_OUT, (uint8_t)~rst)) return false;
    if (!tca_write(TCA_CFG, (uint8_t)~rst)) return false;
    vTaskDelay(pdMS_TO_TICKS(20));
    if (!tca_write(TCA_OUT, 0xFF)) return false;
    vTaskDelay(pdMS_TO_TICKS(120));
    return true;
}
