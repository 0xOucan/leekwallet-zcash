/**
 * OV5640 over SCCB on the RP2350 touch board's shared I2C1 (GP34/35, with
 * the FT6336 at 0x38 and the AXP2101 at 0x34). Only address 0x3C is ever
 * written: this file never talks to the PMIC.
 *
 * The sensor answers only while XCLK runs (dvp-capture.h starts it first)
 * and PWDN (GP36) is low. Its rails (BLDO1 1.5 V, BLDO2 2.8 V) are the
 * AXP2101's power-on defaults on this board; nothing here changes them.
 *
 * Callers serialise the bus with the touch driver: on the firmware both run
 * on the UI task, and camera_rp2350_bus_lock() (camera-rp2350.h) is the hook
 * if that ever changes.
 */
#ifndef LEEK_RP2350_OV5640_H
#define LEEK_RP2350_OV5640_H

#include <stdbool.h>
#include <stdint.h>

#include "camera-tune.h"
#include "ov5640-regs.h"

/** I2C1 up if nobody brought it up yet (the touch driver usually has), and
 *  the bus freed if a reset left a slave holding SDA low. */
void ov5640_bus_init(void);

/** The chip id from 0x300A/0x300B, 0 if nothing answers. */
uint16_t ov5640_read_id(void);

/** Reset, load the default table, the window for `z`, Y8 and the PLL, and
 *  set mirror/flip from `orientation` (bit 0 hmirror, bit 1 vflip). False
 *  on any SCCB error. Takes about 0.5 s (the table's own settle times). */
bool ov5640_init_y8(const CameraZoom *z, uint8_t orientation);

/** A new window, live (esp32-camera's set_res_raw()); keeps orientation. */
bool ov5640_set_window(const CameraZoom *z);
bool ov5640_set_orientation(uint8_t orientation);

/** AE target, -5..5 (set_ae_level()). */
bool ov5640_set_ae_level(int level);

/** One register, a masked read-modify-write for mask != 0xFF, or a 16-bit
 *  big-endian pair (reg, reg + 1) for mask > 0xFF, like set_reg(). */
bool ov5640_write(uint16_t reg, uint8_t val);
int  ov5640_read(uint16_t reg);   /* -1 on error */
bool ov5640_set_reg(uint16_t reg, uint16_t mask, uint16_t val);

/** Exposure in lines and gain x10, read back (0 on error). */
void ov5640_exposure(unsigned *lines, unsigned *gain_x10);

#endif
