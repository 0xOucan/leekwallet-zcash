# Waveshare ESP32-P4-WIFI6-Touch-LCD-3.5 (src/boards/p4t35.h), over
# sdkconfig.defaults. Built with idf.py: ports/esp32p4t/README.md.

# Silicon rev v3.x (the bench board is v3.2). Waveshare's rev3_x profile:
# a rev-3 image does not run on rev < 3, and the reverse.
CONFIG_ESP32P4_SELECTS_REV_LESS_V3=n
CONFIG_ESP32P4_REV_MIN_100=n
CONFIG_ESP32P4_REV_MIN_300=y

# 360 MHz, as Waveshare's camera demos run it.
CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ_360=y

# 32 MB PSRAM, HEX mode at the default 80 MHz (200 MHz is an IDF
# experimental feature; not worth it before the camera).
CONFIG_SPIRAM=y
CONFIG_SPIRAM_USE_MALLOC=y
CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL=16384
CONFIG_SPIRAM_MALLOC_RESERVE_INTERNAL=32768
CONFIG_SPIRAM_IGNORE_NOTFOUND=n

# Console and host link on UART0, the CH343P (the port marked UART).
CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG=n
CONFIG_ESP_CONSOLE_UART_DEFAULT=y
CONFIG_ESP_CONSOLE_UART_BAUDRATE=115200
CONFIG_ESP_CONSOLE_SECONDARY_NONE=y

# The radio is the C6's (esp_hosted), not wired up yet.
CONFIG_BT_ENABLED=n
CONFIG_ESP_WIFI_ENABLED=n

CONFIG_SPI_MASTER_ISR_IN_IRAM=n

# Camera: the OV5647 through esp_video (ports/esp32p4t/drivers/camera-p4.c),
# with the ISP pipeline controller running exposure and white balance, as in
# Waveshare's 09_video_lcd_display demo.
CONFIG_CAMERA_OV5647=y
# Waveshare's mode for this board: RAW10 1280x960, 2x2 binned.
CONFIG_CAMERA_OV5647_MIPI_RAW10_1280x960_BINNING_45FPS=y
CONFIG_CAMERA_OV5647_MIPI_DEFAULT_FMT_RAW10_1280X960_BINNING_45FPS=y
CONFIG_ESP_VIDEO_ENABLE_ISP_PIPELINE_CONTROLLER=y
