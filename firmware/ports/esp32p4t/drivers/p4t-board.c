/*
 * The ESP32-P4 touch board's side of the shared touch layer's hooks
 * (ports/touch/touch-board.h).
 */
#include "driver/gpio.h"
#include "p4t-pins.h"
#include "touch-board.h"

/* No camera driver yet (OV5647 over MIPI-CSI is a later step). */
uint8_t touch_board_camera_orientation(void) { return 0; }

/* BOOT (GPIO35, active low, external pull-up) is Back, as on the AI
   Camera. Read as an input only: it is a strapping pin and the CH343P's
   auto-program line, never driven. */
bool touch_board_back_key(void)
{
    static bool configured;
    if (!configured) {
        configured = true;
        gpio_config_t in = {.pin_bit_mask = 1ULL << P4T_BOOT_KEY, .mode = GPIO_MODE_INPUT};
        gpio_config(&in);
    }
    return gpio_get_level(P4T_BOOT_KEY) == 0;
}
