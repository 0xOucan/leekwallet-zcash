# LeekWallet main component

FILE(GLOB app_sources ${CMAKE_SOURCE_DIR}/src/*.c)

# One panel driver per build, and never two.
#
# `oled.c` (the I2C OLEDs) and `oled-st7789.c` (the SPI TFT) implement the
# same transport entry points, so linking both would be a duplicate-symbol
# error. Each one compiles to nothing unless board.h selected its panel
# (BOARD_HAS_I2C_PANEL / BOARD_HAS_SPI_PANEL), so the choice is made once, in
# the header every source already reads, and not again here.
#
# What the C3 cannot build is still removed by target. `IDF_TARGET` rather than
# a CONFIG_* symbol, because component sources are collected before sdkconfig
# is loaded.
if(IDF_TARGET STREQUAL "esp32c3")
  # The Zcash signer is built for Xtensa only (components/zsign-rust).
  list(REMOVE_ITEM app_sources ${CMAKE_SOURCE_DIR}/src/zcash-account.c)
  list(REMOVE_ITEM app_sources ${CMAKE_SOURCE_DIR}/src/zcash-worker.c)
  list(REMOVE_ITEM app_sources ${CMAKE_SOURCE_DIR}/src/zcash-sign.c)
  list(REMOVE_ITEM app_sources ${CMAKE_SOURCE_DIR}/src/zcash-review.c)
  list(REMOVE_ITEM app_sources ${CMAKE_SOURCE_DIR}/src/zcash-receive.c)
  list(REMOVE_ITEM app_sources ${CMAKE_SOURCE_DIR}/src/zcash-addrcheck.c)
  list(REMOVE_ITEM app_sources ${CMAKE_SOURCE_DIR}/src/zcash-fp.c)
  list(REMOVE_ITEM app_sources ${CMAKE_SOURCE_DIR}/src/zcash-storage.c)
  list(REMOVE_ITEM app_sources ${CMAKE_SOURCE_DIR}/src/zcash-meta.c)
  list(REMOVE_ITEM app_sources ${CMAKE_SOURCE_DIR}/src/sd-seed.c)
  list(REMOVE_ITEM app_sources ${CMAKE_SOURCE_DIR}/src/sdcard.c)
  list(REMOVE_ITEM app_sources ${CMAKE_SOURCE_DIR}/src/zkv.c)
endif()

# esp_driver_spi for st7789.c; ESP-IDF 5.x split the SPI master out of
# `driver`. Unused code from it is not linked into an OLED build.
set(app_requires driver esp_driver_spi nvs_flash esp_hw_support bootloader_support
                 esp_driver_usb_serial_jtag trezor-crypto leek-wallet
                 # The OPTIGA bring-up. Called by se-bench.c (the se-bench
                 # env) and se-optiga.c (LEEK_SE=LEEK_SE_OPTIGA, the
                 # esp32s3cam-color-se env); both are empty elsewhere, so the
                 # linker drops it from every other image.
                 leek-se-optiga)
if(NOT IDF_TARGET STREQUAL "esp32c3")
    # Both signer backends: BOTH mode requires them to agree (zcash-sign.c).
    list(APPEND app_requires zsign-rust zsign-c)
    # The microSD card (sdcard.c): SDMMC host and FATFS. Every S3 board has
    # the slot or its pins; the C3 has neither.
    list(APPEND app_requires fatfs sdmmc esp_driver_sdmmc)
endif()

# The camera stack, only where the top-level CMakeLists did not exclude it.
# Naming these unconditionally would fail the build on every other environment,
# since a REQUIRES entry that resolves to nothing is an error, not a no-op.
if(LEEK_CAMERA_DRIVER)
    list(APPEND app_requires esp32-camera quirc esp_mm)
endif()

# The touch boards' UI on ESP-IDF (the ESP32-S3-Touch-LCD-3.5C): the panel
# renderer and touch layer the RP2350 port runs, over ESP-IDF drivers for
# the same ST7796 and FT6336 (ports/esp32s3t/drivers). button.c is the knob
# and keys; touch-board.c is button.h here instead. LEEK_S3T comes from
# platformio.ini's cmake_extra_args, like LEEK_CAMERA_DRIVER.
set(app_includes "")
if(LEEK_S3T OR LEEK_AICAM OR LEEK_P4)
    set(P ${CMAKE_SOURCE_DIR}/ports)
    list(REMOVE_ITEM app_sources ${CMAKE_SOURCE_DIR}/src/button.c)
    # The legacy I2C driver's users (sdkconfig.s3t): none on these boards.
    list(REMOVE_ITEM app_sources ${CMAKE_SOURCE_DIR}/src/oled.c
         ${CMAKE_SOURCE_DIR}/src/se-optiga.c ${CMAKE_SOURCE_DIR}/src/se-bench.c)
    list(REMOVE_ITEM app_requires leek-se-optiga)
    list(APPEND app_sources
         ${P}/touch/oled-st7796.c ${P}/touch/touch-board.c
         ${P}/touch/look/look.c ${P}/touch/look/look-art.c
         ${CMAKE_SOURCE_DIR}/src/fonts/spleen16x32.c
         ${CMAKE_SOURCE_DIR}/src/fonts/spleen12x24.c
         ${CMAKE_SOURCE_DIR}/src/fonts/spleen8x16.c)
    list(APPEND app_includes ${P}/touch ${P}/touch/look)
    list(APPEND app_requires esp_driver_i2c esp_driver_ledc esp_driver_gpio)
endif()
if(LEEK_S3T)
    list(APPEND app_sources
         ${P}/esp32s3t/drivers/s3t-i2c.c ${P}/esp32s3t/drivers/st7796-idf.c
         ${P}/esp32s3t/drivers/touch-ft6336-idf.c ${P}/esp32s3t/drivers/s3t-board.c)
    list(APPEND app_includes ${P}/esp32s3t/drivers)
endif()
# The Waveshare ESP32-P4 3.5" touch board (idf.py, ports/esp32p4t/README.md):
# the S3 touch board's chips, its own pins and no IO expander; the host link
# on UART0 (its CH343P).
if(LEEK_P4)
    list(APPEND app_sources
         ${P}/esp32p4t/drivers/p4t-i2c.c ${P}/esp32p4t/drivers/st7796-p4.c
         ${P}/esp32p4t/drivers/touch-ft6336-p4.c ${P}/esp32p4t/drivers/p4t-board.c
         ${P}/esp32p4t/drivers/camera-p4.c)
    # camera-p4.c is camera.h here (esp_video), as camera-rp2350.c is there.
    list(REMOVE_ITEM app_sources ${CMAKE_SOURCE_DIR}/src/camera.c)
    list(APPEND app_includes ${P}/esp32p4t/drivers ${CMAKE_SOURCE_DIR}/src)
endif()
# Under idf.py src/ is an ordinary component, not PlatformIO's main one, so
# it gets only what it names; and IDF works REQUIRES out in an early pass
# that sees IDF_TARGET but not -DLEEK_P4, hence the target test.
if(IDF_TARGET STREQUAL "esp32p4")
    list(APPEND app_requires esp_driver_uart esp_driver_i2c esp_driver_ledc esp_driver_gpio
                             esp_timer esp_pm esp_event esp_mm esp_driver_sdmmc efuse
                             p4-video quirc)
endif()
# The ELECROW AI Camera (env:aicam): its own panel (ST7789 240x284), touch
# (CST816T) and power (AW9523B) drivers under the same touch UI, and the
# host link on UART0 (LEEK_PROTOCOL_UART, its CH340K).
if(LEEK_AICAM)
    list(APPEND app_sources
         ${P}/aicam/drivers/aicam-i2c.c ${P}/aicam/drivers/st7789-aicam.c
         ${P}/aicam/drivers/touch-cst816-aicam.c ${P}/aicam/drivers/aicam-board.c)
    list(APPEND app_includes ${P}/aicam/drivers)
    list(APPEND app_requires esp_driver_uart)
endif()

idf_component_register(
    SRCS ${app_sources}
    INCLUDE_DIRS ${app_includes}
    REQUIRES ${app_requires}
)

if(LEEK_CAMERA_DRIVER)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE LEEK_CAMERA_DRIVER=1)
endif()

# The QR speed A/B images (platformio.ini -qstages, -qfast): quirc's PUBLIC
# definitions do not reach this component, and camera.c prints the stage log
# only when it sees them itself.
if(LEEK_CAMERA_DRIVER AND QUIRC_STAGE_TIMING)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE QUIRC_STAGE_TIMING=1)
endif()
if(LEEK_CAMERA_DRIVER AND QUIRC_FAST_PERSPECTIVE)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE QUIRC_FAST_PERSPECTIVE=1)
endif()
