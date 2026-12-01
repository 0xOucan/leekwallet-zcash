/*
 * The AI Camera's side of the shared touch layer's hooks
 * (ports/touch/touch-board.h). The camera is src/camera.c (esp32-camera)
 * on its own SCCB bus, so nothing here is shared with it.
 */
#include "aicam-pins.h"
#include "driver/gpio.h"
#include "touch-board.h"

/* src/camera.c's starting orientation, 2 (vflip): what codes decode at on
   the other OV5640 boards. Elecrow's firmware sets neither flip, but only
   for a picture that looks right, which a mirrored one also does. To be
   checked on the bench with the Scan screen's MIRROR. */
uint8_t touch_board_camera_orientation(void) { return 2; }

/* BOOT (GPIO0, low = pressed, an external pull-up) is Back. Read as an
   input only: it is the ROM's download strap at reset, never driven. */
bool touch_board_back_key(void)
{
    static bool configured;
    if (!configured) {
        const gpio_config_t k = {.pin_bit_mask = 1ULL << AICAM_KEY_BOOT, .mode = GPIO_MODE_INPUT,
                                 .pull_up_en = GPIO_PULLUP_ENABLE};
        gpio_config(&k);
        configured = true;
    }
    return gpio_get_level(AICAM_KEY_BOOT) == 0;
}
