cmake_minimum_required(VERSION 3.16.0)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)

# ---------------------------------------------------------------------------
# Re-run CMake when HEAD moves.
#
# ESP-IDF stamps the short commit hash into esp_app_desc_t as PROJECT_VER, and
# it computes that with `git describe` at *configure* time. Nothing in the
# generated ninja graph depends on git state, so after a new commit an
# incremental `pio run` relinks nothing and the image keeps reporting the
# previous commit. Verified, not theorised: a build made at f90755c still
# reported 1e9231d.
#
# That is worse than a cosmetic bug. The whole point of stamping the commit is
# so a binary can name the source it was built from; a stamp that lies makes
# every downstream check - "does this board run the release I published?" -
# answer confidently and wrongly.
#
# The reflog is the file to watch. HEAD itself holds `ref: refs/heads/<branch>`
# and does not change when you commit on that branch, and refs/heads/<branch>
# may be packed away entirely; logs/HEAD is appended to by every commit,
# checkout, reset and merge. Both are resolved through `git rev-parse
# --git-path` so this works in a worktree, where .git is a file and the real
# git directory lives elsewhere.
#
# Failing to find git is not an error: a source tarball with no git history is
# a legitimate way to build this, and IDF falls back to version "1" on its own.
# ---------------------------------------------------------------------------
find_package(Git QUIET)
if(GIT_FOUND)
    foreach(git_file HEAD logs/HEAD)
        execute_process(
            COMMAND ${GIT_EXECUTABLE} rev-parse --git-path ${git_file}
            WORKING_DIRECTORY ${CMAKE_CURRENT_LIST_DIR}
            OUTPUT_VARIABLE git_path
            OUTPUT_STRIP_TRAILING_WHITESPACE
            ERROR_QUIET)
        if(git_path AND EXISTS "${CMAKE_CURRENT_LIST_DIR}/${git_path}")
            set(git_path "${CMAKE_CURRENT_LIST_DIR}/${git_path}")
        endif()
        if(git_path AND EXISTS "${git_path}")
            set_property(DIRECTORY APPEND PROPERTY
                         CMAKE_CONFIGURE_DEPENDS "${git_path}")
        endif()
    endforeach()
endif()

# ---------------------------------------------------------------------------
# The camera stack belongs to one board.
#
# components/ is scanned for every environment, so esp32-camera, esp_jpeg and
# quirc would otherwise be compiled into the reference board and the Pixie -
# a megabyte of image sensors and JPEG for two boards that have no lens, and on
# the C3 a driver for a peripheral the chip does not have. EXCLUDE_COMPONENTS
# is the supported way to say so, and it must be set before project().
#
# The flag arrives from platformio.ini through cmake_extra_args rather than
# from build_flags, because CMake has to know at configure time, before any
# compiler flag is read. src/CMakeLists.txt turns the same flag into the
# LEEK_CAMERA_DRIVER preprocessor symbol camera.c switches on, so there is one
# source of truth and not two that can disagree.
# ---------------------------------------------------------------------------
if(NOT LEEK_CAMERA_DRIVER)
    set(EXCLUDE_COMPONENTS esp32-camera esp_jpeg)
    # The P4's camera is esp_video (ports/esp32p4t), but it decodes with quirc.
    if(NOT LEEK_P4)
        list(APPEND EXCLUDE_COMPONENTS quirc)
    endif()
endif()
# The touch boards have no legacy-I2C user (sdkconfig.s3t): the OPTIGA
# bring-up, which drives the old driver, is left out of its image.
if(LEEK_S3T OR LEEK_AICAM OR LEEK_P4)
    list(APPEND EXCLUDE_COMPONENTS leek-se-optiga)
endif()

# The Waveshare ESP32-P4 3.5" touch board (src/boards/p4t35.h). PlatformIO's
# pinned espressif32 has no ESP32-P4, so this board builds with idf.py
# (ports/esp32p4t/README.md), and what platformio.ini's build_flags would
# pass reaches every component from here instead.
if(LEEK_P4)
    # PlatformIO adds src/ as the main component itself; idf.py does not.
    list(APPEND EXTRA_COMPONENT_DIRS ${CMAKE_CURRENT_LIST_DIR}/src
         ${CMAKE_CURRENT_LIST_DIR}/ports/esp32p4t/components/p4-video)
    # esp_video comes from the component manager: its own lock file, so a
    # P4 build never rewrites the one the PlatformIO boards share.
    idf_build_set_property(DEPENDENCIES_LOCK ${CMAKE_CURRENT_LIST_DIR}/dependencies.p4.lock)
    idf_build_set_property(COMPILE_DEFINITIONS
        "LEEK_BOARD_P4T35=1;USE_BIP32_CACHE=0;USE_BIP39_CACHE=0;LEEK_PROTOCOL_UART=1;LEEK_ST7796_SPI_HZ=80000000;OLED_ST7796_BAND_ROWS=10"
        APPEND)
endif()

# quirc's perspective_map() inline (components/quirc, lib/identify.c): the
# same results bit for bit (a boot self-test checks 80,000 cases), about a
# third to a half less code-search time per frame on the colour kit
# (2026-11-11 A/B). On by default; -DQUIRC_FAST_PERSPECTIVE=0 for the
# upstream maths. A CACHE variable so every component's CMakeLists sees it.
if(NOT DEFINED QUIRC_FAST_PERSPECTIVE)
    set(QUIRC_FAST_PERSPECTIVE 1 CACHE BOOL "quirc perspective_map inline")
endif()

project(leekwallet)
