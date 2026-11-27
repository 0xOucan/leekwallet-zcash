# The RP2350 camera (camera-rp2350.h): include() after pico_sdk_init(), then
#   leek_rp2350_camera(<target>)
# adds the OV5640 driver, the PIO + DMA capture and the camera.h
# implementation to <target>. The target must already see firmware/src
# (camera.h, camera-tune.h, viewfinder.h, scan-*.h), quirc's lib/ and an
# esp_log.h, and link quirc, viewfinder.c, scan-autoexp.c, scan-timing.c and
# camera-tune.c (leek_core does; camtest lists them itself). It must NOT
# also build src/camera.c.
set(LEEK_RP2350_CAMERA_DIR ${CMAKE_CURRENT_LIST_DIR})

function(leek_rp2350_camera target)
    set(D ${LEEK_RP2350_CAMERA_DIR})
    target_sources(${target} PRIVATE
        ${D}/camera-rp2350.c ${D}/ov5640.c ${D}/ov5640-regs.c ${D}/dvp-capture.c)
    target_include_directories(${target} PRIVATE ${D})
    pico_generate_pio_header(${target} ${D}/dvp-y8.pio)
    target_link_libraries(${target} hardware_pio hardware_dma hardware_pwm hardware_i2c
        hardware_clocks hardware_irq hardware_gpio)
    set_source_files_properties(
        ${D}/camera-rp2350.c ${D}/ov5640.c ${D}/ov5640-regs.c ${D}/dvp-capture.c
        PROPERTIES COMPILE_OPTIONS "-Wall;-Wextra;-Werror")
endfunction()
