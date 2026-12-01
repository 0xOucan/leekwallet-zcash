/**
 * RP2350 compat: esp_log.h. ESP_LOGx -> printf on stdio (USB CDC), as
 * "L (ms) tag: message". The level is runtime, default Info, like the S3's.
 */
#ifndef LEEK_COMPAT_ESP_LOG_H
#define LEEK_COMPAT_ESP_LOG_H

/* IDF's esp_log.h reaches <stdlib.h> through its own includes, and
 * src/rand_esp32.c calls abort() on that alone. */
#include <stdlib.h>
#include <stdarg.h>

typedef enum {
    ESP_LOG_NONE,
    ESP_LOG_ERROR,
    ESP_LOG_WARN,
    ESP_LOG_INFO,
    ESP_LOG_DEBUG,
    ESP_LOG_VERBOSE,
} esp_log_level_t;

void leek_log_write(esp_log_level_t level, const char *tag, const char *fmt, ...)
    __attribute__((format(printf, 3, 4)));
/* Where log lines go, as IDF's esp_log_set_vprintf: returns the previous
 * sink. The default is vprintf (stdio: UART0 and the log CDC interface). */
typedef int (*vprintf_like_t)(const char *fmt, va_list ap);
vprintf_like_t esp_log_set_vprintf(vprintf_like_t func);

/* Global only: the tag is accepted and ignored. */
void esp_log_level_set(const char *tag, esp_log_level_t level);

#define ESP_LOGE(tag, ...) leek_log_write(ESP_LOG_ERROR,   tag, __VA_ARGS__)
#define ESP_LOGW(tag, ...) leek_log_write(ESP_LOG_WARN,    tag, __VA_ARGS__)
#define ESP_LOGI(tag, ...) leek_log_write(ESP_LOG_INFO,    tag, __VA_ARGS__)
#define ESP_LOGD(tag, ...) leek_log_write(ESP_LOG_DEBUG,   tag, __VA_ARGS__)
#define ESP_LOGV(tag, ...) leek_log_write(ESP_LOG_VERBOSE, tag, __VA_ARGS__)

#endif
