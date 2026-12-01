/**
 * RP2350 compat: logging, time, heap, restart and delays for the ESP-IDF
 * calls the portable core makes.
 */
#include "esp_err.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"
#include "esp_system.h"
#include "esp_rom_sys.h"

#include <malloc.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>

#include "pico/stdlib.h"
#include "pico/time.h"
#include "hardware/watchdog.h"

/* ------------------------------------------------------------------ log */

static esp_log_level_t log_level = ESP_LOG_INFO;
static vprintf_like_t log_sink = vprintf;

vprintf_like_t esp_log_set_vprintf(vprintf_like_t func)
{
    vprintf_like_t old = log_sink;
    log_sink = func ? func : vprintf;
    return old;
}

static void log_out(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    log_sink(fmt, ap);
    va_end(ap);
}

void esp_log_level_set(const char *tag, esp_log_level_t level)
{
    (void)tag;
    log_level = level;
}

void leek_log_write(esp_log_level_t level, const char *tag, const char *fmt, ...)
{
    if (level > log_level || level == ESP_LOG_NONE) return;
    static const char L[] = "NEWIDV";
    log_out("%c (%lu) %s: ", L[level], (unsigned long)(time_us_64() / 1000), tag ? tag : "?");
    va_list ap;
    va_start(ap, fmt);
    log_sink(fmt, ap);
    va_end(ap);
    log_out("\n");
}

const char *esp_err_to_name(esp_err_t code)
{
    switch (code) {
        case ESP_OK:                        return "ESP_OK";
        case ESP_FAIL:                      return "ESP_FAIL";
        case ESP_ERR_NO_MEM:                return "ESP_ERR_NO_MEM";
        case ESP_ERR_INVALID_ARG:           return "ESP_ERR_INVALID_ARG";
        case ESP_ERR_INVALID_STATE:         return "ESP_ERR_INVALID_STATE";
        case ESP_ERR_INVALID_SIZE:          return "ESP_ERR_INVALID_SIZE";
        case ESP_ERR_NOT_FOUND:             return "ESP_ERR_NOT_FOUND";
        case ESP_ERR_NOT_SUPPORTED:         return "ESP_ERR_NOT_SUPPORTED";
        case ESP_ERR_TIMEOUT:               return "ESP_ERR_TIMEOUT";
        case ESP_ERR_NVS_NOT_INITIALIZED:   return "ESP_ERR_NVS_NOT_INITIALIZED";
        case ESP_ERR_NVS_NOT_FOUND:         return "ESP_ERR_NVS_NOT_FOUND";
        case ESP_ERR_NVS_READ_ONLY:         return "ESP_ERR_NVS_READ_ONLY";
        case ESP_ERR_NVS_NOT_ENOUGH_SPACE:  return "ESP_ERR_NVS_NOT_ENOUGH_SPACE";
        case ESP_ERR_NVS_INVALID_NAME:      return "ESP_ERR_NVS_INVALID_NAME";
        case ESP_ERR_NVS_INVALID_HANDLE:    return "ESP_ERR_NVS_INVALID_HANDLE";
        case ESP_ERR_NVS_KEY_TOO_LONG:      return "ESP_ERR_NVS_KEY_TOO_LONG";
        case ESP_ERR_NVS_INVALID_LENGTH:    return "ESP_ERR_NVS_INVALID_LENGTH";
        case ESP_ERR_NVS_VALUE_TOO_LONG:    return "ESP_ERR_NVS_VALUE_TOO_LONG";
        case ESP_ERR_NVS_PART_NOT_FOUND:    return "ESP_ERR_NVS_PART_NOT_FOUND";
        default:                            return "ESP_ERR_UNKNOWN";
    }
}

void leek_esp_error_check_failed(esp_err_t rc, const char *file, int line, const char *expr)
{
    printf("ESP_ERROR_CHECK failed: %s (0x%x) at %s:%d: %s\n", esp_err_to_name(rc), (unsigned)rc,
           file, line, expr);
    abort();
}

/* ----------------------------------------------------------------- time */

int64_t esp_timer_get_time(void) { return (int64_t)time_us_64(); }

void esp_rom_delay_us(uint32_t us) { busy_wait_us_32(us); }

void esp_restart(void)
{
    watchdog_reboot(0, 0, 10);
    for (;;) tight_loop_contents();
}

/* ----------------------------------------------------------------- heap */

/* The heap is newlib's, between the end of .bss and the main stack. */
extern char __end__;            /* start of heap (linker) */
extern char __HeapLimit;        /* end of heap (linker) */

static size_t heap_free_now(void)
{
    struct mallinfo mi = mallinfo();
    /* arena: bytes newlib has taken from sbrk; fordblks: free inside it. */
    size_t total = (size_t)(&__HeapLimit - &__end__);
    size_t taken = (size_t)mi.arena;
    return (total > taken ? total - taken : 0) + (size_t)mi.fordblks;
}

static size_t heap_min_free = (size_t)-1;

static void note_low_water(void)
{
    size_t f = heap_free_now();
    if (f < heap_min_free) heap_min_free = f;
}

void *heap_caps_malloc(size_t size, uint32_t caps)
{
    /* No PSRAM: refuse rather than hand back internal RAM to a caller that
     * asked for external (see esp_heap_caps.h). */
    if (caps & MALLOC_CAP_SPIRAM) return NULL;
    void *p = malloc(size);
    note_low_water();
    return p;
}

void *heap_caps_calloc(size_t n, size_t size, uint32_t caps)
{
    if (caps & MALLOC_CAP_SPIRAM) return NULL;
    void *p = calloc(n, size);
    note_low_water();
    return p;
}

void heap_caps_free(void *p) { free(p); }

size_t heap_caps_get_free_size(uint32_t caps)
{
    return (caps & MALLOC_CAP_SPIRAM) ? 0 : heap_free_now();
}

size_t heap_caps_get_largest_free_block(uint32_t caps)
{
    /* newlib keeps no such figure; the untouched top of the heap is a lower
     * bound and, on this single-heap device, usually the answer. */
    if (caps & MALLOC_CAP_SPIRAM) return 0;
    struct mallinfo mi = mallinfo();
    size_t total = (size_t)(&__HeapLimit - &__end__);
    size_t top = total > (size_t)mi.arena ? total - (size_t)mi.arena : 0;
    return top > (size_t)mi.fordblks ? top : (size_t)mi.fordblks;
}

size_t heap_caps_get_minimum_free_size(uint32_t caps)
{
    if (caps & MALLOC_CAP_SPIRAM) return 0;
    note_low_water();
    return heap_min_free;
}

uint32_t esp_get_free_heap_size(void) { return (uint32_t)heap_free_now(); }
