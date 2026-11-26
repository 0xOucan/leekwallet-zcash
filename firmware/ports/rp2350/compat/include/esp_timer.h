/** RP2350 compat: esp_timer.h. Microseconds since boot, from the 64-bit
 * hardware timer (time_us_64), as esp_timer_get_time() is on the S3. */
#ifndef LEEK_COMPAT_ESP_TIMER_H
#define LEEK_COMPAT_ESP_TIMER_H
#include <stdint.h>
int64_t esp_timer_get_time(void);
#endif
