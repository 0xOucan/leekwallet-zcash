/**
 * The RP2350 touch board's camera behind firmware/src/camera.h, plus what
 * only this board has to say (the sensor id, the capture numbers).
 *
 * ---------------------------------------------------------------------------
 * Integration (the firmware image, LEEK_HAS_CAMERA 1)
 *
 *  1. Build drivers/camera-rp2350.c, ov5640.c, ov5640-regs.c and
 *     dvp-capture.c INSTEAD of src/camera.c (never both: this file defines
 *     every camera_* function), and generate dvp-y8.pio's header:
 *       include(${LEEK_PORT}/drivers/camera.cmake)
 *       leek_rp2350_camera(<image target>)
 *     which also links hardware_pio, hardware_dma, hardware_pwm,
 *     hardware_i2c and hardware_clocks. quirc, viewfinder.c, scan-autoexp.c,
 *     scan-timing.c and camera-tune.c are already in leek_core.
 *  2. Set LEEK_HAS_CAMERA 1 in src/boards/rp2350t.h. Nothing else in src/
 *     changes: ui.c's colour-kit Scan screen (BOARD_HAS_SPI_PANEL) drives it
 *     through camera.h as on the S3 colour kit.
 *  3. Call camera_next_qr() from ONE task, the UI's (ui.c does). It decodes
 *     in the caller, so that task's stack needs ~12 KB on top of its own:
 *     quirc_decode() alone puts ~8.9 KB on it. There is no decode task:
 *     FreeRTOS runs on core 0 only (configNUMBER_OF_CORES 1) and
 *     PICO_FLASH_ASSUME_CORE1_SAFE forbids starting core 1, so the
 *     pipelining is between the DMA (capturing frame n+1) and the CPU
 *     (decoding frame n).
 *  4. The SCCB shares I2C1 with the FT6336. Both run on the UI task, so no
 *     lock is needed; if touch ever moves to its own task, override the weak
 *     camera_rp2350_bus_lock()/unlock() below with a mutex it also takes.
 *  5. RAM, all heap, all freed (zeroed first) by camera_stop(): 216,000 B
 *     (211 KiB) while scanning with the capture double buffer, 139,200 B
 *     (136 KiB) without it: quirc 91,524 (image 76,800 + struct 12,164 +
 *     flood fill 2,560), capture 76,800, decode scratch 12,876, viewfinder
 *     30,000, exposure sample 4,800. camtest's "camera_ram" is the measured
 *     figure. airgap.c's UR buffers (48 KiB) come on top. If the capture
 *     buffer's malloc fails the driver captures straight into quirc's image
 *     instead (no DMA/decode overlap); -DLEEK_CAM_CAPTURE_BUFS=1 forces it.
 *  6. Interrupts: shared handlers only (DMA_IRQ_1, a raw IO_BANK0 handler on
 *     VSYNC), PIO and DMA claimed free and released on stop.
 *
 * Power: PWDN (GP36) low to run, high on camera_stop()
 * (-DLEEK_CAM_PWDN_ON_STOP=0 keeps it on). The rails are the AXP2101's
 * power-on defaults; this driver never writes the PMIC.
 * ---------------------------------------------------------------------------
 */
#ifndef LEEK_RP2350_CAMERA_H
#define LEEK_RP2350_CAMERA_H

#include <stddef.h>
#include <stdint.h>

#include "camera.h"

typedef struct {
    uint16_t sensor_id;       /* 0x5640, or what answered, 0 for nothing */
    uint32_t xclk_hz;
    uint32_t pclk_hz;         /* expected from the PLL setting */
    uint8_t  capture_bufs;    /* 2: DMA overlaps the decode; 1: it does not */
    uint32_t frames;          /* frames processed since camera_start() */
    uint32_t vsyncs;          /* frames the sensor sent */
    uint32_t timeouts;        /* frames that never completed */
    uint32_t capture_us;      /* last frame: arm to DMA complete */
    uint32_t copy_us;         /* into quirc's image */
    uint32_t identify_us;     /* quirc_end() */
    uint32_t decode_us;       /* extract + decode, all codes */
    uint32_t preview_us;      /* last viewfinder render */
    size_t   ram_bytes;       /* heap the camera holds now */
} CameraRp2350Info;

void camera_rp2350_info(CameraRp2350Info *out);

/** The orientation (camera.h) codes decode at on this board, the one
 *  camera_start() uses until camera_set_orientation() changes it. */
uint8_t camera_rp2350_default_orientation(void);

/* Around every SCCB transfer. Weak no-ops; see the integration note. */
void camera_rp2350_bus_lock(void);
void camera_rp2350_bus_unlock(void);

#endif
