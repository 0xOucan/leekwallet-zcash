/*
 * LeekWallet Zcash on the Waveshare RP2350-Touch-LCD-3.5-C.
 *
 * The ESP32's app_main() (src/main.c), in the same order, on FreeRTOS on
 * core 0, with the panel first so that the look's boot screen (look.h)
 * shows each start-up check as it passes: panel, touch, RNG, the flash
 * store, the vault, the Zcash signer (the wipe resume and the worker are
 * where the ESP32 has them, relative to the wallet). Then the
 * secure-element hook (none), touch input, the UI, the transport, the
 * protocol endpoint and the UI task, which goes straight on to PIN setup or
 * unlock. What differs:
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
#include "freertos/queue.h"

#include "board.h"
#include "button.h"
#include "device-wipe.h"
#include "entropy.h"
#include "esp_timer.h"
#include "look.h"
#include "memzero.h"
#include "oled-st7796.h"
#include "rand.h"
#include "touch-board.h"
#include "version.h"
#include "zsign_c.h"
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
/* 16 KB of UI, plus ~12 KB for quirc, which decodes on this task
   (camera-rp2350.h: quirc_decode() alone takes ~8.9 KB). */
#define UI_STACK        (28 * 1024)

static StackType_t ui_stack_mem[UI_STACK / sizeof(StackType_t)];
static StaticTask_t ui_tcb;

static void report_memory(const char *when)
{
    ESP_LOGI(TAG, "RAM %s: heap %u free, largest block %u, lowest %u", when,
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL));
}

/* ------------------------------------------------------- boot screen */

/* The look's boot screen (look.h) with real checks, one line each, drawn as
 * each finishes: the panel, the touch controller, the RNG through the
 * entropy gate, the flash store's mount, the vault (readable, and a real
 * key derivation: the KDF benchmark), and the Zcash signer's known-answer
 * self test on its worker. A line never claims what was not checked. */
typedef struct {
    LookBootLine lines[LOOK_BOOT_LINES_MAX];
    int n;
    bool skipped;
    bool panel;
} Boot;

/* Wait out the rest of a step's `ms`, watching the glass: a tap skips the
 * pacing (never the checks). */
static void boot_pace(Boot *b, int64_t since_us, int ms)
{
    while (!b->skipped && esp_timer_get_time() - since_us < (int64_t)ms * 1000) {
        if (touch_board_touched()) b->skipped = true;
        else vTaskDelay(pdMS_TO_TICKS(10));
    }
}

static void boot_line(Boot *b, const char *label, bool ok, const char *ok_status,
                      int64_t since_us)
{
    b->lines[b->n] = ok ? (LookBootLine){label, ok_status, OLED_ROLE_OK}
                        : (LookBootLine){label, "FAIL", OLED_ROLE_DANGER};
    b->n++;
    ESP_LOGI(TAG, "Boot check %s: %s", label, b->lines[b->n - 1].status);
    boot_pace(b, since_us, LOOK_BOOT_STEP_MS);
    if (b->panel) {
        oled_st7796_draw_boot_step(b->lines, LOOK_BOOT_LINES_MAX, b->n,
                                   b->n * 1000 / LOOK_BOOT_LINES_MAX, "v" LEEK_FW_VERSION);
    }
}

static void zc_selftest_job(void *p) { *(int32_t *)p = zc_selftest(); }

static void boot_task(void *arg)
{
    (void)arg;
    ESP_LOGI(TAG, "========================================");
    ESP_LOGI(TAG, "LeekWallet - %s", BOARD_NAME);
    ESP_LOGI(TAG, "========================================");

    Boot b = {.n = 0};
    int64_t t0 = esp_timer_get_time();

    /* The panel first, so the checks are seen as they run. A missing
     * panel is not fatal: the protocol still answers, and nothing can be
     * approved without one. */
    b.panel = oled_i2c_init() == ESP_OK && oled_init() == ESP_OK;
    if (b.panel) {
        oled_st7796_draw_boot(b.lines, LOOK_BOOT_LINES_MAX, 0, 0, "v" LEEK_FW_VERSION);
    } else {
        ESP_LOGE(TAG, "No display found - continuing headless");
    }
    boot_line(&b, "Display", b.panel, "OK", t0);

    t0 = esp_timer_get_time();
    boot_line(&b, "Touch", touch_board_probe(), "OK", t0);

    t0 = esp_timer_get_time();
    {
        uint8_t probe[64];
        random_buffer(probe, sizeof probe);
        const bool rng = entropy_health_check(probe, sizeof probe) == ENTROPY_OK;
        memzero(probe, sizeof probe);
        boot_line(&b, "RNG", rng, "OK", t0);
    }

    /* The vault's region. MAIN is the default; said here so that nothing
     * can leave this image on the scratch store. Mounted as found: a store
     * that will not mount is reported (here, and by the UI), not erased. */
    t0 = esp_timer_get_time();
    leek_nvs_select(LEEK_NVS_MAIN);
    esp_err_t ret = nvs_flash_init();
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "NVS will not mount (%s); left as it is", esp_err_to_name(ret));
    } else {
        ESP_LOGI(TAG, "NVS initialized");
    }
    boot_line(&b, "Flash store", ret == ESP_OK, "OK", t0);

    t0 = esp_timer_get_time();
    wallet_init();
    if (device_wipe_resume()) {
        ESP_LOGW(TAG, "Completed a wipe that was interrupted by a power cut");
        wallet_init();
    }
    WalletStatus status = wallet_get_status();
    ESP_LOGI(TAG, "Wallet status: initialized=%d, password_set=%d, unlocked=%d",
             status.initialized, status.password_set, status.unlocked);
    vault_kdf_benchmark_ms();   /* a real key derivation, and its time */
    /* NEW: readable, nothing stored yet (first boot, or after a wipe). */
    boot_line(&b, "Vault", ret == ESP_OK && !wallet_storage_unreadable(),
              status.initialized ? "OK" : "NEW", t0);

    /* Before the UI and the protocol: either can ask for Zcash work as soon
     * as it runs (zcash-worker.h). */
    t0 = esp_timer_get_time();
    int32_t zc = -1;
    const bool worker = zcash_worker_start();
    if (!worker) {
        ESP_LOGE(TAG, "Zcash worker failed to start; Zcash features unavailable");
    } else if (!zcash_worker_run(zc_selftest_job, &zc)) {
        zc = -1;
    }
    boot_line(&b, "Zcash", worker && zc == 0, "OK", t0);

    t0 = esp_timer_get_time();
    boot_pace(&b, t0, LOOK_BOOT_HOLD_MS);
    /* The finger that skipped must lift (at most 1 s), so the first screen
     * does not take it too. */
    for (int k = 0; k < 100 && touch_board_touched(); k++) vTaskDelay(pdMS_TO_TICKS(10));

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

    report_memory("after start-up");
    TaskHandle_t ui_handle =
        xTaskCreateStatic(ui_task, "ui_task", UI_STACK, NULL, 5, ui_stack_mem, &ui_tcb);
    if (!ui_handle) {
        ESP_LOGE(TAG, "Failed to create UI task");
        vTaskDelete(NULL);
    }
    ESP_LOGI(TAG, "Initialization complete");

    /* The boot screen was the splash: straight on to PIN setup or unlock,
     * as OK on ui.c's splash does. The splash stays what the unlock screen
     * idles back to. */
    {
        const button_event_t ok = {.id = BUTTON_ACCEPT, .timestamp = esp_timer_get_time()};
        xQueueSend(button_get_queue(), &ok, 0);
    }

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
