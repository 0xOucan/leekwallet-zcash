/*
 * Waveshare RP2350-Touch-LCD-3.5-C (SKU 33896).
 *
 * RP2350B (QFN-80, 48 GPIOs), 16 MB flash, no PSRAM. A 480x320 ST7796 on
 * SPI0, an FT6336 touch panel, an OV5640 on an 8-bit parallel port and a
 * microSD slot. The pico-sdk side of the same map (UART, I2C, flash size) is
 * ports/rp2350/boards/waveshare_rp2350_touch_lcd_3_5_c.h; the numbers here
 * must agree with it.
 *
 * Touch only (the user's choice, 2026-11-26): no knob and no Cancel key. The
 * PWR key belongs to the AXP2101 power chip; a short press restarts the
 * board and the RP2350 never sees it, so Cancel is on the screen
 * (touch-ui.h).
 *
 * No radio: USB, QR and (later) the SD card are the links.
 *
 * First pass (no LEEK_BOARD_PINS): the name, the usual kit, what fits. Second
 * pass: the pins.
 */
#ifndef LEEK_BOARD_PINS
#define BOARD_NAME              "RP2350 Touch 3.5"
#define BOARD_MODEL             "LeekWallet-RP2350T"
#define BOARD_DEFAULT_DISPLAY   LEEK_DISPLAY_ST7796
#define BOARD_DEFAULT_INPUT     LEEK_INPUT_TOUCH
#define BOARD_SUPPORTS_DISPLAY(d)  ((d) == LEEK_DISPLAY_ST7796)
#define BOARD_SUPPORTS_INPUT(i)    ((i) == LEEK_INPUT_TOUCH)
#else /* LEEK_BOARD_PINS */

/* LCD: ST7796, SPI0, write-only. */
#define PIN_DISPLAY_SCLK        18
#define PIN_DISPLAY_MOSI        19
#define PIN_DISPLAY_DC          20
#define PIN_DISPLAY_CS          21
#define PIN_DISPLAY_BLK         22    /* backlight, PWM through an NPN */
#define PIN_DISPLAY_RESET       23

/* The panel as the UI uses it: landscape, the way the board is held. */
#define BOARD_PANEL_WIDTH       480
#define BOARD_PANEL_HEIGHT      320

/* Shared I2C1: FT6336 0x38, ES8311 0x18, PCF85063 0x51, QMI8658 0x6A/0x6B,
   AXP2101 0x34, OV5640 SCCB 0x3C (answers once XCLK runs). */
#define PIN_I2C_SDA             34
#define PIN_I2C_SCL             35
#define PIN_TOUCH_RESET         24
#define PIN_TOUCH_INT           25
#define BOARD_TOUCH_ADDR        0x38

/* No buttons at all. */
#define PIN_BUTTON_UP           (-1)
#define PIN_BUTTON_DOWN         (-1)
#define PIN_BUTTON_CANCEL       (-1)
#define PIN_BUTTON_ACCEPT       (-1)

/* Camera: OV5640, 8-bit DVP (its D2..D9) on GP0..GP7, XCLK from PWM on GP11. RESET is an RC
   circuit with no GPIO. */
#define PIN_CAM_D0              0
#define PIN_CAM_VSYNC           8
#define PIN_CAM_HREF            9
#define PIN_CAM_PCLK            10
#define PIN_CAM_XCLK            11
#define PIN_CAM_PWDN            36
#define PIN_CAM_RESET           (-1)

/* microSD: SPI1 or 4-bit SDIO, no card detect. */
#define PIN_SD_CLK              26
#define PIN_SD_CMD              27
#define PIN_SD_D0               28
#define PIN_SD_D3               31

#define PIN_PIXELS              (-1)
#define PIXEL_COUNT             0
#define LEEK_HAS_CAMERA         1   /* ports/rp2350/drivers/camera-rp2350.c */
#define LEEK_HAS_ZCASH          1
#define LEEK_HAS_SDCARD         0   /* until the SD driver is ported */
/* Lock from the screen: the main menu's LOCK is a padlock icon in the title
   row's top-right corner (touch-ui.h, TOUCH_UI_LOCK_W x _H), not a footer
   button. A tap on it is the knob's X:LOCK. (The PWR key belongs to the
   AXP2101 and restarts the board; it does not lock.) */
#define BOARD_LOCK_ICON         1
#define LEEK_HAS_BLE            0   /* the RP2350 has no radio */
#define LEEK_HAS_USB            1
#define LEEK_VAULT_ON_SD        0
#endif /* LEEK_BOARD_PINS */
