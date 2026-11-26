/**
 * RP2350: which reserved region nvs_flash_init() mounts. MAIN is the vault;
 * SCRATCH exists for leek_core_test, which runs its vault round trip there and
 * never mounts MAIN (a mount may erase torn sectors); it only reads MAIN raw
 * through XIP. Switch only between
 * nvs_flash_deinit() and the next nvs_flash_init().
 */
#ifndef LEEK_NVS_SELECT_H
#define LEEK_NVS_SELECT_H
#include <stdint.h>
enum { LEEK_NVS_MAIN = 0, LEEK_NVS_SCRATCH = 1 };
int      leek_nvs_select(int which);
uint32_t leek_nvs_region_base(int which);
#endif
