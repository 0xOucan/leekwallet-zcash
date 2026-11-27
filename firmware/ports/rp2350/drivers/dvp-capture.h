/**
 * The OV5640's 8-bit DVP port on the RP2350: XCLK from PWM, one PIO state
 * machine (dvp-y8.pio) and one DMA channel, capturing Y8 frames into a
 * buffer in internal SRAM.
 *
 * One frame per dvp_capture_arm(): the state machine is restarted at a
 * VSYNC and the DMA stops after width x height bytes, so a frame is never
 * torn by the next one and the buffer is the caller's again the moment
 * dvp_capture_done() says so. Nothing here blocks.
 *
 * Interrupts, both shared handlers so the firmware's own stay theirs:
 * DMA_IRQ_1 for the completion time, IO_BANK0 (a raw handler on VSYNC) to
 * count the sensor's frames independently of how fast they are consumed.
 */
#ifndef LEEK_RP2350_DVP_CAPTURE_H
#define LEEK_RP2350_DVP_CAPTURE_H

#include <stdbool.h>
#include <stdint.h>

/** XCLK on PIN_CAM_XCLK at the highest 50%-duty PWM frequency not above
 *  `want_hz`; the frequency set. */
uint32_t dvp_xclk_start(uint32_t want_hz);
/** XCLK off, the pin driven low. */
void dvp_xclk_stop(void);

/** Claim a state machine and a DMA channel and set up the pins, for
 *  `width` x `height` (width a multiple of 4). False if none is free. */
bool dvp_capture_init(uint16_t width, uint16_t height);
/** Stop and release everything dvp_capture_init() took. */
void dvp_capture_deinit(void);

/** Start one frame into `dst` (width x height bytes, 4-byte aligned). */
void dvp_capture_arm(uint8_t *dst);
/** The armed frame is complete. `us`, if not NULL, gets arm to complete. */
bool dvp_capture_done(uint32_t *us);
/** Microseconds since the last arm (for a timeout). */
uint32_t dvp_capture_age_us(void);
/** Stop the armed frame, if any. */
void dvp_capture_abort(void);

/** VSYNC rising edges since dvp_capture_init(). */
uint32_t dvp_vsync_count(void);

#endif
