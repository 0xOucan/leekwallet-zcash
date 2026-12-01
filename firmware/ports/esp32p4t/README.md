# Waveshare ESP32-P4-WIFI6-Touch-LCD-3.5

LeekWallet on Waveshare's 3.5" ESP32-P4 touch board: ESP32-P4 (rev v3.x),
16 MB flash, 32 MB PSRAM, a 320x480 ST7796 on SPI, an FT6336 touch panel,
an OV5647 on MIPI-CSI, microSD, an ES8311, an AXP2101 and an ESP32-C6 for
the radio. Board file `src/boards/p4t35.h`; wiring `drivers/p4t-pins.h`
(from Waveshare's BSP v2.0.2 and schematic).

The touch UI is the S3 touch board's (`ports/touch`), over this board's
drivers here: same panel and touch chips, its own pins, no IO expander.
BOOT is Back. The host link and the console are UART0 through the board's
CH343P: the USB-C port marked **UART**.

## Status

| Part | State |
|---|---|
| Wallet, both Zcash signers (C, Rust for `riscv32imafc`) | builds |
| ST7796 panel, FT6336 touch | bench: picture right way up, PIN set by touch |
| Boot, 32 MB PSRAM, PIN vault | bench: boots on rev v3.2, vault v3 created |
| Host link over the CH343P | protocol listening on UART0; the host apps do not list 1a86:55d3 yet |
| Camera (OV5647, MIPI-CSI) | bench: QR scan, testnet tx signed. `esp_video` 2.6 (`components/README.md`), RAW10 1280x960 -> 320x240 gray, ~12 fps |
| microSD | not yet: needs the on-chip LDO channel 4 for its pull-ups |
| Wi-Fi / BLE | not yet: the C6, over `esp_hosted` |

## Build

PlatformIO's pinned espressif32 (6.12.0) has no ESP32-P4, so this board
builds with ESP-IDF itself, v5.5.x (bench: v5.5.6), and the `esp` Rust
toolchain the other boards use:

```sh
. ~/esp/esp-idf-v5.5.6/export.sh
cd firmware
idf.py -B build-p4 -DIDF_TARGET=esp32p4 -DLEEK_P4=1 \
    -DSDKCONFIG=build-p4/sdkconfig \
    "-DSDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.p4" build
```

`-DLEEK_P4=1` is what platformio.ini's env would say: the board define and
build flags (top-level `CMakeLists.txt`), the touch sources and these
drivers (`src/CMakeLists.txt`). `sdkconfig.p4` selects silicon rev v3: the
image does not run on rev < 3 boards (and a rev < 3 image not on these).

## Flash

The bench board's ROM (ESP32-P4 rev v3.2, ECO7) does not sync with the
esptool 4.9 PlatformIO ships; esptool 5.x does (5.7.0 on the bench:
`esptool --chip esp32p4 -p <port> -b 921600 write-flash @flash_args` from
build-p4/). Check the board first (read
only), then write; never `erase-flash`, which would wipe the vault.

```sh
esptool --port /dev/serial/by-id/usb-1a86_USB_Single_Serial_<id>-if00 read-mac
idf.py -B build-p4 -p /dev/serial/by-id/usb-1a86_USB_Single_Serial_<id>-if00 flash
```
