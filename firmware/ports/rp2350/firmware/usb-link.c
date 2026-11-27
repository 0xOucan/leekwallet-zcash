/*
 * The RP2350 image's USB: TinyUSB device, two CDC functions (usb-descriptors.c).
 *
 *   CDC 0  the protocol. compat's driver/usb_serial_jtag.h calls land here,
 *          so protocol.c is the ESP32's, byte for byte: same framing, same
 *          tasks, same locks.
 *   CDC 1  the log: a stdio driver, so printf and ESP_LOG reach it (and
 *          UART0 on GP32/33). Input on it is ignored.
 *
 * Every TinyUSB call is made under one mutex (TinyUSB's pico OS layer has
 * no FIFO locking of its own). The usb task runs tud_task(), woken by the
 * USB interrupt through tud_event_hook_cb(), and moves received protocol
 * bytes into a stream buffer that usb_serial_jtag_read_bytes() blocks on.
 *
 * Nothing waits for DTR: the desktop app opens the port with DTR off
 * (transport.rs), and TinyUSB sends without it.
 */
#include "usb-link.h"

#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include <stream_buffer.h>

#include "driver/usb_serial_jtag.h"
#include "pico/stdio.h"
#include "pico/stdio/driver.h"
#include "tusb.h"

#define CDC_PROTO 0
#define CDC_LOG   1

#define USB_TASK_STACK 3072
#define RX_STREAM_BYTES 4096

static SemaphoreHandle_t usb_mx;
static StreamBufferHandle_t rx_stream;
static TaskHandle_t usb_task_handle;
static volatile bool installed;

static void lock(void)   { xSemaphoreTakeRecursive(usb_mx, portMAX_DELAY); }
static void unlock(void) { xSemaphoreGiveRecursive(usb_mx); }

/* -------------------------------------------------------- TinyUSB side */

void tud_event_hook_cb(uint8_t rhport, uint32_t eventid, bool in_isr)
{
    (void)rhport;
    (void)eventid;
    if (!usb_task_handle || xTaskGetSchedulerState() != taskSCHEDULER_RUNNING) return;
    if (in_isr) {
        BaseType_t woken = pdFALSE;
        vTaskNotifyGiveFromISR(usb_task_handle, &woken);
        portYIELD_FROM_ISR(woken);
    } else {
        xTaskNotifyGive(usb_task_handle);
    }
}

/* Called from tud_task(), so with the mutex held. */
static void drain_rx(void)
{
    uint8_t buf[64];
    for (;;) {
        /* Only as much as the stream can take: what stays in TinyUSB's FIFO
         * is flow control back to the host, not a loss. */
        size_t room = xStreamBufferSpacesAvailable(rx_stream);
        if (room == 0) return;
        if (room > sizeof buf) room = sizeof buf;
        const uint32_t n = tud_cdc_n_read(CDC_PROTO, buf, (uint32_t)room);
        if (n == 0) return;
        if (installed) xStreamBufferSend(rx_stream, buf, n, 0);
    }
}

void tud_cdc_rx_cb(uint8_t itf)
{
    if (itf == CDC_PROTO) {
        drain_rx();
    } else {
        uint8_t sink[64];
        while (tud_cdc_n_read(itf, sink, sizeof sink)) { }
    }
}

static void usb_task(void *arg)
{
    (void)arg;
    for (;;) {
        lock();
        tud_task_ext(0, false);
        /* The stream may have had no room at the last callback. */
        if (tud_cdc_n_available(CDC_PROTO)) drain_rx();
        unlock();
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(5));
    }
}

/* Never more than the TX FIFO has room for. With DTR off (the desktop app
 * opens the port that way) TinyUSB makes its FIFO overwritable, so a plain
 * tud_cdc_n_write() would overwrite bytes the host has not read yet and cut
 * a frame. A host that takes nothing for STALL_MS is not reading: the rest
 * is dropped rather than the protocol task blocked forever. */
#define STALL_MS 2000

static uint32_t write_some(uint8_t itf, const uint8_t *p, uint32_t n)
{
    uint32_t room = tud_cdc_n_write_available(itf);
    if (n > room) n = room;
    const uint32_t w = n ? tud_cdc_n_write(itf, p, n) : 0;
    tud_cdc_n_write_flush(itf);
    return w;
}

/* ------------------------------------------------------------- the log */

static void log_out_chars(const char *buf, int len)
{
    /* Only from a task with USB up; before the scheduler, or from an
     * interrupt, the line still reaches UART0. Dropped, never waited for,
     * when nobody reads the log port. */
    if (!usb_mx || portCHECK_IF_IN_ISR() || xTaskGetSchedulerState() != taskSCHEDULER_RUNNING)
        return;
    lock();
    if (tud_cdc_n_connected(CDC_LOG)) {
        int sent = 0;
        for (int tries = 0; sent < len && tries < 20; tries++) {
            sent += (int)write_some(CDC_LOG, (const uint8_t *)buf + sent, (uint32_t)(len - sent));
            if (sent < len) {
                unlock();
                vTaskDelay(1);
                lock();
            }
        }
    }
    unlock();
}

static stdio_driver_t log_driver = {
    .out_chars = log_out_chars,
#if PICO_STDIO_ENABLE_CRLF_SUPPORT
    .crlf_enabled = true,
#endif
};

/* ------------------------------------------------------------ the start */

bool usb_link_start(void)
{
    usb_mx = xSemaphoreCreateRecursiveMutex();
    rx_stream = xStreamBufferCreate(RX_STREAM_BYTES, 1);
    if (!usb_mx || !rx_stream) return false;
    if (!tusb_init()) return false;
    if (xTaskCreate(usb_task, "usb", USB_TASK_STACK, NULL, configMAX_PRIORITIES - 3,
                    &usb_task_handle) != pdPASS)
        return false;
    stdio_set_driver_enabled(&log_driver, true);
    return true;
}

/* ------------------------------------- driver/usb_serial_jtag.h (CDC 0) */

esp_err_t usb_serial_jtag_driver_install(usb_serial_jtag_driver_config_t *config)
{
    (void)config;   /* the buffers are this file's */
    if (!rx_stream) return ESP_ERR_INVALID_STATE;
    installed = true;
    return ESP_OK;
}

int usb_serial_jtag_read_bytes(void *buf, size_t size, TickType_t ticks)
{
    if (!installed) {
        vTaskDelay(ticks ? ticks : 1);
        return 0;
    }
    const size_t n = xStreamBufferReceive(rx_stream, buf, size, ticks);
    if (n && usb_task_handle) xTaskNotifyGive(usb_task_handle);   /* room again */
    return (int)n;
}

int usb_serial_jtag_write_bytes(const void *src, size_t size, TickType_t ticks)
{
    const uint8_t *p = src;
    size_t sent = 0;
    const TickType_t start = xTaskGetTickCount();
    TickType_t progress = start;
    lock();
    while (sent < size) {
        if (!tud_mounted()) {
            sent = size;   /* no host: dropped, as an unplugged cable drops it */
            break;
        }
        const uint32_t n = write_some(CDC_PROTO, p + sent, (uint32_t)(size - sent));
        sent += n;
        if (sent < size) {
            const TickType_t now = xTaskGetTickCount();
            if (n) progress = now;
            if (ticks != portMAX_DELAY && now - start >= ticks) break;
            if (now - progress >= pdMS_TO_TICKS(STALL_MS)) {
                sent = size;   /* nobody is reading */
                break;
            }
            unlock();
            vTaskDelay(1);
            lock();
        }
    }
    unlock();
    return (int)sent;
}

esp_err_t usb_serial_jtag_wait_tx_done(TickType_t ticks)
{
    const TickType_t start = xTaskGetTickCount();
    for (;;) {
        lock();
        tud_cdc_n_write_flush(CDC_PROTO);
        const bool done = !tud_mounted() ||
                          tud_cdc_n_write_available(CDC_PROTO) >= CFG_TUD_CDC_TX_BUFSIZE;
        unlock();
        if (done) return ESP_OK;
        if (xTaskGetTickCount() - start >= ticks) return ESP_ERR_TIMEOUT;
        vTaskDelay(1);
    }
}
