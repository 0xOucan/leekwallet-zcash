/**
 * RP2350: the FreeRTOS heap is newlib's, one heap for the kernel and the
 * firmware's malloc alike (so heap_caps_* report the whole of it).
 *
 * Not heap_3.c: it suspends the scheduler and then calls malloc, and
 * pico_malloc's mutex (PICO_USE_MALLOC_MUTEX) cannot be waited for with the
 * scheduler suspended. A task preempted inside malloc would leave the next
 * kernel allocation spinning forever. Here the mutex alone serialises.
 */
#include <stdlib.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

void *pvPortMalloc(size_t size)
{
    void *p = malloc(size);
#if configUSE_MALLOC_FAILED_HOOK
    if (!p) {
        extern void vApplicationMallocFailedHook(void);
        vApplicationMallocFailedHook();
    }
#endif
    return p;
}

void vPortFree(void *p)
{
    free(p);
}
