/**
 * FreeRTOS for the LeekWallet RP2350 port: Raspberry Pi's RP2350_ARM_NTZ port,
 * ONE core (core 0).
 *
 * Single core on purpose: the firmware's tasks (UI, protocol, the Zcash
 * worker) were written for one-at-a-time scheduling of shared state behind
 * mutexes, nothing in the core wants a second CPU, and with core 1 stopped
 * flash_safe_execute() only has to mask interrupts on this one. SMP can come
 * later if the signer is ever split across cores.
 *
 * Priorities run to 25 as in ESP-IDF, so the firmware's numbers (worker 4,
 * UI 5, buttons 6) mean the same. Stacks are given in bytes by the firmware
 * and converted in compat/include/freertos/task.h.
 */
#ifndef FREERTOS_CONFIG_H
#define FREERTOS_CONFIG_H

#define configNUMBER_OF_CORES                   1
#define configUSE_CORE_AFFINITY                 0
#define configTICK_CORE                         0
#define configRUN_MULTIPLE_PRIORITIES           0

#define configUSE_PREEMPTION                    1
#define configUSE_TICKLESS_IDLE                 0
#define configUSE_IDLE_HOOK                     0
#define configUSE_TICK_HOOK                     0
#define configTICK_RATE_HZ                      ((TickType_t)1000)
#define configMAX_PRIORITIES                    25
#define configMINIMAL_STACK_SIZE                ((configSTACK_DEPTH_TYPE)256)
#define configTICK_TYPE_WIDTH_IN_BITS           TICK_TYPE_WIDTH_32_BITS
#define configIDLE_SHOULD_YIELD                 1
#define configSTACK_DEPTH_TYPE                  uint32_t
#define configMAX_TASK_NAME_LEN                 16

#define configUSE_MUTEXES                       1
#define configUSE_RECURSIVE_MUTEXES             1
#define configUSE_COUNTING_SEMAPHORES           1
#define configQUEUE_REGISTRY_SIZE               8
#define configUSE_QUEUE_SETS                    0
#define configUSE_TIME_SLICING                  1
#define configUSE_NEWLIB_REENTRANT              0
#define configENABLE_BACKWARD_COMPATIBILITY     1
#define configNUM_THREAD_LOCAL_STORAGE_POINTERS 1

/* Memory: static for the firmware's fixed tasks (zcash-worker.c), dynamic
 * through newlib malloc (compat/src/freertos_heap.c, not heap_3), so there
 * is one heap to account for. */
#define configSUPPORT_STATIC_ALLOCATION         1
#define configSUPPORT_DYNAMIC_ALLOCATION        1
#define configKERNEL_PROVIDED_STATIC_MEMORY     1
#define configAPPLICATION_ALLOCATED_HEAP        0

#define configCHECK_FOR_STACK_OVERFLOW          2
#define configUSE_MALLOC_FAILED_HOOK            1
#define configUSE_TRACE_FACILITY                1
#define configUSE_STATS_FORMATTING_FUNCTIONS    0
#define configGENERATE_RUN_TIME_STATS           0

#define configUSE_CO_ROUTINES                   0
#define configUSE_TIMERS                        1
#define configTIMER_TASK_PRIORITY               (configMAX_PRIORITIES - 1)
#define configTIMER_QUEUE_LENGTH                10
#define configTIMER_TASK_STACK_DEPTH            1024

/* Required by the RP2350 port (its README): no MPU, no TrustZone split,
 * everything in the secure state; FPU state saved per task. */
#define configENABLE_MPU                        0
#define configENABLE_TRUSTZONE                  0
#define configRUN_FREERTOS_SECURE_ONLY          1
#define configENABLE_FPU                        1
#define configMAX_SYSCALL_INTERRUPT_PRIORITY    16

#define configSUPPORT_PICO_SYNC_INTEROP         1
#define configSUPPORT_PICO_TIME_INTEROP         1

/* Active in Release too: a kernel invariant broken on a wallet is a stop,
 * not a shrug. vLeekAssertCalled() (core_test/main.c) panics with the place. */
#ifndef __ASSEMBLER__
void vLeekAssertCalled(const char *file, int line);
#endif
#define configASSERT(x)                         do { if (!(x)) vLeekAssertCalled(__FILE__, __LINE__); } while (0)

#define INCLUDE_vTaskPrioritySet                1
#define INCLUDE_uxTaskPriorityGet               1
#define INCLUDE_vTaskDelete                     1
#define INCLUDE_vTaskSuspend                    1
#define INCLUDE_vTaskDelayUntil                 1
#define INCLUDE_vTaskDelay                      1
#define INCLUDE_xTaskGetSchedulerState          1
#define INCLUDE_xTaskGetCurrentTaskHandle       1
#define INCLUDE_uxTaskGetStackHighWaterMark     1
#define INCLUDE_xTaskGetIdleTaskHandle          1
#define INCLUDE_eTaskGetState                   1
#define INCLUDE_xTimerPendFunctionCall          1
#define INCLUDE_xTaskAbortDelay                 1
#define INCLUDE_xTaskGetHandle                  1
#define INCLUDE_xTaskResumeFromISR              1
#define INCLUDE_xQueueGetMutexHolder            1

#endif
