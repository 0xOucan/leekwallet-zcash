/*
 * LeekWallet Zcash on the Waveshare RP2350-Touch-LCD-3.5-C.
 *
 * The ESP32's app_main() (src/main.c), in the same order, on FreeRTOS on
 * core 0: the store, the wallet, an interrupted wipe finished, the panel,
 * the secure-element hook (none), touch input, the UI, the transport, the
 * protocol endpoint, the Zcash worker, then the UI task. What differs:
 *
 *   - USB is TinyUSB with two CDC ports (usb-link.c): the protocol, and
 *     the log. The log also goes to UART0 on GP32 (TX) / GP33 (RX).
 *   - Input is the touch panel (touch-board.c), not GPIO keys.
 *   - The store is the MAIN region (compat/include/leek_flash_layout.h),
 *     never the self-test scratch, and never the last flash sector. It is
 *     mounted as found: a store that will not mount is reported by the UI,
 *     not erased.
 *   - No camera, SD card, radio or secure element yet (boards/rp2350t.h):
 *     their menus are hidden by the LEEK_HAS_* flags, and camera.c and
 *     ble.c build their no-hardware stubs.
 */
#include <stdio.h>

#include "pico/stdlib.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "board.h"
#include "button.h"
#include "device-wipe.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "leek-wallet.h"
#include "leek_nvs_select.h"
#include "nvs_flash.h"
#include "oled.h"
#include "protocol.h"
#include "se.h"
#include "transport.h"
#include "ui.h"
#include "usb-link.h"
#include "vault-kdf.h"
#include "zcash-worker.h"
#if LEEK_HAS_CAMERA
#include "airgap.h"
#endif

static const char *TAG = "leekwallet";

#define BOOT_TASK_STACK (16 * 1024)
#define UI_STACK        (16 * 1024)

static StackType_t ui_stack_mem[UI_STACK / sizeof(StackType_t)];
static StaticTask_t ui_tcb;

static void report_memory(const char *when)
{
    ESP_LOGI(TAG, "RAM %s: heap %u free, largest block %u, lowest %u", when,
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL));
}

static void boot_task(void *arg)
{
    (void)arg;
    ESP_LOGI(TAG, "========================================");
    ESP_LOGI(TAG, "LeekWallet - %s", BOARD_NAME);
    ESP_LOGI(TAG, "========================================");

    /* The vault's region. MAIN is the default; said here so that nothing
     * can leave this image on the scratch store. */
    leek_nvs_select(LEEK_NVS_MAIN);
    esp_err_t ret = nvs_flash_init();
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "NVS will not mount (%s); left as it is", esp_err_to_name(ret));
    } else {
        ESP_LOGI(TAG, "NVS initialized");
    }

    wallet_init();
    if (device_wipe_resume()) {
        ESP_LOGW(TAG, "Completed a wipe that was interrupted by a power cut");
        wallet_init();
    }
    WalletStatus status = wallet_get_status();
    ESP_LOGI(TAG, "Wallet status: initialized=%d, password_set=%d, unlocked=%d",
             status.initialized, status.password_set, status.unlocked);

    vault_kdf_benchmark_ms();

    if (oled_i2c_init() != ESP_OK || oled_init() != ESP_OK) {
        ESP_LOGE(TAG, "No display found - continuing headless");
    }

    {
        const se_status_t se = se_probe();
        static const char *const SE_STATUS[] = {"not fitted", "absent", "present", "fault"};
        ESP_LOGI(TAG, "Secure element: %s (%s)", se_name(),
                 (unsigned)se < 4 ? SE_STATUS[se] : "?");
    }

    if (button_init() != ESP_OK) {
        ESP_LOGE(TAG, "Touch input failed to start");
        vTaskDelete(NULL);
    }

    ui_init();

    /* Before protocol_start(), as on the ESP32: no frame is answered until
     * a transport is chosen. USB only here (no radio). */
    transport_init();
    protocol_start();

#if LEEK_HAS_CAMERA
    airgap_start();
#endif

    if (!zcash_worker_start()) {
        ESP_LOGE(TAG, "Zcash worker failed to start; Zcash features unavailable");
    }

    report_memory("after start-up");
    TaskHandle_t ui_handle =
        xTaskCreateStatic(ui_task, "ui_task", UI_STACK, NULL, 5, ui_stack_mem, &ui_tcb);
    if (!ui_handle) {
        ESP_LOGE(TAG, "Failed to create UI task");
        vTaskDelete(NULL);
    }
    ESP_LOGI(TAG, "Initialization complete");

    /* Once the UI has settled: what is left for the camera's scan buffers
     * (the heap) and how deep the stacks went. */
    vTaskDelay(pdMS_TO_TICKS(5000));
    report_memory("at idle");
    ESP_LOGI(TAG, "Stack headroom (bytes): ui %u, boot %u",
             (unsigned)uxTaskGetStackHighWaterMark(ui_handle),
             (unsigned)uxTaskGetStackHighWaterMark(NULL));
    vTaskDelete(NULL);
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
    stdio_init_all();   /* UART0, GP32/GP33 */
    if (!usb_link_start()) panic("USB did not start");
    if (xTaskCreate(boot_task, "boot", BOOT_TASK_STACK, NULL, 4, NULL) != pdPASS) {
        panic("boot task did not start");
    }
    vTaskStartScheduler();
    panic("scheduler returned");
}
