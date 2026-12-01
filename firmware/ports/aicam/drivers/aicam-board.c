/*
 * The AI Camera's side of the shared touch layer's hooks
 * (ports/touch/touch-board.h). The camera is src/camera.c (esp32-camera)
 * on its own SCCB bus, so nothing here is shared with it.
 */
#include "aicam-pins.h"
#include "driver/gpio.h"
#include "touch-board.h"

/* The GC2145 as it comes, neither mirrored nor flipped, as Elecrow's own
   firmware shows it. On this board camera.c turns the frames in software
   (the sensor ignores its flip bits), and until then the bench had been
   looking at exactly this picture whatever the setting. */
uint8_t touch_board_camera_orientation(void) { return 0; }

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
