/*
 * The P4 touch board's shared I2C bus (I2C0, ESP-IDF's i2c_master driver):
 * the FT6336 touch panel now; the camera's SCCB later. No PMIC register is
 * written: the panel, touch and camera run on the AXP2101's power-on rails.
 */
#ifndef LEEK_P4T_I2C_H
#define LEEK_P4T_I2C_H

#include <stdbool.h>
#include <stdint.h>

#include "driver/i2c_master.h"

/** Start the bus (once). */
bool p4t_i2c_init(void);
i2c_master_bus_handle_t p4t_i2c_bus(void);
/** A device on the bus at `addr` (7-bit), or NULL. */
i2c_master_dev_handle_t p4t_i2c_device(uint8_t addr);

/** Serialise the bus between tasks. Recursive. */
void p4t_i2c_lock(void);
void p4t_i2c_unlock(void);

#endif
