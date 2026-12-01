# LeekWallet Zcash: Rust signer backend as an ESP-IDF component.
# cargo builds the no_std staticlib for the chip's Rust target; IDF links it.
idf_component_register(SRCS "platform/zsign_platform_idf.c"
                       INCLUDE_DIRS "include"
                       PRIV_REQUIRES esp_hw_support heap log)

set(ZS_CARGO_DIR ${CMAKE_BINARY_DIR}/zsign-rust-target)
set(ZS_ENV "")
if(IDF_TARGET STREQUAL "esp32p4")
    # RV32IMAFC, hard float (ilp32f), as IDF builds the P4. A dependency
    # compiles C through cc-rs: IDF's own compiler with the same ABI, so
    # the two halves link. vendor/radium knows riscv32 has no 64-bit atomics.
    set(ZS_TARGET riscv32imafc-unknown-none-elf)
    set(ZS_ENV ${CMAKE_COMMAND} -E env
        CC_riscv32imafc_unknown_none_elf=${CMAKE_C_COMPILER}
        AR_riscv32imafc_unknown_none_elf=${CMAKE_AR}
        "CFLAGS_riscv32imafc_unknown_none_elf=-march=rv32imafc_zicsr_zifencei -mabi=ilp32f")
else()
    set(ZS_TARGET xtensa-esp32s3-none-elf)
endif()
set(ZS_LIB ${ZS_CARGO_DIR}/${ZS_TARGET}/release/libzsign_rust.a)

add_custom_target(zsign_rust_cargo
    COMMAND ${ZS_ENV} cargo +esp build --release --target ${ZS_TARGET}
            -Zbuild-std=core,alloc --target-dir ${ZS_CARGO_DIR}
    WORKING_DIRECTORY ${COMPONENT_DIR}
    BYPRODUCTS ${ZS_LIB}
    USES_TERMINAL
    COMMENT "cargo: zsign-rust for ${ZS_TARGET}")

add_prebuilt_library(zsign_rust_lib ${ZS_LIB})
add_dependencies(zsign_rust_lib zsign_rust_cargo)
target_link_libraries(${COMPONENT_LIB} INTERFACE zsign_rust_lib)
# The staticlib calls back into this component (zs_platform_alloc/free in
# platform/zsign_platform_idf.c): link it again after the Rust library.
target_link_libraries(zsign_rust_lib INTERFACE ${COMPONENT_LIB})
