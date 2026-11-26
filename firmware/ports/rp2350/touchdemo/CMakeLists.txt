# LeekWallet RP2350 touch demo: the real screen code (oled-core, panel-color)
# and touch layer (touch-ui) on the ST7796 + FT6336, driving a mock wallet.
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
add_executable(leek_touchdemo
    main.c
    ../drivers/st7796.c ../drivers/oled-st7796.c ../drivers/touch-ft6336.c
    ${FW}/src/oled-core.c ${FW}/src/font5x7.c ${FW}/src/qrcode.c
    ${FW}/src/panel-color.c ${FW}/src/touch-ui.c ${FW}/src/fonts/spleen16x32.c)
target_include_directories(leek_touchdemo PRIVATE shim ../drivers ${FW}/src)
target_compile_definitions(leek_touchdemo PRIVATE LEEK_BOARD_RP2350T=1)
target_compile_options(leek_touchdemo PRIVATE -Wall -Wextra -Wno-unused-parameter)
target_link_libraries(leek_touchdemo pico_stdlib hardware_i2c hardware_spi hardware_pwm)
pico_enable_stdio_usb(leek_touchdemo 1)
pico_enable_stdio_uart(leek_touchdemo 0)
pico_set_program_name(leek_touchdemo "leek-rp2350-touchdemo")
pico_add_extra_outputs(leek_touchdemo)
