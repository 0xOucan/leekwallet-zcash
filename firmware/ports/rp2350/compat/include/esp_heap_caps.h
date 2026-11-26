/**
 * RP2350 compat: esp_heap_caps.h.
 *
 * One heap, internal SRAM: newlib malloc behind pico_malloc's mutex. There is
 * no PSRAM on this board, so any request that includes MALLOC_CAP_SPIRAM
 * fails (NULL) rather than quietly landing in internal RAM. Every such call
 * site in the firmware holds public data and already handles NULL: zcash-sign.c
 * big_alloc (the PCZT) and airgap.c (scan buffers) fall back to internal
 * memory, as on QEMU and PSRAM-less S3 boards; ui.c draws the splash without
 * its tint. A caller that asked for PSRAM and silently got internal RAM is the
 * one case that could surprise someone, so it is the one this refuses.
 */
#ifndef LEEK_COMPAT_ESP_HEAP_CAPS_H
#define LEEK_COMPAT_ESP_HEAP_CAPS_H

#include <stddef.h>
#include <stdint.h>

#define MALLOC_CAP_EXEC     (1u << 0)
#define MALLOC_CAP_32BIT    (1u << 1)
#define MALLOC_CAP_8BIT     (1u << 2)
#define MALLOC_CAP_DMA      (1u << 3)
#define MALLOC_CAP_SPIRAM   (1u << 10)
#define MALLOC_CAP_INTERNAL (1u << 11)
#define MALLOC_CAP_DEFAULT  (1u << 12)

void  *heap_caps_malloc(size_t size, uint32_t caps);
void  *heap_caps_calloc(size_t n, size_t size, uint32_t caps);
void   heap_caps_free(void *p);
/* Internal heap figures; 0 for MALLOC_CAP_SPIRAM. */
size_t heap_caps_get_free_size(uint32_t caps);
size_t heap_caps_get_largest_free_block(uint32_t caps);
size_t heap_caps_get_minimum_free_size(uint32_t caps);

#endif
