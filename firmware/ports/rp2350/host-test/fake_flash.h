/**
 * A NOR flash for the host, which can lose power in the middle of any program
 * or erase.
 *
 * Programming ANDs the new bytes into the old ones, as NOR does; asking for a
 * 0 -> 1 transition is counted as a violation (the store must never need one).
 * A cut tears the operation in flight: a program lands on a prefix of its
 * bytes, with the byte at the boundary half-programmed; an erase sets a prefix
 * of the sector to 0xFF and sets random bits in the rest. After a cut every
 * read, program and erase fails until ff_power_on(), the reboot.
 */
#ifndef FAKE_FLASH_H
#define FAKE_FLASH_H

#include <stdbool.h>
#include <stdint.h>
#include "kvstore.h"

typedef struct {
    uint8_t *mem;
    uint32_t size;
    long     ops;         /* programs + erases since ff_init */
    long     cut_at;      /* op number that is torn; 0 = never */
    int      tear;        /* 0: op applied not at all, 1: prefix, 2: prefix + noise */
    bool     dead;
    uint32_t rng;
    long     violations;
    long     erases, programs;
} fake_flash;

void ff_init(fake_flash *f, uint32_t size, uint32_t seed);
void ff_free(fake_flash *f);
void ff_cut_at(fake_flash *f, long op, int tear);
void ff_power_on(fake_flash *f);
kv_flash ff_ops(fake_flash *f);
bool ff_contains(const fake_flash *f, const void *needle, size_t len);

#endif
