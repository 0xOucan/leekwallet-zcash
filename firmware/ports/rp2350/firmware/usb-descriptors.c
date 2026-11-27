/*
 * USB descriptors for the LeekWallet RP2350 image: one composite device,
 * two CDC-ACM functions (IAD), full speed.
 *
 *   interfaces 0/1  "LeekWallet"      the framed protocol (protocol.c)
 *   interfaces 2/3  "LeekWallet log"  ESP_LOG output, read-only
 *   interface  4    "Reset"           the pico-sdk reset interface
 *                                     (usb-reset.c), when LEEK_USB_RESET_IFACE
 *
 * VID:PID is LEEK_USB_VID:LEEK_USB_PID (CMake), by default Raspberry Pi's
 * VID with the pico-sdk's own CDC PID, 2E8A:0009: what any pico-sdk serial
 * device uses, so it ranks a port, it never identifies the wallet (the
 * passkey does). The serial number is the flash chip's unique id, as the
 * SDK's stdio USB reports it.
 *
 * With the reset interface, `picotool load -x -f` reboots the running
 * board into BOOTSEL as it does the pico-sdk demos. Without it, hold BOOT
 * while resetting the board.
 */
#include <string.h>

#include "pico/unique_id.h"
#include "tusb.h"
#if LEEK_USB_RESET_IFACE
#include "pico/usb_reset_interface.h"
#endif

#ifndef LEEK_USB_VID
#  define LEEK_USB_VID 0x2E8A
#endif
#ifndef LEEK_USB_PID
#  define LEEK_USB_PID 0x0009
#endif

enum { ITF_PROTO_COMM, ITF_PROTO_DATA, ITF_LOG_COMM, ITF_LOG_DATA,
#if LEEK_USB_RESET_IFACE
       ITF_RESET,
#endif
       ITF_COUNT };
enum { STR_LANG, STR_MANUF, STR_PRODUCT, STR_SERIAL, STR_PROTO, STR_LOG, STR_RESET };

#define EP_PROTO_NOTIF 0x81
#define EP_PROTO_OUT   0x02
#define EP_PROTO_IN    0x82
#define EP_LOG_NOTIF   0x83
#define EP_LOG_OUT     0x04
#define EP_LOG_IN      0x84

static const tusb_desc_device_t device = {
    .bLength = sizeof(tusb_desc_device_t),
    .bDescriptorType = TUSB_DESC_DEVICE,
    .bcdUSB = 0x0200,
    /* Composite with IADs. */
    .bDeviceClass = TUSB_CLASS_MISC,
    .bDeviceSubClass = MISC_SUBCLASS_COMMON,
    .bDeviceProtocol = MISC_PROTOCOL_IAD,
    .bMaxPacketSize0 = CFG_TUD_ENDPOINT0_SIZE,
    .idVendor = LEEK_USB_VID,
    .idProduct = LEEK_USB_PID,
    .bcdDevice = 0x0100,
    .iManufacturer = STR_MANUF,
    .iProduct = STR_PRODUCT,
    .iSerialNumber = STR_SERIAL,
    .bNumConfigurations = 1,
};

const uint8_t *tud_descriptor_device_cb(void)
{
    return (const uint8_t *)&device;
}

#if LEEK_USB_RESET_IFACE
#define RESET_DESC_LEN 9
#else
#define RESET_DESC_LEN 0
#endif
#define CONFIG_LEN (TUD_CONFIG_DESC_LEN + 2 * TUD_CDC_DESC_LEN + RESET_DESC_LEN)

static const uint8_t configuration[] = {
    TUD_CONFIG_DESCRIPTOR(1, ITF_COUNT, 0, CONFIG_LEN, 0x80, 250),
    TUD_CDC_DESCRIPTOR(ITF_PROTO_COMM, STR_PROTO, EP_PROTO_NOTIF, 8, EP_PROTO_OUT, EP_PROTO_IN, 64),
    TUD_CDC_DESCRIPTOR(ITF_LOG_COMM, STR_LOG, EP_LOG_NOTIF, 8, EP_LOG_OUT, EP_LOG_IN, 64),
#if LEEK_USB_RESET_IFACE
    /* A vendor interface with no endpoints, as pico_stdio_usb's. */
    9, TUSB_DESC_INTERFACE, ITF_RESET, 0, 0, TUSB_CLASS_VENDOR_SPECIFIC,
    RESET_INTERFACE_SUBCLASS, RESET_INTERFACE_PROTOCOL, STR_RESET,
#endif
};
_Static_assert(sizeof configuration == CONFIG_LEN, "configuration descriptor length");

const uint8_t *tud_descriptor_configuration_cb(uint8_t index)
{
    (void)index;
    return configuration;
}

static const char *const strings[] = {
    [STR_MANUF] = "LeekWallet",
    [STR_PRODUCT] = "LeekWallet Zcash (RP2350)",
    [STR_PROTO] = "LeekWallet",
    [STR_LOG] = "LeekWallet log",
    [STR_RESET] = "Reset",
};

const uint16_t *tud_descriptor_string_cb(uint8_t index, uint16_t langid)
{
    (void)langid;
    static uint16_t out[1 + 32];
    char serial[2 * PICO_UNIQUE_BOARD_ID_SIZE_BYTES + 1];
    const char *s;
    size_t n;

    if (index == STR_LANG) {
        out[1] = 0x0409;
        n = 1;
    } else {
        if (index == STR_SERIAL) {
            pico_get_unique_board_id_string(serial, sizeof serial);
            s = serial;
        } else if (index < sizeof strings / sizeof strings[0] && strings[index]) {
            s = strings[index];
        } else {
            return NULL;
        }
        n = strlen(s);
        if (n > 32) n = 32;
        for (size_t i = 0; i < n; i++) out[1 + i] = (uint8_t)s[i];
    }
    out[0] = (uint16_t)((TUSB_DESC_STRING << 8) | (2 * n + 2));
    return out;
}
