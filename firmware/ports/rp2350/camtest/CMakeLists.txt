# LeekWallet RP2350 camera test: the OV5640 through camera.h
# (drivers/camera-rp2350.c), the viewfinder on the ST7796 through the
# firmware's own screen code, quirc and the UR fountain assembly, reporting
# LEEKCAM lines over USB serial. No wallet, no keys, no flash writes.
cmake_minimum_required(VERSION 3.13)
set(PICO_BOARD_HEADER_DIRS ${CMAKE_CURRENT_LIST_DIR}/../boards)
set(PICO_BOARD waveshare_rp2350_touch_lcd_3_5_c CACHE STRING "")
set(PICO_PLATFORM rp2350-arm-s CACHE STRING "")
include($ENV{PICO_SDK_PATH}/external/pico_sdk_import.cmake)
project(leek_rp2350_camtest C CXX ASM)
set(CMAKE_C_STANDARD 11)
pico_sdk_init()
set(FW ${CMAKE_CURRENT_LIST_DIR}/../../..)
set(TZ ${FW}/components/trezor-crypto)
set(QUIRC ${FW}/components/quirc/lib)
include(${CMAKE_CURRENT_LIST_DIR}/../drivers/camera.cmake)

add_executable(leek_camtest
    main.c
    # the panel and touch, as the touch demo builds them
    ../drivers/st7796.c ../../touch/oled-st7796.c ../drivers/touch-ft6336.c
    ../../touch/look/look.c ../../touch/look/look-art.c
    ${FW}/src/oled-core.c ${FW}/src/font5x7.c ${FW}/src/qrcode.c
    ${FW}/src/panel-color.c ${FW}/src/touch-ui.c ${FW}/src/fonts/spleen16x32.c ${FW}/src/fonts/spleen12x24.c ${FW}/src/fonts/spleen8x16.c
    ${FW}/src/pin-pad.c ${FW}/src/seed-keys.c ${FW}/src/seed-flow.c ${FW}/src/scan-keys.c ${FW}/src/touch-list.c
    # what camera-rp2350.c sits on, as leek_core builds it
    ${FW}/src/viewfinder.c ${FW}/src/scan-autoexp.c ${FW}/src/scan-timing.c
    ${FW}/src/camera-tune.c
    # UR assembly, as the Scan screen feeds it (airgap.c)
    ${FW}/src/ur.c ${FW}/src/ur-decoder.c ${FW}/src/ur-fountain.c ${FW}/src/cbor.c
    ${TZ}/sha2.c ${TZ}/memzero.c ${TZ}/bip39_english.c
    # pin-pad.c's shuffle: random_buffer -> entropy gate -> TRNG
    ${FW}/src/rand_esp32.c ${FW}/src/entropy.c ../compat/src/trng.c
    # quirc, with leek_quirc's options (leek_core.cmake)
    ${QUIRC}/quirc.c ${QUIRC}/identify.c ${QUIRC}/decode.c ${QUIRC}/version_db.c)
leek_rp2350_camera(leek_camtest)

set_source_files_properties(${QUIRC}/quirc.c ${QUIRC}/identify.c ${QUIRC}/decode.c
    ${QUIRC}/version_db.c PROPERTIES
    COMPILE_DEFINITIONS "QUIRC_FLOAT_TYPE=float;QUIRC_USE_TGMATH;QUIRC_FAST_PERSPECTIVE=1"
    COMPILE_OPTIONS "-O2;-Wno-sign-compare;-Wno-type-limits")
target_include_directories(leek_camtest PRIVATE ../touchdemo/shim ../drivers ../../touch ../../touch/look ${FW}/src ${TZ}
    ${QUIRC} ../compat/include)
target_compile_definitions(leek_camtest PRIVATE LEEK_BOARD_RP2350T=1 LEEK_HW_RNG_HOOKS=1
    USE_BIP39_CACHE=0 USE_BIP32_CACHE=0)
target_compile_options(leek_camtest PRIVATE -Wall -Wextra -Wno-unused-parameter -O2)
target_link_libraries(leek_camtest pico_stdlib pico_sync hardware_i2c hardware_spi hardware_pwm
    hardware_resets)
pico_enable_stdio_usb(leek_camtest 1)
pico_enable_stdio_uart(leek_camtest 0)
pico_set_program_name(leek_camtest "leek-rp2350-camtest")
pico_add_extra_outputs(leek_camtest)
