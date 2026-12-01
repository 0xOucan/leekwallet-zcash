/*
 * The pico-sdk's USB reset interface, beside the image's two CDC ports
 * (usb-descriptors.c, interface 4): what `picotool load -x -f` and
 * `picotool reboot` use to put a running board into BOOTSEL, or to reboot
 * it, without the BOOT key. The same vendor interface and requests as
 * pico_stdio_usb's reset_interface.c, which this image cannot link because
 * it owns TinyUSB itself.
 *
 * A host that can reach it can reboot the board into the bootloader, as
 * esptool can an ESP32-S3 over USB-Serial-JTAG. The vault stays encrypted
 * under the PIN either way. Built when LEEK_USB_RESET_IFACE (CMake option,
 * on for now).
 *
 * No Microsoft OS 2.0 descriptor: Linux and macOS reach it through libusb
 * as is; picotool on Windows would need WinUSB bound to it (Zadig).
 */
#include "tusb.h"

#if LEEK_USB_RESET_IFACE

#include "device/usbd_pvt.h"
#include "hardware/watchdog.h"
#include "pico/bootrom.h"
#include "pico/usb_reset_interface.h"

static uint8_t itf_num;

static void resetd_init(void) {}

static void resetd_reset(uint8_t rhport)
{
    (void)rhport;
    itf_num = 0;
}

static uint16_t resetd_open(uint8_t rhport, tusb_desc_interface_t const *itf, uint16_t max_len)
{
    (void)rhport;
    TU_VERIFY(itf->bInterfaceClass == TUSB_CLASS_VENDOR_SPECIFIC &&
                  itf->bInterfaceSubClass == RESET_INTERFACE_SUBCLASS &&
                  itf->bInterfaceProtocol == RESET_INTERFACE_PROTOCOL,
              0);
    const uint16_t len = sizeof(tusb_desc_interface_t);
    TU_VERIFY(max_len >= len, 0);
    itf_num = itf->bInterfaceNumber;
    return len;
}

static bool resetd_control_xfer_cb(uint8_t rhport, uint8_t stage, tusb_control_request_t const *req)
{
    (void)rhport;
    if (stage != CONTROL_STAGE_SETUP) return true;
    if (req->wIndex != itf_num) return false;
    if (req->bRequest == RESET_REQUEST_BOOTSEL) {
        /* wValue's low bits: the bootrom interfaces to disable, as the SDK. */
        rom_reset_usb_boot_extra(-1, req->wValue & 0x7f, false);   /* does not return */
    }
    if (req->bRequest == RESET_REQUEST_FLASH) {
        watchdog_reboot(0, 0, 100);
        return true;
    }
    return false;
}

static bool resetd_xfer_cb(uint8_t rhport, uint8_t ep, xfer_result_t result, uint32_t n)
{
    (void)rhport;
    (void)ep;
    (void)result;
    (void)n;
    return true;
}

static usbd_class_driver_t const resetd_driver = {
#if CFG_TUSB_DEBUG >= 2
    .name = "RESET",
#endif
    .init = resetd_init,
    .reset = resetd_reset,
    .open = resetd_open,
    .control_xfer_cb = resetd_control_xfer_cb,
    .xfer_cb = resetd_xfer_cb,
    .sof = NULL,
};

usbd_class_driver_t const *usbd_app_driver_get_cb(uint8_t *driver_count)
{
    *driver_count = 1;
    return &resetd_driver;
}

#endif
