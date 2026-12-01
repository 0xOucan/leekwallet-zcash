# LeekWallet portable core for the RP2350, as libraries an image links.
#
# include() this after pico_sdk_init() and the FreeRTOS kernel import. It
# defines:
#   leek_trezor    trezor-crypto, only the units the core reaches
#   leek_zsign_c   the C Zcash signer (zsign-c), vendored arithmetic renamed zcv_*
#   leek_quirc     the QR decoder
#   leek_core      firmware/src (portable files), components/leek-wallet, and
#                  the flash store (store/): what the compat layer is for
#   leek_compat    INTERFACE: compat/src, the ESP-IDF surface on pico-sdk +
#                  FreeRTOS. Compiled into the image itself so that its
#                  objects (and src/rand_esp32.c's strong random_buffer) win
#                  over any weak archive definition, deterministically.
#
# Every firmware/src file is listed below: compiled, or excluded with why.

set(LEEK_FW ${CMAKE_CURRENT_LIST_DIR}/../..)
set(LEEK_PORT ${CMAKE_CURRENT_LIST_DIR})
set(TZ ${LEEK_FW}/components/trezor-crypto)
set(ZSC ${LEEK_FW}/components/zsign-c)
set(ZCV ${ZSC}/vendor/libzcash-ironwood-c)

# What everything built for this port agrees on.
set(LEEK_PORT_DEFS
    LEEK_PLATFORM_RP2350=1
    # entropy.c: the gate opens the RP2350 TRNG (compat/src/trng.c), not the
    # ESP32 bootloader RNG window. The one shared-code change of the port.
    LEEK_HW_RNG_HOOKS=1
    # zcash-sign.c: C backend only; the Rust signer is not built here.
    LEEK_HAS_ZCASH_C_ONLY=1
    # trezor-crypto as ESP-IDF builds it (components/trezor-crypto/CMakeLists.txt).
    USE_BIP32_CACHE=0 USE_BIP39_CACHE=0 AES_VAR=1 AES_128=1 AES_192=1
    # FreeRTOS kernel headers seen from the libraries (the image links the kernel).
    LIB_FREERTOS_KERNEL=1 FREE_RTOS_KERNEL_SMP=1
    PICO_CONFIG_RTOS_ADAPTER_HEADER=${FREERTOS_KERNEL_PATH}/portable/ThirdParty/GCC/RP2350_ARM_NTZ/non_secure/freertos_sdk_config.h
)
set(LEEK_PORT_INCS
    ${LEEK_PORT}/compat/include      # first: esp_*.h, nvs*.h, freertos/*.h, mbedtls/aes.h
    ${LEEK_PORT}/config              # FreeRTOSConfig.h
    ${LEEK_PORT}/store
    ${LEEK_FW}/src
    ${LEEK_FW}/components/leek-wallet/include
    ${TZ} ${TZ}/ed25519-donna
    ${ZSC}/include ${ZSC}
    ${LEEK_FW}/components/zsign-rust/include
    ${LEEK_FW}/components/zsign-common/include
    ${LEEK_FW}/components/quirc/lib
    ${FREERTOS_KERNEL_PATH}/include
    ${FREERTOS_KERNEL_PATH}/portable/ThirdParty/GCC/RP2350_ARM_NTZ/non_secure
)
# Header-only SDK pieces the FreeRTOS port headers pull in (pico.h, hardware/sync.h).
set(LEEK_PORT_HDRS pico_base_headers hardware_sync_headers pico_sync_headers)

# Existing firmware sources are built with the sim's warning set, as the host
# suites build them; new port code (compat/, store/, core_test/) with -Werror.
set(LEEK_FW_WARN -Wall -Wextra -Wno-unused-parameter)
set(LEEK_NEW_WARN -Wall -Wextra -Werror)

# ------------------------------------------------------------- trezor-crypto
# The sim's VAULT_CRYPTO set (the vault, BIP32/39, ECDSA for transparent
# inputs), plus chacha20poly1305 (session.c) and SLIP-39 (slip39-backup.c).
# Not built: monero/, cardano.c, nem, the tests, and every coin the core does
# not call; rand_esp32.c here is the empty stub (the bridge is src/).
add_library(leek_trezor STATIC
    ${TZ}/bip39.c ${TZ}/bip39_english.c ${TZ}/bip32.c ${TZ}/ecdsa.c ${TZ}/bignum.c
    ${TZ}/secp256k1.c ${TZ}/nist256p1.c ${TZ}/curves.c ${TZ}/ripemd160.c ${TZ}/base58.c
    ${TZ}/blake256.c ${TZ}/blake2b.c ${TZ}/hasher.c ${TZ}/address.c ${TZ}/segwit_addr.c
    ${TZ}/base32.c ${TZ}/groestl.c ${TZ}/sha2.c ${TZ}/sha3.c ${TZ}/hmac.c ${TZ}/pbkdf2.c
    ${TZ}/rfc6979.c ${TZ}/hmac_drbg.c ${TZ}/memzero.c ${TZ}/rand.c
    ${TZ}/shamir.c ${TZ}/slip39.c
    ${TZ}/ed25519-donna/ed25519.c ${TZ}/ed25519-donna/curve25519-donna-32bit.c
    ${TZ}/ed25519-donna/curve25519-donna-helpers.c
    ${TZ}/ed25519-donna/curve25519-donna-scalarmult-base.c
    ${TZ}/ed25519-donna/ed25519-donna-32bit-tables.c ${TZ}/ed25519-donna/ed25519-donna-impl-base.c
    ${TZ}/ed25519-donna/modm-donna-32bit.c ${TZ}/ed25519-donna/ed25519-sha3.c
    ${TZ}/ed25519-donna/ed25519-keccak.c
    ${TZ}/chacha20poly1305/chacha20poly1305.c ${TZ}/chacha20poly1305/chacha_merged.c
    ${TZ}/chacha20poly1305/poly1305-donna.c ${TZ}/chacha20poly1305/rfc7539.c
    ${TZ}/aes/aescrypt.c ${TZ}/aes/aeskey.c ${TZ}/aes/aestab.c ${TZ}/aes/aes_modes.c
    ${TZ}/aes/aesgcm.c ${TZ}/aes/gf128mul.c
)
target_include_directories(leek_trezor PUBLIC ${TZ} ${TZ}/ed25519-donna ${TZ}/aes ${TZ}/chacha20poly1305)
target_compile_definitions(leek_trezor PRIVATE ${LEEK_PORT_DEFS})
# The ESP-IDF component's own suppressions (vendored code, compiled as is).
target_compile_options(leek_trezor PRIVATE -O2 -Wno-unused-function -Wno-unused-variable
    -Wno-sign-compare -Wno-type-limits)

# ------------------------------------------------------------------ zsign-c
# The IDF build units (idf/*.c): each includes vendor/zc_vendor_prefix.h, then
# its source, so the vendored library's globals become zcv_* and cannot bind
# to trezor-crypto's same-named ones. zc_unit_zc_secp.c is the exception
# (transparent inputs call trezor-crypto) and is built with the core's
# include path below. zc_xcheck.c is a host-only cross-check.
file(GLOB LEEK_ZSC_UNITS ${ZSC}/idf/*.c)
list(REMOVE_ITEM LEEK_ZSC_UNITS ${ZSC}/idf/zc_unit_zc_secp.c)
add_library(leek_zsign_secp OBJECT ${ZSC}/idf/zc_unit_zc_secp.c)
target_include_directories(leek_zsign_secp PRIVATE ${ZSC}/include ${ZSC} ${TZ} ${TZ}/ed25519-donna
    ${LEEK_FW}/components/zsign-common/include)
target_compile_definitions(leek_zsign_secp PRIVATE ${LEEK_PORT_DEFS})
target_compile_options(leek_zsign_secp PRIVATE -O2 ${LEEK_FW_WARN})

add_library(leek_zsign_c STATIC ${LEEK_ZSC_UNITS} ${ZSC}/zc_sinsemilla.S $<TARGET_OBJECTS:leek_zsign_secp>)
target_include_directories(leek_zsign_c PUBLIC ${ZSC}/include ${LEEK_FW}/components/zsign-common/include)
# compat/include for zc_platform_idf.c's esp_random.h; nothing else of the port.
target_include_directories(leek_zsign_c PRIVATE ${ZSC} ${ZCV}/include ${ZCV}/src ${LEEK_PORT}/compat/include)
target_compile_options(leek_zsign_c PRIVATE
    $<$<COMPILE_LANGUAGE:C>:-std=gnu11 -O2 -Wall -Wextra -Wno-unused-parameter
        -Wno-unused-function -Wno-unused-variable -Wno-unused-but-set-variable>
    $<$<COMPILE_LANGUAGE:ASM>:-Wa,-I${ZCV}/src>)

# -------------------------------------------------------------------- quirc
add_library(leek_quirc STATIC
    ${LEEK_FW}/components/quirc/lib/quirc.c ${LEEK_FW}/components/quirc/lib/identify.c
    ${LEEK_FW}/components/quirc/lib/decode.c ${LEEK_FW}/components/quirc/lib/version_db.c)
target_include_directories(leek_quirc PUBLIC ${LEEK_FW}/components/quirc/lib)
target_compile_definitions(leek_quirc PRIVATE QUIRC_FLOAT_TYPE=float QUIRC_USE_TGMATH
    QUIRC_FAST_PERSPECTIVE=1)
target_compile_options(leek_quirc PRIVATE -O2 ${LEEK_FW_WARN} -Wno-sign-compare -Wno-type-limits)

# --------------------------------------------------------------------- core
set(S ${LEEK_FW}/src)
set(LEEK_CORE_SRC
    # Protocol framing, session crypto, PIN, entropy gate
    ${S}/cbor.c ${S}/session.c ${S}/pin.c ${S}/entropy.c ${S}/device-wipe.c
    # Seed handling
    ${S}/mnemonic-entry.c ${S}/text-entry.c ${S}/slip39-backup.c ${S}/sd-seed.c ${S}/zkv.c
    # Zcash: account, signing, metadata (C backend on the worker task)
    ${S}/zcash-account.c ${S}/zcash-addrcheck.c ${S}/zcash-fp.c ${S}/zcash-meta.c
    ${S}/zcash-sign.c ${S}/zsig-encode.c ${S}/zcash-storage.c ${S}/zcash-worker.c
    # Air-gap formats: UR, fountain codes, QR encoding and the return path
    ${S}/ur.c ${S}/ur-decoder.c ${S}/ur-encoder.c ${S}/ur-fountain.c ${S}/qr-out.c ${S}/qrcode.c
    # Pure logic shared with the board kits (no GPIO, no board.h)
    ${S}/ble-chunk.c ${S}/ble-name.c ${S}/backlight-level.c ${S}/camera-tune.c
    ${S}/scan-autoexp.c ${S}/scan-timing.c ${S}/viewfinder.c ${S}/encoder.c
    # Panel layers that draw into memory (no panel driver)
    ${S}/font5x7.c ${S}/panel128.c ${S}/panel-color.c
    # The vault
    ${LEEK_FW}/components/leek-wallet/leek-wallet.c
    ${LEEK_FW}/components/leek-wallet/vault-kdf.c
    ${LEEK_FW}/components/leek-wallet/vault-crypt.c
    # The flash store under nvs_* (new)
    ${LEEK_PORT}/store/kvstore.c ${LEEK_PORT}/store/nvs_compat.c
)
# Not built, and why (each needs a step of the port that is not this one):
#   board.h users, until the RP2350 board lands in board.h (main session):
#     ui.c, airgap.c, oled-core.c, splash.c, protocol.c, zcash-review.c,
#     zcash-receive.c (hints.h), se-backup.c, se-none.c
#   ESP32 hardware drivers:
#     ble.c (NimBLE), transport.c (calls ble.c), camera.c (esp32-camera),
#     st7789.c / oled-st7789.c (SPI master, LEDC), oled.c (I2C), sdcard.c
#     (SDMMC + FATFS), button.c (GPIO), se-optiga.c / se-bench.c (OPTIGA
#     over IDF I2C), qr-bench.c / panel-bench.c (camera, GPIO benches)
#   needs sdcard.c: sd-sign.c
#   ESP-IDF entry point: main.c (app_main, IDF init order)
#   replaced by the port: none. src/rand_esp32.c IS used (leek_compat): it is
#     the trezor-crypto -> entropy gate bridge and has no ESP32 code in it.
add_library(leek_core STATIC ${LEEK_CORE_SRC})
target_include_directories(leek_core PUBLIC ${LEEK_PORT_INCS})
target_compile_definitions(leek_core PUBLIC ${LEEK_PORT_DEFS})
target_compile_options(leek_core PRIVATE -O2 ${LEEK_FW_WARN})
set_source_files_properties(${LEEK_PORT}/store/kvstore.c ${LEEK_PORT}/store/nvs_compat.c
    PROPERTIES COMPILE_OPTIONS "-Werror")
target_link_libraries(leek_core PUBLIC leek_zsign_c leek_trezor leek_quirc ${LEEK_PORT_HDRS})

# ------------------------------------------------------------------- compat
add_library(leek_compat INTERFACE)
target_sources(leek_compat INTERFACE
    ${LEEK_PORT}/compat/src/esp_compat.c
    ${LEEK_PORT}/compat/src/trng.c
    ${LEEK_PORT}/compat/src/nvs_port_rp2350.c
    ${LEEK_PORT}/compat/src/zsign_rust_absent.c
    ${LEEK_PORT}/compat/src/freertos_heap.c
    ${S}/rand_esp32.c)
target_link_libraries(leek_compat INTERFACE leek_core
    pico_stdlib pico_sync pico_flash hardware_flash hardware_resets hardware_watchdog
    FreeRTOS-Kernel)   # no FreeRTOS heap_N: compat/src/freertos_heap.c
target_compile_definitions(leek_compat INTERFACE
    # malloc from several tasks: newlib's heap behind pico_malloc's mutex.
    PICO_USE_MALLOC_MUTEX=1
    # Core 1 is never started (FreeRTOS runs on core 0 only). Without this,
    # flash_safe_execute() under FreeRTOS refuses with PICO_ERROR_NOT_PERMITTED
    # because it cannot lock out a core it assumes might be running; with it,
    # it masks interrupts on core 0 and writes. An image that ever starts core
    # 1 must drop this and lock it out (flash_safe_execute_core_init()).
    PICO_FLASH_ASSUME_CORE1_SAFE=1
    LEEK_LINKER_FLASH_BYTES=${LEEK_LINKER_FLASH_BYTES})
