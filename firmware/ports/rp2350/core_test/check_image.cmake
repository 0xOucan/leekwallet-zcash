# Post-build: image end vs the store's start, the one strong random_buffer,
# and the section sizes.
execute_process(COMMAND ${NM} ${ELF} OUTPUT_VARIABLE syms)
string(REGEX MATCH "([0-9a-f]+) [A-Za-z] __flash_binary_end" m "${syms}")
if (NOT CMAKE_MATCH_1)
    message(FATAL_ERROR "no __flash_binary_end in ${ELF}")
endif()
math(EXPR end "0x${CMAKE_MATCH_1} - 0x10000000")
math(EXPR margin "${LIMIT} - ${end}")
if (end GREATER LIMIT)
    message(FATAL_ERROR "image ends at ${end}, past the app limit ${LIMIT}: it would overwrite the stores")
endif()
message(STATUS "leek_core_test: image ${end} bytes, ${margin} bytes below the store region")

# random_buffer must be the gate's bridge (src/rand_esp32.c), a strong T,
# never trezor-crypto's weak fallback (W): see trezor-crypto/rand_esp32.c.
string(REGEX MATCH "[0-9a-f]+ ([A-Za-z]) random_buffer\n" m "${syms}")
if (NOT CMAKE_MATCH_1 STREQUAL "T")
    message(FATAL_ERROR "random_buffer is '${CMAKE_MATCH_1}', not the strong entropy-gate bridge")
endif()

execute_process(COMMAND ${SIZE} -A ${ELF} OUTPUT_VARIABLE sz)
message(STATUS "${sz}")
