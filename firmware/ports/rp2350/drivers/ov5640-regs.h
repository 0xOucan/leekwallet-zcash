/**
 * OV5640 register values for the RP2350 camera, as pure functions and tables
 * so the host suite can check them (host-test/test_camera_rp.c).
 *
 * The ESP32 kits get these from esp32-camera's ov5640.c (MIT, OpenMV /
 * Espressif). The RP2350 has no such driver, so this file carries the same
 * values: the default table, Y8, the QVGA window, the PLL, mirror/flip and
 * the AE target, each written exactly as that driver writes it, so the
 * sensor runs the timing the ESP32 kit's tuning (camera-tune.h,
 * scan-autoexp.h) was measured against. Nothing here touches hardware;
 * ov5640.c sends these over SCCB.
 */
#ifndef LEEK_RP2350_OV5640_REGS_H
#define LEEK_RP2350_OV5640_REGS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "camera-tune.h"

#define OV5640_SCCB_ADDR  0x3C
#define OV5640_PID        0x5640

/* A table entry: register, value. OV5640_REG_DELAY's value is a delay in ms;
   the table ends at OV5640_REG_END. */
typedef struct {
    uint16_t reg;
    uint16_t val;    /* a byte, or a delay's milliseconds */
} Ov5640Reg;

#define OV5640_REG_DELAY  0xFFFF
#define OV5640_REG_END    0x0000

/* esp32-camera's sensor_default_regs: software reset, PLL from XCLK, DVP
   outputs on, polarity 0x4740 = 0x21 (VSYNC pulses high at frame start, HREF
   high on a valid line, data on PCLK's rising edge; the Waveshare demo's PIO
   waits on exactly those edges on this board), ISP, AEC defaults, gamma,
   power on. Ends with its 300 ms settle. */
extern const Ov5640Reg OV5640_DEFAULT_REGS[];

/* Y8: one byte of luma per PCLK (FORMAT_CTRL 0x501F = 0, FORMAT_CTRL00
   0x4300 = 0x10). esp32-camera's sensor_fmt_grayscale. */
extern const Ov5640Reg OV5640_FMT_Y8[];

/* The writes of esp32-camera's set_res_raw() for one window (camera-tune.h's
   CameraZoom): array start/end, ISP offset, HTS/VTS, output size, then the
   ISP scale bit. `out` gets the register and value of each byte write, in
   order; returns how many (OV5640_WINDOW_WRITES), or 0 if `cap` is short.
   The scale bit is a read-modify-write of 0x5001, returned as the last entry
   with only bit 5 meaningful: the caller masks it in. */
#define OV5640_WINDOW_WRITES  21
size_t ov5640_window_regs(const CameraZoom *z, Ov5640Reg *out, size_t cap);

/* set_image_options(): mirror, flip and binning into the timing registers. */
typedef struct {
    uint8_t reg3820, reg3821, reg4514, reg4520, reg3814, reg3815;
} Ov5640ImageOpts;
void ov5640_image_opts(bool binning, bool vflip, bool hmirror, Ov5640ImageOpts *o);

/* set_ae_level(): the AEC target window for `level` -5..5 (out of range is
   clamped). out[] = 0x3A0F, 0x3A10, 0x3A1B, 0x3A1E, 0x3A11, 0x3A1F. */
#define OV5640_AE_REGS 6
extern const uint16_t OV5640_AE_REG_ADDR[OV5640_AE_REGS];
void ov5640_ae_level_regs(int level, uint8_t out[OV5640_AE_REGS]);

/* set_pll(false, 8, 1, 1, false, 1, true, 4), the driver's QVGA..HVGA PLL
   for every uncompressed format: 0x3039, 0x3034, 0x3035, 0x3036, 0x3037,
   0x3108, 0x3824, 0x460C, 0x3103. */
extern const Ov5640Reg OV5640_PLL_QVGA[];

/* The DVP pixel clock that PLL gives from `xclk_hz` (esp32-camera's
   calc_sysclk(): XCLK / prediv x mult / sysdiv x 2/5 / rootdiv / pclkdiv),
   so the capture side can say what PCLK to expect. */
uint32_t ov5640_pclk_hz(uint32_t xclk_hz);

/* What AEC/AGC settled on, from 0x3500-0x3502 and 0x350A/B (camera.c's
   sensor_exposure()): exposure in lines, real gain x10. */
void ov5640_exposure_decode(uint8_t e0, uint8_t e1, uint8_t e2, uint8_t g0, uint8_t g1,
                            unsigned *lines, unsigned *gain_x10);

/* ------------------------------------------------------------ capture math */

/* The PWM divider for XCLK: the even divisor of `sys_hz` (so the duty is
   exactly 50%) giving the highest frequency not above `want_hz`, at least 2.
   150 MHz, 20 MHz -> 8 (18.75 MHz). */
uint32_t dvp_xclk_div(uint32_t sys_hz, uint32_t want_hz);

/* Point-sample every `step`-th pixel of every `step`-th row of a w x h
   frame into out[(w / step) x (h / step)]. Point samples, not averages, so
   the share of clipped pixels survives (autoexp_measure()). */
void dvp_subsample(const uint8_t *frame, uint16_t w, uint16_t h, uint8_t step, uint8_t *out);

/* A box [x0, x1) x [y0, y1) in frame pixels to the subsampled image's,
   clamped to its w x h, never empty while the input overlaps it. */
void dvp_box_scale(int x0, int y0, int x1, int y1, uint8_t step, uint16_t sw, uint16_t sh,
                   int *ox0, int *oy0, int *ox1, int *oy1);

#endif
