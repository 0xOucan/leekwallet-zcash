/** RP2350 compat: "freertos/FreeRTOS.h" -> the real kernel (Raspberry Pi's
 * RP2350_ARM_NTZ port). Angle brackets so this file does not find itself. */
#ifndef LEEK_COMPAT_FREERTOS_FREERTOS_H
#define LEEK_COMPAT_FREERTOS_FREERTOS_H
#include <FreeRTOS.h>

/* ESP-IDF's xPortCanYield(): true in a task with the scheduler running, the
 * only place a blocking take is allowed (protocol.c's log lock). A macro, so
 * that this header does not pull in task.h ahead of freertos/task.h's
 * byte-counting xTaskCreate; the caller includes freertos/task.h. */
#define xPortCanYield() \
    (!portCHECK_IF_IN_ISR() && xTaskGetSchedulerState() == taskSCHEDULER_RUNNING)
#endif
