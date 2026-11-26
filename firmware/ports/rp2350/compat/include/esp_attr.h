/** RP2350 compat: esp_attr.h. There is no PSRAM and no IRAM/DRAM split, so
 * every placement attribute is empty: everything is internal SRAM. */
#ifndef LEEK_COMPAT_ESP_ATTR_H
#define LEEK_COMPAT_ESP_ATTR_H
#define IRAM_ATTR
#define DRAM_ATTR
#define EXT_RAM_BSS_ATTR
#define EXT_RAM_NOINIT_ATTR
#define RTC_NOINIT_ATTR
#define RTC_DATA_ATTR
#define WORD_ALIGNED_ATTR __attribute__((aligned(4)))
#endif
