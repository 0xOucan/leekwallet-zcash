# leek_firmware: the LeekWallet Zcash wallet on the Waveshare
# RP2350-Touch-LCD-3.5-C. The real ui.c, driven by touch (touch-board.c),
# speaking the ESP32 build's framed protocol over USB CDC (usb-link.c), with
# the vault in the MAIN flash store, and the OV5640 camera for QR signing. No
# SD, radio or secure element yet: boards/rp2350t.h says so, and the menus
# follow.
cmake_minimum_required(VERSION 3.13)

set(PICO_BOARD_HEADER_DIRS ${CMAKE_CURRENT_LIST_DIR}/../boards)
set(PICO_BOARD waveshare_rp2350_touch_lcd_3_5_c CACHE STRING "")
set(PICO_PLATFORM rp2350-arm-s CACHE STRING "")
# The linker's flash only: the image must end below the stores
# (compat/include/leek_flash_layout.h, LEEK_FLASH_APP_LIMIT).
set(PICO_FLASH_SIZE_BYTES "(15 * 1024 * 1024)")
set(LEEK_LINKER_FLASH_BYTES 15728640u)

# USB IDs (usb-descriptors.c). Raspberry Pi's VID; the PID is the
# pico-sdk's own CDC PID until LeekWallet has its own.
set(LEEK_USB_VID 0x2E8A CACHE STRING "USB vendor id")
set(LEEK_USB_PID 0x0009 CACHE STRING "USB product id")
# The pico-sdk reset interface (usb-reset.c), so `picotool load -x -f` can
# put the running board into BOOTSEL. On while the port is in development.
option(LEEK_USB_RESET_IFACE "USB reset interface for picotool" ON)

include($ENV{PICO_SDK_PATH}/external/pico_sdk_import.cmake)
if (NOT FREERTOS_KERNEL_PATH)
    set(FREERTOS_KERNEL_PATH $ENV{HOME}/pico/FreeRTOS-Kernel)
endif()
project(leek_rp2350_firmware C CXX ASM)
set(CMAKE_C_STANDARD 11)
pico_sdk_init()

set(FREERTOS_CONFIG_FILE_DIRECTORY ${CMAKE_CURRENT_LIST_DIR}/../config)
include(${FREERTOS_KERNEL_PATH}/portable/ThirdParty/GCC/RP2350_ARM_NTZ/FreeRTOS_Kernel_import.cmake)

include(${CMAKE_CURRENT_LIST_DIR}/../leek_core.cmake)

set(S ${LEEK_FW}/src)
set(D ${LEEK_PORT}/drivers)
set(T ${LEEK_PORT}/../touch)

# The firmware/src units leek_core.cmake leaves out "because they need
# board.h", and the touch widgets. Built with the sim's warning set, as the
# host suites build them.
set(LEEK_FW_UI_SRC
    ${S}/ui.c ${S}/oled-core.c ${S}/splash.c ${S}/protocol.c ${S}/transport.c
    ${S}/zcash-review.c ${S}/zcash-receive.c ${S}/se-none.c
    # The air-gap flow. camera.h is drivers/camera-rp2350.c (linked by
    # leek_rp2350_camera() below), never src/camera.c.
    ${S}/airgap.c
    # No radio: ble.c without CONFIG_BT_NIMBLE_ENABLED is its stubs.
    ${S}/ble.c
    # No SD card: sdcard.c and sd-sign.c are not linked (nothing reaches
    # them with LEEK_HAS_SDCARD 0; sdcard.c needs a filesystem besides).
    ${S}/touch-ui.c ${S}/pin-pad.c ${S}/seed-keys.c ${S}/seed-flow.c ${S}/scan-keys.c ${S}/touch-list.c
    ${S}/fonts/spleen16x32.c ${S}/fonts/spleen12x24.c ${S}/fonts/spleen8x16.c
    # The panel and touch drivers (shared with the touch demo), and the
    # renderer every touch board shares (ports/touch).
    ${D}/st7796.c ${T}/oled-st7796.c ${D}/touch-ft6336.c
    # The website look: palette, boot screen, icons, the key spark.
    ${T}/look/look.c ${T}/look/look-art.c
)
# New port code, under -Werror.
set(LEEK_FW_NEW_SRC
    ${CMAKE_CURRENT_LIST_DIR}/main.c
    ${T}/touch-board.c
    ${CMAKE_CURRENT_LIST_DIR}/rp2350-board.c
    ${CMAKE_CURRENT_LIST_DIR}/usb-link.c
    ${CMAKE_CURRENT_LIST_DIR}/usb-descriptors.c
    ${CMAKE_CURRENT_LIST_DIR}/usb-reset.c
)

add_executable(leek_firmware ${LEEK_FW_UI_SRC} ${LEEK_FW_NEW_SRC})
target_include_directories(leek_firmware PRIVATE ${CMAKE_CURRENT_LIST_DIR} ${D} ${T} ${T}/look)
target_compile_definitions(leek_firmware PRIVATE
    LEEK_BOARD_RP2350T=1
    LEEK_USB_VID=${LEEK_USB_VID} LEEK_USB_PID=${LEEK_USB_PID}
    LEEK_USB_RESET_IFACE=$<BOOL:${LEEK_USB_RESET_IFACE}>
    PICO_STDIO_USB_DEFAULT_CRLF=0)
target_link_libraries(leek_firmware leek_compat
    tinyusb_device tinyusb_board pico_unique_id pico_bootrom pico_usb_reset_interface_headers
    hardware_i2c hardware_spi hardware_pwm)
foreach(f ${LEEK_FW_UI_SRC})
    set_source_files_properties(${f} PROPERTIES COMPILE_OPTIONS "${LEEK_FW_WARN}")
endforeach()
# oled-st7796.c calls snprintf and gets <stdio.h> from the touch demo's
# shim headers; given it here rather than edited (the RP2350 look work owns
# that file).
set_source_files_properties(${D}/oled-st7796.c PROPERTIES COMPILE_OPTIONS
    "${LEEK_FW_WARN};-include;stdio.h")
foreach(f ${LEEK_FW_NEW_SRC})
    set_source_files_properties(${f} PROPERTIES COMPILE_OPTIONS "${LEEK_NEW_WARN}")
endforeach()
foreach(f ${LEEK_PORT}/compat/src/esp_compat.c ${LEEK_PORT}/compat/src/trng.c
          ${LEEK_PORT}/compat/src/nvs_port_rp2350.c ${LEEK_PORT}/compat/src/zsign_rust_absent.c
          ${LEEK_PORT}/compat/src/freertos_heap.c)
    set_source_files_properties(${f} PROPERTIES COMPILE_OPTIONS "${LEEK_NEW_WARN}")
endforeach()
set_source_files_properties(${S}/rand_esp32.c PROPERTIES COMPILE_OPTIONS "${LEEK_FW_WARN}")

# The camera: OV5640 driver, PIO + DMA capture, camera.h.
include(${D}/camera.cmake)
leek_rp2350_camera(leek_firmware)

# USB is this image's own TinyUSB device (two CDC ports); the log is a
# stdio driver on the second port, plus UART0.
pico_enable_stdio_usb(leek_firmware 0)
pico_enable_stdio_uart(leek_firmware 1)
pico_set_program_name(leek_firmware "leekwallet-rp2350")
pico_add_extra_outputs(leek_firmware)

add_custom_command(TARGET leek_firmware POST_BUILD
    COMMAND ${CMAKE_COMMAND} -DELF=$<TARGET_FILE:leek_firmware> -DNM=${CMAKE_NM}
            -DSIZE=${CMAKE_SIZE} -DLIMIT=15728640
            -P ${LEEK_PORT}/core_test/check_image.cmake
    VERBATIM)
