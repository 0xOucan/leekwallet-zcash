#include "fake_flash.h"

#include <stdlib.h>
#include <string.h>

static uint32_t next(fake_flash *f)
{
    f->rng ^= f->rng << 13;
    f->rng ^= f->rng >> 17;
    f->rng ^= f->rng << 5;
    return f->rng;
}

void ff_init(fake_flash *f, uint32_t size, uint32_t seed)
{
    memset(f, 0, sizeof *f);
    f->mem = malloc(size);
    f->size = size;
    f->rng = seed ? seed : 1;
    /* A new chip: erased. */
    memset(f->mem, 0xFF, size);
}

void ff_free(fake_flash *f)
{
    free(f->mem);
    f->mem = NULL;
}

void ff_cut_at(fake_flash *f, long op, int tear)
{
    f->cut_at = op;
    f->tear = tear;
}

void ff_power_on(fake_flash *f)
{
    f->dead = false;
    f->cut_at = 0;
}

static int ff_read(void *ctx, uint32_t off, void *buf, uint32_t len)
{
    fake_flash *f = ctx;
    if (f->dead) return -1;
    if (off > f->size || len > f->size - off) abort();
    memcpy(buf, f->mem + off, len);
    return 0;
}

static int ff_program(void *ctx, uint32_t off, const void *buf, uint32_t len)
{
    fake_flash *f = ctx;
    if (f->dead) return -1;
    if (off % KV_PAGE_SIZE || len % KV_PAGE_SIZE || off > f->size || len > f->size - off) abort();
    f->ops++;
    f->programs++;
    const uint8_t *src = buf;
    uint32_t n = len;
    bool torn = f->cut_at && f->ops == f->cut_at;
    if (torn) n = f->tear ? next(f) % (len + 1) : 0;
    for (uint32_t i = 0; i < n; i++) {
        /* 0xFF is "leave this byte alone" (the commit-word pass, and every
         * page's unused tail). Any other byte must land exactly, which it
         * cannot where the cell already has a 0 the data wants as 1. */
        if (src[i] != 0xFF && (f->mem[off + i] & src[i]) != src[i]) f->violations++;
        f->mem[off + i] &= src[i];
    }
    if (torn) {
        if (f->tear && n < len) {
            /* The byte being programmed when the power went: some of its
             * cleared bits landed. */
            f->mem[off + n] &= (uint8_t)(src[n] | (next(f) & 0xFF));
        }
        f->dead = true;
        return -1;
    }
    return 0;
}

static int ff_erase(void *ctx, uint32_t off)
{
    fake_flash *f = ctx;
    if (f->dead) return -1;
    if (off % KV_SECTOR_SIZE || off >= f->size) abort();
    f->ops++;
    f->erases++;
    bool torn = f->cut_at && f->ops == f->cut_at;
    if (!torn) {
        memset(f->mem + off, 0xFF, KV_SECTOR_SIZE);
        return 0;
    }
    if (f->tear) {
        uint32_t n = next(f) % (KV_SECTOR_SIZE + 1);
        memset(f->mem + off, 0xFF, n);
        if (f->tear == 2) {
            /* Erase is not a sweep; the rest of the sector is part-way,
             * random bits already set. */
            for (uint32_t i = n; i < KV_SECTOR_SIZE; i++)
                if (next(f) % 4 == 0) f->mem[off + i] |= (uint8_t)next(f);
        }
    }
    f->dead = true;
    return -1;
}

kv_flash ff_ops(fake_flash *f)
{
    return (kv_flash){ f, f->size, ff_read, ff_program, ff_erase };
}

bool ff_contains(const fake_flash *f, const void *needle, size_t len)
{
    if (!len || len > f->size) return false;
    for (size_t i = 0; i + len <= f->size; i++) {
        if (memcmp(f->mem + i, needle, len) == 0) return true;
    }
    return false;
}
