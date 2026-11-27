/* The RP2350 image's USB device: protocol CDC + log CDC (usb-link.c). */
#ifndef LEEK_RP2350_USB_LINK_H
#define LEEK_RP2350_USB_LINK_H
#include <stdbool.h>
/** Bring up TinyUSB and its task, and the log's stdio driver. Before the
 *  scheduler starts. */
bool usb_link_start(void);
#endif
