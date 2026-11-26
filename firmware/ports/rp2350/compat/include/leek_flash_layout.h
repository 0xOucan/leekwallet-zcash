/**
 * RP2350 flash map (16 MB QSPI, offsets from the start of flash, XIP 0x10000000).
 *
 *   0x000000 .. 0xEFFFFF   application image. The linker's FLASH region is
 *                          LEEK_FLASH_APP_LIMIT long (CMake sets
 *                          PICO_FLASH_SIZE_BYTES to it for the linker only),
 *                          so an image that grows past it fails to link
 *                          instead of overwriting the vault.
 *   0xF00000 .. 0xFE6FFF   unused, reserved for the port.
 *   0xFE7000 .. 0xFEEFFF   self-test scratch store (32 KB). leek_core_test runs
 *                          its vault round trip here; it never holds a vault.
 *   0xFEF000 .. 0xFFEFFF   NVS store (64 KB, 16 sectors): the vault.
 *   0xFFF000 .. 0xFFFFFF   final sector, never used. On A2 silicon the SDK's
 *                          UF2 workaround (PICO_RP2350_A2_SUPPORTED, picotool
 *                          --abs-block) writes a block there on every UF2
 *                          load, erasing the sector.
 *
 * Reflashing keeps the store: the bootrom's UF2 loader and `picotool load`
 * erase only the 4 KB sectors the image's blocks land in, and no image block
 * lands above LEEK_FLASH_APP_LIMIT (bar the A2 block in the final sector).
 * `picotool erase` (whole chip) or a nuke UF2 does destroy it.
 */
#ifndef LEEK_FLASH_LAYOUT_H
#define LEEK_FLASH_LAYOUT_H

#define LEEK_FLASH_TOTAL_BYTES   (16u * 1024u * 1024u)
#define LEEK_FLASH_SECTOR        4096u
#define LEEK_FLASH_APP_LIMIT     (15u * 1024u * 1024u)

#define LEEK_NVS_SIZE            (64u * 1024u)
#define LEEK_NVS_OFFSET          (LEEK_FLASH_TOTAL_BYTES - LEEK_FLASH_SECTOR - LEEK_NVS_SIZE)
#define LEEK_NVS_SCRATCH_SIZE    (32u * 1024u)
#define LEEK_NVS_SCRATCH_OFFSET  (LEEK_NVS_OFFSET - LEEK_NVS_SCRATCH_SIZE)

_Static_assert(LEEK_NVS_OFFSET + LEEK_NVS_SIZE <= LEEK_FLASH_TOTAL_BYTES - LEEK_FLASH_SECTOR,
               "the NVS store must never include the final flash sector "
               "(erased by the A2 UF2 workaround)");
_Static_assert(LEEK_NVS_SCRATCH_OFFSET + LEEK_NVS_SCRATCH_SIZE <= LEEK_NVS_OFFSET,
               "scratch and NVS regions overlap");
_Static_assert(LEEK_NVS_SCRATCH_OFFSET >= LEEK_FLASH_APP_LIMIT,
               "the stores must lie above the application's linker limit");
_Static_assert(LEEK_NVS_OFFSET % LEEK_FLASH_SECTOR == 0 &&
               LEEK_NVS_SCRATCH_OFFSET % LEEK_FLASH_SECTOR == 0,
               "stores must be sector aligned");

#if defined(LEEK_LINKER_FLASH_BYTES)
_Static_assert(LEEK_LINKER_FLASH_BYTES == LEEK_FLASH_APP_LIMIT,
               "CMake's linker flash size must equal LEEK_FLASH_APP_LIMIT");
#endif

#endif
