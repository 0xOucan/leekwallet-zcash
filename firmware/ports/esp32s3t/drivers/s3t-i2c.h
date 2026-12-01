/*
 * The S3 touch board's shared I2C bus (I2C0, ESP-IDF's i2c_master driver,
 * which esp32-camera's SCCB joins through i2c_master_get_bus_handle()), and
 * the TCA9554 IO expander on it.
 *
 * No AXP2101 register is ever written here: the panel, backlight and touch
 * run on DCDC1, the ESP32's own supply, which is on from power-up.
 */
#ifndef LEEK_S3T_I2C_H
#define LEEK_S3T_I2C_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "driver/i2c_master.h"

/** Start the bus (once). */
bool s3t_i2c_init(void);
i2c_master_bus_handle_t s3t_i2c_bus(void);
/** A device on the bus at `addr` (7-bit), or NULL. */
i2c_master_dev_handle_t s3t_i2c_device(uint8_t addr);
/** True if something acknowledges `addr`: an address-only probe, no data. */
bool s3t_i2c_present(uint8_t addr);

/** Serialise the bus between tasks (touch polling, camera SCCB). Recursive. */
void s3t_i2c_lock(void);
void s3t_i2c_unlock(void);

/** Pulse the LCD and touch reset (EXIO1) low for 20 ms, then wait 120 ms.
 *  EXIO1 is left an output, driven high; every other pin stays an input. */
bool s3t_tca9554_reset_panel(void);
/** The expander's input port, or -1. */
int s3t_tca9554_inputs(void);

#endif
