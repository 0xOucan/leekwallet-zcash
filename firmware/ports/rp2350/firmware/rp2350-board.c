/*
 * The RP2350 touch board's side of the shared touch layer's hooks
 * (ports/touch/touch-board.h), and of its camera driver's: the OV5640's
 * SCCB is on the touch panel's I2C1.
 */
#include "camera-rp2350.h"
#include "touch-board.h"

uint8_t touch_board_camera_orientation(void) { return camera_rp2350_default_orientation(); }

/* camera-rp2350.h's weak hooks. */
void camera_rp2350_bus_lock(void) { touch_board_bus_lock(); }
void camera_rp2350_bus_unlock(void) { touch_board_bus_unlock(); }
