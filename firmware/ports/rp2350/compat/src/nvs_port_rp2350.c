/**
 * RP2350: the flash regions under nvs_compat.c (leek_flash_layout.h).
 *
 * Reads go through the XIP window; the SDK's flash_range_program/erase flush
 * the XIP cache afterwards, so a read after a write sees the chip. Writes run
 * inside flash_safe_execute(): XIP is off while the chip programs, so this
 * core must not execute from flash (interrupts off) and neither may the
 * other (core 1 is not started in this image; flash_safe_execute would lock
 * it out if it were). Data is copied to a RAM bounce page first, because a
 * source in flash (a const table) is unreadable while XIP is off.
 *
 * Interrupts are off for each program (~1 ms per page) and each sector erase
 * (~50 ms typ.); USB tolerates that, the device just answers late.
 */
#include "nvs_port.h"
#include "leek_flash_layout.h"
#include "leek_nvs_select.h"

#include <string.h>

#include "pico/stdlib.h"
#include "pico/flash.h"
#include "pico/mutex.h"
#include "hardware/flash.h"

_Static_assert(FLASH_PAGE_SIZE == KV_PAGE_SIZE, "store pages are flash pages");
_Static_assert(FLASH_SECTOR_SIZE == KV_SECTOR_SIZE, "store sectors are flash sectors");
_Static_assert(LEEK_NVS_SIZE / KV_SECTOR_SIZE <= KV_MAX_SECTORS, "store too big for the index");
_Static_assert(LEEK_FLASH_TOTAL_BYTES == PICO_FLASH_SIZE_BYTES, "board header flash size");

typedef struct { uint32_t base, size; } region;

static region regions[2] = {
    [LEEK_NVS_MAIN]    = { LEEK_NVS_OFFSET, LEEK_NVS_SIZE },
    [LEEK_NVS_SCRATCH] = { LEEK_NVS_SCRATCH_OFFSET, LEEK_NVS_SCRATCH_SIZE },
};
static int selected = LEEK_NVS_MAIN;

auto_init_recursive_mutex(nvs_lock);

static int rp_read(void *ctx, uint32_t off, void *buf, uint32_t len)
{
    const region *r = ctx;
    if (off > r->size || len > r->size - off) return -1;
    memcpy(buf, (const void *)(XIP_BASE + r->base + off), len);
    return 0;
}

typedef struct { uint32_t abs; const uint8_t *data; } prog_args;
static uint8_t bounce[FLASH_PAGE_SIZE];

static void do_program(void *p)
{
    const prog_args *a = p;
    flash_range_program(a->abs, a->data, FLASH_PAGE_SIZE);
}

static void do_erase(void *p)
{
    flash_range_erase(*(const uint32_t *)p, FLASH_SECTOR_SIZE);
}

static int rp_program(void *ctx, uint32_t off, const void *buf, uint32_t len)
{
    const region *r = ctx;
    if (off % FLASH_PAGE_SIZE || len % FLASH_PAGE_SIZE || off > r->size || len > r->size - off)
        return -1;
    for (uint32_t done = 0; done < len; done += FLASH_PAGE_SIZE) {
        memcpy(bounce, (const uint8_t *)buf + done, FLASH_PAGE_SIZE);
        prog_args a = { r->base + off + done, bounce };
        int rc = flash_safe_execute(do_program, &a, 100);
        if (rc != PICO_OK) return -1;
    }
    memset(bounce, 0, sizeof bounce);
    return 0;
}

static int rp_erase(void *ctx, uint32_t off)
{
    const region *r = ctx;
    if (off % FLASH_SECTOR_SIZE || off >= r->size) return -1;
    uint32_t abs = r->base + off;
    return flash_safe_execute(do_erase, &abs, 100) == PICO_OK ? 0 : -1;
}

static kv_flash flash_of(int which)
{
    return (kv_flash){ &regions[which], regions[which].size, rp_read, rp_program, rp_erase };
}

static kv_flash active;

const kv_flash *leek_nvs_port_flash(void)
{
    active = flash_of(selected);
    return &active;
}

void leek_nvs_port_lock(void)   { recursive_mutex_enter_blocking(&nvs_lock); }
void leek_nvs_port_unlock(void) { recursive_mutex_exit(&nvs_lock); }

int leek_nvs_select(int which)
{
    if (which != LEEK_NVS_MAIN && which != LEEK_NVS_SCRATCH) return -1;
    leek_nvs_port_lock();
    selected = which;
    leek_nvs_port_unlock();
    return 0;
}

uint32_t leek_nvs_region_base(int which)
{
    return (which == LEEK_NVS_SCRATCH ? regions[LEEK_NVS_SCRATCH] : regions[LEEK_NVS_MAIN]).base;
}
