/*
 * ELECROW AI Camera V1.1: the wiring, once. ESP32-S3 (16 MB flash, 8 MB
 * octal PSRAM), a 1.83" 240x284 ST7789, a CST816T touch panel, an OV5640
 * on DVP, an AW9523B IO expander, a PDM mic, an NS4168 amp and microSD.
 *
 * From Elecrow's V1.1 Arduino source (LovyanGFX_Driver.h, AICamera_V1.h,
 * BoardControl.h, elecrow_aw9523.cpp), checked on the board with the
 * bring-up probe (ports/aicam/probe).
 *
 * USB is a CH340K on UART0 (GPIO43/44): the console and the host protocol
 * share it. The S3's native USB pins (19/20) are camera data lines here.
 */
#ifndef LEEK_AICAM_PINS_H
#define LEEK_AICAM_PINS_H

/* I2C0: the AW9523B and the touch panel. */
#define AICAM_I2C_SDA        16
#define AICAM_I2C_SCL        15
#define AICAM_I2C_HZ         400000
#define AICAM_ADDR_AW9523    0x5A
#define AICAM_ADDR_CST816    0x15
#define AICAM_TOUCH_INT      11     /* not used: the panel is polled */

/* LCD: ST7789 on SPI3, write-only. No reset line (an RC on the chip). */
#define AICAM_LCD_SCLK       14
#define AICAM_LCD_MOSI       13
#define AICAM_LCD_DC         9
#define AICAM_LCD_CS         10

/* The keys: BOOT (low = pressed) and RESET on EN. */
#define AICAM_KEY_BOOT       0

/* AW9523B port 1 (P1 is push-pull). From Elecrow's driver: P1_0 power, P1_1
   fill light, P1_3 backlight, P1_4 the amp's MUTE (high = muted). P1_5
   unknown, kept high as found. Port 0: the RGB LED on P0_4..6, the rest
   unknown; all inputs, as Elecrow leaves them. */
#define AICAM_P1_PWR_EN      (1u << 0)   /* switched 3V3: LCD, SD, camera, mic, amp */
#define AICAM_P1_FILL        (1u << 1)   /* the white fill light, high = on */
#define AICAM_P1_BL          (1u << 3)   /* backlight, in LED (current sink) mode */
#define AICAM_P1_TP_RST      (1u << 4)   /* the amp MUTE in Elecrow's code; high */
#define AICAM_P1_AMP_OFF     (1u << 5)   /* NS4168 power, LOW = on */

/* Camera: OV5640, 8-bit DVP, SCCB on its own pins (I2C1). No PWDN or RESET
   line: it runs on the AW9523's switched rail (P1_0). */
#define AICAM_CAM_XCLK       39
#define AICAM_CAM_PCLK       48
#define AICAM_CAM_VSYNC      42
#define AICAM_CAM_HREF       45
#define AICAM_CAM_SIOD       41
#define AICAM_CAM_SIOC       40
#define AICAM_CAM_D0         20
#define AICAM_CAM_D1         18
#define AICAM_CAM_D2         17
#define AICAM_CAM_D3         19
#define AICAM_CAM_D4         21
#define AICAM_CAM_D5         47
#define AICAM_CAM_D6         38
#define AICAM_CAM_D7         46

/* Not used by the wallet: microSD over SPI (SCK 7, MISO 6, MOSI 8), the
   PDM mic (CLK 1, DATA 2), the amp's I2S (BCLK 5, WS 4, DATA 3). */

#endif
