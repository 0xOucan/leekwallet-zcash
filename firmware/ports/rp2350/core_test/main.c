/**
 * leek_core_test: boots FreeRTOS on core 0, waits for the USB serial port to
 * be opened, runs the self-tests (selftests.c), then repeats the summary every
 * 20 s so a late terminal still sees it. Send 'r' to reboot and run again.
 */
#include <stdio.h>

#include "pico/stdlib.h"
#include "pico/stdio_usb.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "esp_system.h"
#include "zcash-worker.h"
#include "selftests.h"

#define TEST_TASK_STACK (24 * 1024)   /* bytes, as the firmware counts them */

static void test_task(void *arg)
{
    (void)arg;
    while (!stdio_usb_connected()) vTaskDelay(pdMS_TO_TICKS(100));
    vTaskDelay(pdMS_TO_TICKS(1500));   /* let the terminal settle */

    leek_selftests_run();

    for (;;) {
        for (int i = 0; i < 200; i++) {
            int c = getchar_timeout_us(0);
            if (c == 'r' || c == 'R') {
                printf("LEEKCORE rebooting\n");
                vTaskDelay(pdMS_TO_TICKS(100));
                esp_restart();
            }
            vTaskDelay(pdMS_TO_TICKS(100));
        }
        leek_selftests_print_summary();
    }
}

void vApplicationStackOverflowHook(TaskHandle_t task, char *name)
{
    (void)task;
    panic("stack overflow in task %s", name);
}

void vLeekAssertCalled(const char *file, int line)
{
    panic("configASSERT failed at %s:%d", file, line);
}

void vApplicationMallocFailedHook(void)
{
    panic("FreeRTOS malloc failed");
}

int main(void)
{
    stdio_init_all();

    /* The worker the firmware runs every Zcash job on, with the stack it has
     * on the S3 (ZCASH_WORKER_STACK), statically allocated. */
    if (!zcash_worker_start()) panic("zcash worker did not start");

    static StackType_t stack[TEST_TASK_STACK / sizeof(StackType_t)];
    static StaticTask_t tcb;
    xTaskCreateStatic(test_task, "selftest", TEST_TASK_STACK, NULL, 3, stack, &tcb);

    vTaskStartScheduler();
    panic("scheduler returned");
}
