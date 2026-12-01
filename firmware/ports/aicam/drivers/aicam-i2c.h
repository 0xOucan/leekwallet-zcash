/*
 * The AI Camera's I2C0 bus (ESP-IDF's i2c_master driver): the AW9523B IO
 * expander, which switches the board's 3V3 rail and dims the backlight, and
 * the CST816T touch panel. The camera's SCCB is a separate bus (I2C1).
 *
 * Only AW9523 port 1's power, fill-light, backlight, touch-reset and amp
 * pins are ever written (aicam-pins.h); port 0 (the RGB LED and the rest)
 * is left as the chip resets it.
 */
#ifndef LEEK_AICAM_I2C_H
#define LEEK_AICAM_I2C_H

#include <stdbool.h>
#include <stdint.h>

#include "driver/i2c_master.h"

/** Start the bus (once). */
bool aicam_i2c_init(void);
/** A device on the bus at `addr` (7-bit), or NULL. */
i2c_master_dev_handle_t aicam_i2c_device(uint8_t addr);

/** Serialise the bus between tasks (touch polling, the backlight). Recursive. */
void aicam_i2c_lock(void);
void aicam_i2c_unlock(void);

/** Once: check the AW9523 (ID 0x23), switch the 3V3 rail on, take the touch
 *  panel out of reset, keep the amp muted and the fill light off, and put
 *  the backlight pin in LED mode, dark. Waits for the rail to settle. */
bool aicam_power_up(void);
/** Pulse the touch panel's reset (AW9523 P1_4) low for 10 ms, then wait
 *  for it to boot: it answers for a few seconds, then sleeps until touched. */
bool aicam_touch_reset(void);
/** Backlight, 0..1000 (per mille) of the AW9523's LED current. */
void aicam_backlight(uint16_t permille);

#endif
