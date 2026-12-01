/*
 * The ESP32-S3 touch board's side of the shared touch layer's hooks
 * (ports/touch/touch-board.h).
 * Here the camera is src/camera.c (esp32-camera), whose SCCB is the
 * i2c_master bus touch also uses; that driver serialises the bus itself.
 */
#include "s3t-i2c.h"
#include "s3t-pins.h"
#include "touch-board.h"

/* src/camera.c starts at 2 (vflip), as Waveshare's demo sets this OV5640. */
uint8_t touch_board_camera_orientation(void) { return 2; }

/* PWR is the AXP2101's key (a long press, about 4 s, switches the board
   off); the IO expander mirrors it on EXIO6, high while pressed. A short
   press is Back. A failed read is "not pressed". */
bool touch_board_back_key(void)
{
    const int in = s3t_tca9554_inputs();
    return in >= 0 && (in & (1 << S3T_EXIO_PWR_KEY));
}
