/*
 * Waveshare ESP32-P4-WIFI6-Touch-LCD-3.5: the wiring, from Waveshare's BSP
 * esp32_p4_wifi6_touch_lcd_3_5 v2.0.2 (repo waveshareteam/Waveshare-ESP32-
 * components 0ea86e4a, include/bsp/esp32_p4_wifi6_touch_lcd_3_5.h) and the
 * board repo's schematic (waveshareteam/ESP32-P4-WIFI6-Touch-LCD-3.5
 * 3e2fcd48). Read from code and schematic, not yet measured on a board.
 *
 * ESP32-P4 rev v3.2, 16 MB flash, 32 MB PSRAM; an ESP32-C6 on SDIO for the
 * radio. No IO expander: every control line is a P4 GPIO.
 */
#ifndef LEEK_P4T_PINS_H
#define LEEK_P4T_PINS_H

/* LCD: ST7796 320x480 on SPI2, 4-wire with DC; MISO (panel SDO) unused. */
#define P4T_LCD_MOSI        20
#define P4T_LCD_SCLK        21
#define P4T_LCD_CS          23
#define P4T_LCD_DC          26
#define P4T_LCD_RST         27    /* active low, the LCD's own */
#define P4T_LCD_BL          28    /* LEDC PWM into an N-MOSFET; high = lit,
                                     10K pull-down: dark from reset */

/* The shared I2C bus, 400 kHz: FT6336 0x38, ES8311 0x18, AXP2101 (0x34 by
   the datasheet, unconfirmed), OV5647 SCCB 0x36. Note SDA/SCL are the
   other way round from the S3 touch board. */
#define P4T_I2C_SDA         7
#define P4T_I2C_SCL         8
#define P4T_I2C_HZ          400000

#define P4T_ADDR_FT6336     0x38

/* Touch: its own reset and interrupt (polled here), both active low. */
#define P4T_TP_RST          29
#define P4T_TP_INT          50

/* BOOT (K3): active low, 4.7K pull-up, also the CH343P's auto-program
   line and a strapping pin: read only. PWR (K1) is the AXP2101's; the P4
   sees it inverted through a BSS138 on GPIO49 (high while pressed, by the
   schematic, unconfirmed). */
#define P4T_BOOT_KEY        35
#define P4T_PWR_SENSE       49

/* microSD: SDMMC slot 0 (IO MUX), 4-bit. The pull-ups are fed by the P4's
   on-chip LDO channel 4; card power is a P-MOSFET whose gate (GPIO45,
   10K pull-down) cuts it when high: powered from reset, never driven. */
#define P4T_SD_CLK          43
#define P4T_SD_CMD          44
#define P4T_SD_D0           39
#define P4T_SD_D1           40
#define P4T_SD_D2           41
#define P4T_SD_D3           42
#define P4T_SD_PWR_LDO_CHAN 4

/* Camera: OV5647, 2-lane MIPI-CSI (J13), SCCB on the shared bus at 0x36,
   no reset or power-down line, its own oscillator. Not driven yet: the
   esp_video path is a later step (LEEK_HAS_CAMERA 0 for now). */
#define P4T_CAM_SCCB_ADDR   0x36

/* Audio, unused: ES8311 on I2S1, MCLK 13, SCLK 12, LRCK 10, DOUT 9, DIN 11;
   speaker amp enable GPIO53, active high, left alone. */
#define P4T_PA_CTRL         53

/* ESP32-C6 on SDIO (CLK 18, CMD 19, D0-D3 14-17), CHIP_PU on GPIO54:
   untouched; the wallet uses no radio on this board yet. */
#define P4T_C6_RESET        54

/* USB-UART: CH343P on UART0 (GPIO37 TX, GPIO38 RX), the console and the
   host link (LEEK_PROTOCOL_UART). */

#endif
