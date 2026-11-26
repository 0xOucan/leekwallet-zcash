/** RP2350 compat: esp_system.h. esp_restart() is a watchdog reboot. */
#ifndef LEEK_COMPAT_ESP_SYSTEM_H
#define LEEK_COMPAT_ESP_SYSTEM_H
#include <stdint.h>
#include "esp_err.h"
void esp_restart(void) __attribute__((noreturn));
uint32_t esp_get_free_heap_size(void);
#endif
