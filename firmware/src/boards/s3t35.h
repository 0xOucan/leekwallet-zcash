/*
 * Waveshare ESP32-S3-Touch-LCD-3.5C: ESP32-S3R8 (16 MB flash, 8 MB octal
 * PSRAM), a 480x320 ST7796 on SPI, an FT6336 touch panel, an OV5640 on DVP,
 * microSD, and on one shared I2C bus a TCA9554 IO expander, an AXP2101 PMIC,
 * an ES8311 codec, a PCF85063 RTC and a QMI8658 IMU.
 *
 * The same screen, touch and camera as the RP2350 touch board, so the same
 * touch UI (ports/rp2350/drivers/oled-st7796.c, ports/rp2350/firmware/
 * touch-board.c) with ESP-IDF drivers underneath (ports/esp32s3t/drivers).
 * The wiring lives once, in ports/esp32s3t/drivers/s3t-pins.h.
 *
 * Touch only, like the RP2350 board. The PWR key is the AXP2101's (a long
 * press switches the board off); the IO expander mirrors it on EXIO6.
 *
 * No AXP2101 register is written: the panel, backlight and touch run on
 * DCDC1, and the camera's BLDO1/BLDO2 read 1.5 V / 2.8 V and on.
 *
 * First pass (no LEEK_BOARD_PINS): the name, the usual kit, what fits. Second
 * pass: the pins.
 */
#ifndef LEEK_BOARD_PINS
#define BOARD_NAME              "ESP32-S3 Touch 3.5"
#define BOARD_MODEL             "LeekWallet-S3T35"
#define BOARD_DEFAULT_DISPLAY   LEEK_DISPLAY_ST7796
#define BOARD_DEFAULT_INPUT     LEEK_INPUT_TOUCH
#define BOARD_SUPPORTS_DISPLAY(d)  ((d) == LEEK_DISPLAY_ST7796)
#define BOARD_SUPPORTS_INPUT(i)    ((i) == LEEK_INPUT_TOUCH)
#else /* LEEK_BOARD_PINS */

#include "s3t-pins.h"

/* LCD: ST7796, SPI2, write-only; CS tied low, RESET on the expander. */
#define PIN_DISPLAY_SCLK        S3T_LCD_SCLK
#define PIN_DISPLAY_MOSI        S3T_LCD_MOSI
#define PIN_DISPLAY_DC          S3T_LCD_DC
#define PIN_DISPLAY_CS          (-1)
#define PIN_DISPLAY_BLK         S3T_LCD_BL
#define PIN_DISPLAY_RESET       (-1)

#define BOARD_PANEL_WIDTH       480
#define BOARD_PANEL_HEIGHT      320

/* The shared I2C bus (I2C0). The camera's SCCB joins it: SIOD/SIOC -1 and
   BOARD_CAM_SCCB_PORT. */
#define PIN_I2C_SDA             S3T_I2C_SDA
#define PIN_I2C_SCL             S3T_I2C_SCL
#define BOARD_TOUCH_ADDR        S3T_ADDR_FT6336

/* No buttons: everything is on the glass. */
#define PIN_BUTTON_UP           GPIO_NUM_NC
#define PIN_BUTTON_DOWN         GPIO_NUM_NC
#define PIN_BUTTON_CANCEL       GPIO_NUM_NC
#define PIN_BUTTON_ACCEPT       GPIO_NUM_NC

/* Camera: OV5640, 8-bit DVP. PWDN is EXIO0 (pulled down, so on), RESET an
   RC network. */
#define PIN_CAM_PWDN            (-1)
#define PIN_CAM_RESET           (-1)
#define PIN_CAM_XCLK            S3T_CAM_XCLK
#define PIN_CAM_SIOD            (-1)
#define PIN_CAM_SIOC            (-1)
#define BOARD_CAM_SCCB_PORT     0
#define PIN_CAM_D0              S3T_CAM_D0
#define PIN_CAM_D1              S3T_CAM_D1
#define PIN_CAM_D2              S3T_CAM_D2
#define PIN_CAM_D3              S3T_CAM_D3
#define PIN_CAM_D4              S3T_CAM_D4
#define PIN_CAM_D5              S3T_CAM_D5
#define PIN_CAM_D6              S3T_CAM_D6
#define PIN_CAM_D7              S3T_CAM_D7
#define PIN_CAM_VSYNC           S3T_CAM_VSYNC
#define PIN_CAM_HREF            S3T_CAM_HREF
#define PIN_CAM_PCLK            S3T_CAM_PCLK

/* microSD, SDMMC 1-bit. */
#define PIN_SD_CMD              S3T_SD_CMD
#define PIN_SD_CLK              S3T_SD_CLK
#define PIN_SD_D0               S3T_SD_D0
#define BOARD_SD_BUS_WIDTH      1

#define PIN_PIXELS              GPIO_NUM_NC
#define PIXEL_COUNT             0
#define LEEK_HAS_CAMERA         1
#define LEEK_HAS_ZCASH          1
#define LEEK_HAS_SDCARD         1
/* Lock from the screen, as on the RP2350 board: a padlock in the title row. */
#define BOARD_LOCK_ICON         1
#define LEEK_HAS_BLE            1   /* present, off at boot, deliberate act to enable */
#define LEEK_HAS_USB            1
#define LEEK_VAULT_ON_SD        1
#endif /* LEEK_BOARD_PINS */
