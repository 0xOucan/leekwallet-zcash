/*
 * Waveshare ESP32-P4-WIFI6-Touch-LCD-3.5: ESP32-P4 (rev v3.2 on the bench,
 * 16 MB flash, 32 MB PSRAM), a 320x480 ST7796 on SPI, an FT6336 touch
 * panel, an OV5647 on 2-lane MIPI-CSI, microSD (SDMMC 4-bit), an ES8311,
 * an AXP2101, and an ESP32-C6 on SDIO for Wi-Fi/BLE.
 *
 * The same screen and touch chips as the S3 touch board, so the same touch
 * UI (ports/touch) over this board's ESP-IDF drivers (ports/esp32p4t/
 * drivers). Touch only, plus BOOT as Back. Built with idf.py, not
 * PlatformIO (ports/esp32p4t/README.md). The wiring lives once, in
 * ports/esp32p4t/drivers/p4t-pins.h.
 *
 * The host link is UART0 through the board's CH343P (LEEK_PROTOCOL_UART),
 * the USB-C port marked UART.
 *
 * The camera is the OV5647 through esp_video (camera-p4.c), not
 * esp32-camera. Not yet: microSD (needs the P4's on-chip LDO for its
 * pull-ups), BLE (it is the C6's, over esp_hosted).
 *
 * First pass (no LEEK_BOARD_PINS): the name, the usual kit, what fits. Second
 * pass: the pins.
 */
#ifndef LEEK_BOARD_PINS
#define BOARD_NAME              "ESP32-P4 Touch 3.5"
#define BOARD_MODEL             "LeekWallet-P4T35"
#define BOARD_DEFAULT_DISPLAY   LEEK_DISPLAY_ST7796
#define BOARD_DEFAULT_INPUT     LEEK_INPUT_TOUCH
#define BOARD_SUPPORTS_DISPLAY(d)  ((d) == LEEK_DISPLAY_ST7796)
#define BOARD_SUPPORTS_INPUT(i)    ((i) == LEEK_INPUT_TOUCH)
#else /* LEEK_BOARD_PINS */

#include "p4t-pins.h"

/* LCD: ST7796, SPI2, write-only. */
#define PIN_DISPLAY_SCLK        P4T_LCD_SCLK
#define PIN_DISPLAY_MOSI        P4T_LCD_MOSI
#define PIN_DISPLAY_DC          P4T_LCD_DC
#define PIN_DISPLAY_CS          P4T_LCD_CS
#define PIN_DISPLAY_BLK         P4T_LCD_BL
#define PIN_DISPLAY_RESET       P4T_LCD_RST

#define BOARD_PANEL_WIDTH       480
#define BOARD_PANEL_HEIGHT      320

/* The shared I2C bus (I2C0). */
#define PIN_I2C_SDA             P4T_I2C_SDA
#define PIN_I2C_SCL             P4T_I2C_SCL
#define BOARD_TOUCH_ADDR        P4T_ADDR_FT6336

/* No knob keys: everything is on the glass, and BOOT is Back. */
#define PIN_BUTTON_UP           GPIO_NUM_NC
#define PIN_BUTTON_DOWN         GPIO_NUM_NC
#define PIN_BUTTON_CANCEL       GPIO_NUM_NC
#define PIN_BUTTON_ACCEPT       GPIO_NUM_NC

#define PIN_PIXELS              GPIO_NUM_NC
#define PIXEL_COUNT             0
#define LEEK_HAS_CAMERA         1   /* OV5647, MIPI-CSI: ports/esp32p4t/drivers/camera-p4.c */
#define BOARD_CAM_ORIENTATION   0
#define LEEK_HAS_ZCASH          1
#define LEEK_HAS_SDCARD         0
/* Lock from the screen, as on the other touch boards: a padlock in the title row. */
#define BOARD_LOCK_ICON         1
#define LEEK_HAS_BLE            0   /* the C6's, over esp_hosted: not yet */
#define LEEK_HAS_USB            1   /* through the CH343P: LEEK_PROTOCOL_UART */
#endif /* LEEK_BOARD_PINS */
