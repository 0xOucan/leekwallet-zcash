/*
 * Waveshare ESP32-S3-Touch-LCD-3.5 / -3.5C: the wiring, from Waveshare's V2
 * schematic and its ESP-IDF demos (repo waveshareteam/ESP32-S3-Touch-LCD-3.5,
 * commit c7dc9f78). The -C is the same PCB with an OV5640 and an enclosure.
 *
 * Shared by the bring-up probe (ports/esp32s3t/probe) and the firmware's
 * board file (src/boards/s3t35.h); the numbers live here once.
 */
#ifndef LEEK_S3T_PINS_H
#define LEEK_S3T_PINS_H

/* LCD: ST7796 320x480 on SPI2, write-only. CS is tied to GND on the board
   and RESET is the IO expander's EXIO1 (shared with touch reset). */
#define S3T_LCD_SCLK        5
#define S3T_LCD_MOSI        1
#define S3T_LCD_MISO        2     /* wired to LCD SDO; unused */
#define S3T_LCD_DC          3
#define S3T_LCD_BL          6     /* LEDC PWM into a low-side MOSFET */

/* The shared I2C bus (I2C0), 400 kHz: ES8311 0x18, TCA9554 0x20, AXP2101
   0x34, FT6336 0x38, OV5640 0x3C, PCF85063 0x51, QMI8658 0x6B. */
#define S3T_I2C_SDA         8
#define S3T_I2C_SCL         7
#define S3T_I2C_HZ          400000

#define S3T_ADDR_TCA9554    0x20
#define S3T_ADDR_AXP2101    0x34
#define S3T_ADDR_FT6336     0x38

/* TCA9554 pins (EXIOn). */
#define S3T_EXIO_CAM_PWDN   0     /* pulled down: camera on while an input */
#define S3T_EXIO_LCD_RST    1     /* LCD and touch reset, active low */
#define S3T_EXIO_TP_INT     2
#define S3T_EXIO_SD_CD      3     /* V2; SD_CS on V1 */
#define S3T_EXIO_RTC_INT    4
#define S3T_EXIO_AXP_IRQ    5
#define S3T_EXIO_PWR_KEY    6     /* high while PWR is pressed */
#define S3T_EXIO_PA_CTRL    7     /* speaker amplifier enable */
#define S3T_EXIO_INT_GPIO   4     /* TCA9554 INT (V2) */

/* Camera: OV5640, 8-bit DVP; SCCB on the shared I2C bus. RESET is an RC
   network, PWDN is EXIO0. */
#define S3T_CAM_XCLK        38
#define S3T_CAM_PCLK        41
#define S3T_CAM_VSYNC       17
#define S3T_CAM_HREF        18
#define S3T_CAM_D0          45
#define S3T_CAM_D1          47
#define S3T_CAM_D2          48
#define S3T_CAM_D3          46
#define S3T_CAM_D4          42
#define S3T_CAM_D5          40
#define S3T_CAM_D6          39
#define S3T_CAM_D7          21

/* microSD, SDMMC 1-bit. */
#define S3T_SD_CLK          11
#define S3T_SD_CMD          10
#define S3T_SD_D0           9

/* BOOT key, active low. PWR belongs to the AXP2101 (EXIO6 mirrors it). */
#define S3T_BOOT_KEY        0

#endif
