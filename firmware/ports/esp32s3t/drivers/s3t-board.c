/*
 * The ESP32-S3 touch board's side of the hooks the shared touch layer
 * (ports/rp2350/firmware/touch-board.c) expects from a camera driver.
 * Here the camera is src/camera.c (esp32-camera), whose SCCB is the
 * i2c_master bus touch also uses; that driver serialises the bus itself.
 */
#include "camera-rp2350.h"

/* src/camera.c starts at 2 (vflip), as Waveshare's demo sets this OV5640. */
uint8_t camera_rp2350_default_orientation(void) { return 2; }
