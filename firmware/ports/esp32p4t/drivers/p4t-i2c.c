#include "p4t-i2c.h"

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "p4t-pins.h"

static const char *TAG = "p4t-i2c";

static i2c_master_bus_handle_t bus;
static SemaphoreHandle_t lock;

bool p4t_i2c_init(void)
{
    if (bus) return true;
    lock = xSemaphoreCreateRecursiveMutex();
    const i2c_master_bus_config_t cfg = {
        .i2c_port = I2C_NUM_0,
        .sda_io_num = P4T_I2C_SDA,
        .scl_io_num = P4T_I2C_SCL,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    const esp_err_t e = i2c_new_master_bus(&cfg, &bus);
    if (e != ESP_OK) {
        ESP_LOGE(TAG, "bus: %s", esp_err_to_name(e));
        bus = NULL;
        return false;
    }
    /* What answers, once, for the bench log: reads nothing, writes nothing. */
    static const uint8_t probe[] = {0x18, 0x34, 0x36, 0x38};
    for (size_t i = 0; i < sizeof probe; i++) {
        if (i2c_master_probe(bus, probe[i], 20) == ESP_OK) {
            ESP_LOGI(TAG, "0x%02X answers", probe[i]);
        }
    }
    return true;
}

i2c_master_bus_handle_t p4t_i2c_bus(void) { return bus; }

i2c_master_dev_handle_t p4t_i2c_device(uint8_t addr)
{
    if (!bus) return NULL;
    const i2c_device_config_t dc = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = addr,
        .scl_speed_hz = P4T_I2C_HZ,
    };
    i2c_master_dev_handle_t d = NULL;
    return i2c_master_bus_add_device(bus, &dc, &d) == ESP_OK ? d : NULL;
}

void p4t_i2c_lock(void)
{
    if (lock && xTaskGetSchedulerState() != taskSCHEDULER_NOT_STARTED)
        xSemaphoreTakeRecursive(lock, portMAX_DELAY);
}

void p4t_i2c_unlock(void)
{
    if (lock && xTaskGetSchedulerState() != taskSCHEDULER_NOT_STARTED)
        xSemaphoreGiveRecursive(lock);
}
