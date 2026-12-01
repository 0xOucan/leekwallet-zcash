# LeekWallet RP2350 touch demo: the real screen code (oled-core, panel-color)
# and touch layer (touch-ui) on the ST7796 + FT6336, driving a mock wallet,
# with the touch widgets (pin-pad, seed-keys). The PIN pad's shuffle draws on
# the real random path: random_buffer() (src/rand_esp32.c) -> the entropy gate
# (src/entropy.c) -> the RP2350 TRNG (compat/src/trng.c). Never pico_rand.
# No wallet, no seed, no flash writes.
cmake_minimum_required(VERSION 3.13)
set(PICO_BOARD_HEADER_DIRS ${CMAKE_CURRENT_LIST_DIR}/../boards)
set(PICO_BOARD waveshare_rp2350_touch_lcd_3_5_c CACHE STRING "")
set(PICO_PLATFORM rp2350-arm-s CACHE STRING "")
include($ENV{PICO_SDK_PATH}/external/pico_sdk_import.cmake)
project(leek_rp2350_touchdemo C CXX ASM)
set(CMAKE_C_STANDARD 11)
pico_sdk_init()
set(FW ${CMAKE_CURRENT_LIST_DIR}/../../..)
set(TZ ${FW}/components/trezor-crypto)
add_executable(leek_touchdemo
    main.c
    ../drivers/st7796.c ../../touch/oled-st7796.c ../drivers/touch-ft6336.c
    ../../touch/look/look.c ../../touch/look/look-art.c
    ${FW}/src/oled-core.c ${FW}/src/font5x7.c ${FW}/src/qrcode.c
    ${FW}/src/panel-color.c ${FW}/src/touch-ui.c ${FW}/src/fonts/spleen16x32.c ${FW}/src/fonts/spleen12x24.c ${FW}/src/fonts/spleen8x16.c
    ${FW}/src/pin-pad.c ${FW}/src/seed-keys.c ${FW}/src/seed-flow.c ${FW}/src/scan-keys.c ${FW}/src/touch-list.c
    # the random path: trezor-crypto's random_buffer -> entropy gate -> TRNG
    ${FW}/src/rand_esp32.c ${FW}/src/entropy.c ../compat/src/trng.c
    ${TZ}/sha2.c ${TZ}/memzero.c ${TZ}/bip39_english.c)
# compat/include last: only esp_random.h and leek_hw_rng.h are wanted from it,
# the shim's esp_log.h / esp_err.h / freertos/ come first.
target_include_directories(leek_touchdemo PRIVATE shim ../drivers ../../touch ../../touch/look ${FW}/src ${TZ}
    ../compat/include)
target_compile_definitions(leek_touchdemo PRIVATE LEEK_BOARD_RP2350T=1 LEEK_HW_RNG_HOOKS=1
    USE_BIP39_CACHE=0 USE_BIP32_CACHE=0)
target_compile_options(leek_touchdemo PRIVATE -Wall -Wextra -Wno-unused-parameter)
target_link_libraries(leek_touchdemo pico_stdlib pico_sync hardware_i2c hardware_spi hardware_pwm
    hardware_resets)
pico_enable_stdio_usb(leek_touchdemo 1)
pico_enable_stdio_uart(leek_touchdemo 0)
pico_set_program_name(leek_touchdemo "leek-rp2350-touchdemo")
pico_add_extra_outputs(leek_touchdemo)
