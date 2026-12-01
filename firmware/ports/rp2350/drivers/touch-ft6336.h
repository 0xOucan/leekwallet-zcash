/* FT6336U touch panel on the RP2350 touch board (I2C1, 0x38). */
#ifndef LEEK_RP2350_TOUCH_FT6336_H
#define LEEK_RP2350_TOUCH_FT6336_H

#include <stdbool.h>
#include <stdint.h>

bool touch_ft6336_init(void);
/** One reading in UI (landscape, 480x320) coordinates: true and the point if
 *  a finger is down, false if not or if the read failed. */
bool touch_ft6336_read(int *x, int *y);

#endif
