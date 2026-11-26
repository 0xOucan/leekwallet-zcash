/* "freertos/semphr.h" for the touch demo, which has no RTOS: one thread, so
 * entropy.c's gate lock is always free. The wallet image links the real
 * kernel (compat/include/freertos/semphr.h). */
#pragma once
#include "FreeRTOS.h"
typedef void *SemaphoreHandle_t;
#define pdTRUE 1
#define pdMS_TO_TICKS(ms) (ms)
static inline SemaphoreHandle_t xSemaphoreCreateMutex(void)
{
    static int one;
    return &one;
}
static inline int xSemaphoreTake(SemaphoreHandle_t h, unsigned ticks) { (void)h; (void)ticks; return pdTRUE; }
static inline int xSemaphoreGive(SemaphoreHandle_t h) { (void)h; return pdTRUE; }
