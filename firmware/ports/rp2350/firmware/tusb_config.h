/*
 * TinyUSB configuration for the LeekWallet RP2350 image: a device with two
 * CDC-ACM functions (usb-link.c). Interface 0/1: the protocol. Interface
 * 2/3: the log. Interface 4, with LEEK_USB_RESET_IFACE: the pico-sdk reset
 * interface, an application class driver (usb-reset.c), not CFG_TUD_VENDOR.
 */
#ifndef LEEK_RP2350_TUSB_CONFIG_H
#define LEEK_RP2350_TUSB_CONFIG_H

#define CFG_TUSB_RHPORT0_MODE     (OPT_MODE_DEVICE | OPT_MODE_FULL_SPEED)
#ifndef CFG_TUSB_OS
#define CFG_TUSB_OS               OPT_OS_PICO
#endif
#define CFG_TUSB_MEM_ALIGN        __attribute__((aligned(4)))

#define CFG_TUD_ENABLED           1
#define CFG_TUD_ENDPOINT0_SIZE    64

#define CFG_TUD_CDC               2
#define CFG_TUD_MSC               0
#define CFG_TUD_HID               0
#define CFG_TUD_MIDI              0
#define CFG_TUD_VENDOR            0

/* Full speed: 64-byte packets. The FIFOs are larger so that a 512-byte
 * protocol chunk goes into the TX FIFO in one write. */
#define CFG_TUD_CDC_EP_BUFSIZE    64
#define CFG_TUD_CDC_RX_BUFSIZE    1024
#define CFG_TUD_CDC_TX_BUFSIZE    1024

#endif
