/**
 * What nvs_compat.c needs from a platform: the flash region it mounts and a
 * lock. The RP2350 port (compat/src/nvs_port_rp2350.c) binds the reserved
 * flash regions and a pico recursive mutex; the host suite binds a fake flash
 * and no lock.
 */
#ifndef LEEK_NVS_PORT_H
#define LEEK_NVS_PORT_H

#include "kvstore.h"

/* The region nvs_flash_init() mounts. Read at init, so a port may switch it
 * between a deinit and the next init (the self-test's scratch region). */
const kv_flash *leek_nvs_port_flash(void);
void leek_nvs_port_lock(void);
void leek_nvs_port_unlock(void);

/* For the self-test and the host suite: the mounted store, or NULL. */
kv_store *leek_nvs_store(void);

#endif
