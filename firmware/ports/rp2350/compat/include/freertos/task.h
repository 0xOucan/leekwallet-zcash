/**
 * RP2350 compat: "freertos/task.h" -> the real kernel's task.h, with one
 * translation.
 *
 * ESP-IDF's FreeRTOS counts task stacks in BYTES; vanilla FreeRTOS counts them
 * in StackType_t WORDS. The firmware is written for IDF: zcash-worker.c passes
 * ZCASH_WORKER_STACK (64 KB, bytes) alongside a static array of 64 KB / 4
 * words. Taken as words, that would be a 256 KB stack over a 64 KB array. So
 * the three calls that take or report a depth are wrapped here to convert,
 * and every portable caller keeps meaning what it means on the S3. The kernel
 * itself never includes this file (it includes <task.h>), so it is unaffected.
 */
#ifndef LEEK_COMPAT_FREERTOS_TASK_H
#define LEEK_COMPAT_FREERTOS_TASK_H

#include <FreeRTOS.h>
#include <task.h>

#define LEEK_STACK_WORDS(bytes) \
    ((configSTACK_DEPTH_TYPE)(((bytes) + sizeof(StackType_t) - 1) / sizeof(StackType_t)))

#define xTaskCreate(fn, name, bytes, arg, prio, out) \
    xTaskCreate((fn), (name), LEEK_STACK_WORDS(bytes), (arg), (prio), (out))
#define xTaskCreateStatic(fn, name, bytes, arg, prio, stack, tcb) \
    xTaskCreateStatic((fn), (name), LEEK_STACK_WORDS(bytes), (arg), (prio), (stack), (tcb))
/* Bytes free at the low-water mark, as IDF reports it. */
#define uxTaskGetStackHighWaterMark(task) \
    ((UBaseType_t)(uxTaskGetStackHighWaterMark(task) * sizeof(StackType_t)))

#endif
