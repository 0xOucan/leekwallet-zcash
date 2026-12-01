/*
 * Waveshare RP2350-Touch-LCD-3.5-C (SKU 33896): pico-sdk board header.
 *
 * Pin map from Waveshare's schematic GPIO table, checked against their demo
 * code; see ~/Documentos/LeekWallet/research-rp2350-lcd-3.5-port.md.
 * RP2350B (QFN-80, 48 GPIOs), 16 MB flash, no PSRAM.
 *
 * Not copied from Waveshare's header on purpose: PICO_SMPS_MODE_PIN 23 (GP23
 * is the LCD reset here) and UART 45/46 (the schematic says 32/33).
 */
#ifndef _BOARDS_WAVESHARE_RP2350_TOUCH_LCD_3_5_C_H
#define _BOARDS_WAVESHARE_RP2350_TOUCH_LCD_3_5_C_H

// pico_cmake_set PICO_PLATFORM=rp2350
// pico_cmake_set_default PICO_FLASH_SIZE_BYTES = (16 * 1024 * 1024)
// pico_cmake_set_default PICO_RP2350_A2_SUPPORTED = 1

#define PICO_RP2350A 0

/* UART0 on the header (pins 26/28). GP0/1 are camera D0/D1. */
#define PICO_DEFAULT_UART 0
#define PICO_DEFAULT_UART_TX_PIN 32
#define PICO_DEFAULT_UART_RX_PIN 33

/* Shared I2C1: FT6336 0x38, ES8311 0x18, PCF85063 0x51, QMI8658 0x6A,
 * AXP2101 0x34, OV5640 SCCB 0x3C. */
#define PICO_DEFAULT_I2C 1
#define PICO_DEFAULT_I2C_SDA_PIN 34
#define PICO_DEFAULT_I2C_SCL_PIN 35

/* LCD: ST7796, SPI0, write-only. */
#define LEEK_LCD_SPI      spi0
#define LEEK_LCD_SCK      18
#define LEEK_LCD_MOSI     19
#define LEEK_LCD_DC       20
#define LEEK_LCD_CS       21
#define LEEK_LCD_BL       22
#define LEEK_LCD_RST      23
#define LEEK_LCD_W        320
#define LEEK_LCD_H        480

/* Touch: FT6336U. */
#define LEEK_TOUCH_ADDR   0x38
#define LEEK_TOUCH_RST    24
#define LEEK_TOUCH_INT    25

/* Camera: OV5640, 8-bit parallel; XCLK from PWM on GP11. */
#define LEEK_CAM_D0       0   /* D0..D7 = GP0..GP7 */
#define LEEK_CAM_VSYNC    8
#define LEEK_CAM_HREF     9
#define LEEK_CAM_PCLK     10
#define LEEK_CAM_XCLK     11
#define LEEK_CAM_PWDN     36

/* microSD: SPI1 or 4-bit SDIO. No card detect. */
#define LEEK_SD_CLK       26
#define LEEK_SD_CMD       27
#define LEEK_SD_D0        28
#define LEEK_SD_D3        31

#define LEEK_PWR_KEY      40   /* the Cancel key on this touch-only board */
#define LEEK_RTC_INT      37
#define LEEK_IMU_INT      38
#define LEEK_PMIC_INT     39

#define PICO_BOOT_STAGE2_CHOOSE_GENERIC_03H 1
#define PICO_FLASH_SPI_CLKDIV 2
#define PICO_FLASH_SIZE_BYTES (16 * 1024 * 1024)
#define PICO_RP2350_A2_SUPPORTED 1

#endif
