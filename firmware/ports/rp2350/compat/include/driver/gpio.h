/**
 * RP2350 compat: driver/gpio.h. board.h includes it for gpio_num_t and
 * GPIO_NUM_NC only; the port's drivers use the pico-sdk's hardware/gpio.h.
 */
#ifndef LEEK_COMPAT_DRIVER_GPIO_H
#define LEEK_COMPAT_DRIVER_GPIO_H
typedef int gpio_num_t;
#define GPIO_NUM_NC (-1)
#endif
