/**
 * RP2350 compat: driver/usb_serial_jtag.h, the calls src/protocol.c makes,
 * on the protocol CDC interface of the port's TinyUSB device
 * (ports/rp2350/firmware/usb-link.c). Logs never go there: they have their
 * own CDC interface, and UART0.
 */
#ifndef LEEK_COMPAT_DRIVER_USB_SERIAL_JTAG_H
#define LEEK_COMPAT_DRIVER_USB_SERIAL_JTAG_H

#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"
#include "freertos/FreeRTOS.h"

typedef struct {
    uint32_t tx_buffer_size;
    uint32_t rx_buffer_size;
} usb_serial_jtag_driver_config_t;

#define USB_SERIAL_JTAG_DRIVER_CONFIG_DEFAULT() \
    ((usb_serial_jtag_driver_config_t){ .tx_buffer_size = 256, .rx_buffer_size = 256 })

esp_err_t usb_serial_jtag_driver_install(usb_serial_jtag_driver_config_t *config);
int usb_serial_jtag_write_bytes(const void *src, size_t size, TickType_t ticks);
int usb_serial_jtag_read_bytes(void *buf, size_t size, TickType_t ticks);
esp_err_t usb_serial_jtag_wait_tx_done(TickType_t ticks);

#endif
