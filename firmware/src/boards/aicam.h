/*
 * ELECROW AI Camera V1.1: ESP32-S3 (16 MB flash, 8 MB octal PSRAM), a 1.83"
 * 240x284 ST7789 in portrait, a CST816T touch panel, an OV5640 on DVP, an
 * AW9523B IO expander, microSD, a PDM mic and a speaker amp.
 *
 * The touch UI (ports/touch) at 240x284 (touch-panel.h: -DLEEK_PANEL_W/H
 * from platformio.ini) over this board's drivers (ports/aicam/drivers).
 * Touch only, plus BOOT as Back. The wiring lives once, in
 * ports/aicam/drivers/aicam-pins.h.
 *
 * The host link is UART0 through the board's CH340K (src/protocol.c,
 * LEEK_PROTOCOL_UART): its USB-C port is the only one, and the S3's native
 * USB pins are camera data lines.
 *
 * Not used yet: microSD (SPI here; sdcard.c drives SDMMC), the mic, the amp
 * (kept muted), the fill light (kept off), the RGB LED.
 *
 * First pass (no LEEK_BOARD_PINS): the name, the usual kit, what fits. Second
 * pass: the pins.
 */
#ifndef LEEK_BOARD_PINS
#define BOARD_NAME              "AI Camera 1.83"
#define BOARD_MODEL             "LeekWallet-AICAM"
#define BOARD_DEFAULT_DISPLAY   LEEK_DISPLAY_ST7796   /* the touch renderer */
#define BOARD_DEFAULT_INPUT     LEEK_INPUT_TOUCH
#define BOARD_SUPPORTS_DISPLAY(d)  ((d) == LEEK_DISPLAY_ST7796)
#define BOARD_SUPPORTS_INPUT(i)    ((i) == LEEK_INPUT_TOUCH)
#else /* LEEK_BOARD_PINS */

#include "aicam-pins.h"

/* LCD: ST7789, SPI3, write-only; no reset line. */
#define PIN_DISPLAY_SCLK        AICAM_LCD_SCLK
#define PIN_DISPLAY_MOSI        AICAM_LCD_MOSI
#define PIN_DISPLAY_DC          AICAM_LCD_DC
#define PIN_DISPLAY_CS          AICAM_LCD_CS
#define PIN_DISPLAY_BLK         (-1)              /* the AW9523's LED pin */
#define PIN_DISPLAY_RESET       (-1)

#define BOARD_PANEL_WIDTH       240
#define BOARD_PANEL_HEIGHT      284

/* I2C0: the AW9523B and the touch panel. */
#define PIN_I2C_SDA             AICAM_I2C_SDA
#define PIN_I2C_SCL             AICAM_I2C_SCL
#define BOARD_TOUCH_ADDR        AICAM_ADDR_CST816

/* No knob keys: everything is on the glass, and BOOT is Back
   (ports/aicam/drivers/aicam-board.c). */
#define PIN_BUTTON_UP           GPIO_NUM_NC
#define PIN_BUTTON_DOWN         GPIO_NUM_NC
#define PIN_BUTTON_CANCEL       GPIO_NUM_NC
#define PIN_BUTTON_ACCEPT       GPIO_NUM_NC

/* Camera: OV5640, 8-bit DVP, SCCB on its own pins (I2C1, sdkconfig.elecrow).
   No PWDN or RESET: it is powered by the AW9523's switched rail. */
#define PIN_CAM_PWDN            (-1)
#define PIN_CAM_RESET           (-1)
#define PIN_CAM_XCLK            AICAM_CAM_XCLK
#define PIN_CAM_SIOD            AICAM_CAM_SIOD
#define PIN_CAM_SIOC            AICAM_CAM_SIOC
#define PIN_CAM_D0              AICAM_CAM_D0
#define PIN_CAM_D1              AICAM_CAM_D1
#define PIN_CAM_D2              AICAM_CAM_D2
#define PIN_CAM_D3              AICAM_CAM_D3
#define PIN_CAM_D4              AICAM_CAM_D4
#define PIN_CAM_D5              AICAM_CAM_D5
#define PIN_CAM_D6              AICAM_CAM_D6
#define PIN_CAM_D7              AICAM_CAM_D7
#define PIN_CAM_VSYNC           AICAM_CAM_VSYNC
#define PIN_CAM_HREF            AICAM_CAM_HREF
#define PIN_CAM_PCLK            AICAM_CAM_PCLK
/* The picture as the sensor gives it (touch_board_camera_orientation()). */
#define BOARD_CAM_ORIENTATION   0
#define BOARD_CAM_XCLK_HZ       10000000

#define PIN_PIXELS              GPIO_NUM_NC
#define PIXEL_COUNT             0
#define LEEK_HAS_CAMERA         1
#define LEEK_HAS_ZCASH          1
#define LEEK_HAS_SDCARD         0
/* Lock from the screen, as on the other touch boards: a padlock in the title row. */
#define BOARD_LOCK_ICON         1
#define LEEK_HAS_BLE            1   /* present, off at boot, deliberate act to enable */
#define LEEK_HAS_USB            1   /* through the CH340K: LEEK_PROTOCOL_UART */
#endif /* LEEK_BOARD_PINS */
