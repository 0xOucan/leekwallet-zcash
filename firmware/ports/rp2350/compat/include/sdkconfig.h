/**
 * RP2350 compat: sdkconfig.h. There is no ESP-IDF Kconfig here, so no
 * CONFIG_* is set: ble.c, which includes this, builds its radio-less stubs.
 */
#ifndef LEEK_COMPAT_SDKCONFIG_H
#define LEEK_COMPAT_SDKCONFIG_H
#endif
