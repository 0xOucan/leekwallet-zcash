/** RP2350 compat: nvs_flash.h. init mounts the store (erasing only sectors
 * that hold nothing), erase formats the whole region, deinit unmounts and
 * invalidates every open handle, as ESP-IDF's do. */
#ifndef LEEK_COMPAT_NVS_FLASH_H
#define LEEK_COMPAT_NVS_FLASH_H
#include "esp_err.h"
#include "nvs.h"
esp_err_t nvs_flash_init(void);
esp_err_t nvs_flash_deinit(void);
esp_err_t nvs_flash_erase(void);
#endif
