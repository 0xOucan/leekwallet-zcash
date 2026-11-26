/** RP2350 compat: esp_rom_sys.h. Busy-wait delay, as the ROM's is. */
#ifndef LEEK_COMPAT_ESP_ROM_SYS_H
#define LEEK_COMPAT_ESP_ROM_SYS_H
#include <stdint.h>
void esp_rom_delay_us(uint32_t us);
#endif
