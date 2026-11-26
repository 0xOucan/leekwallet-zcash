/**
 * RP2350 compat: the entropy gate's hardware source (src/entropy.c, under
 * LEEK_HW_RNG_HOOKS). On the S3 the gate opens the bootloader RNG window
 * around its draws; here it opens the TRNG instead, and learns whether the
 * draws it made inside the window came from a healthy source.
 */
#ifndef LEEK_HW_RNG_H
#define LEEK_HW_RNG_H

#include <stddef.h>
#include <stdint.h>
#include "entropy.h"

/* Start the TRNG if needed and run a start-up test on one raw sample.
 * ENTROPY_FAIL_NO_SOURCE if the block never produces a sample or flags a
 * hardware test failure; the raw health result if the sample fails it. */
EntropyResult leek_hw_rng_open(void);

/* Close the window: ENTROPY_OK only if every raw sample drawn since open()
 * passed the TRNG's hardware tests and the raw health tests. */
EntropyResult leek_hw_rng_close(void);

/* Raw (unconditioned) TRNG bytes, for entropy_dump_for_analysis() only.
 * Never key material. */
void leek_hw_rng_raw(uint8_t *buf, size_t len);

/* Diagnostics for the self-test. */
typedef struct {
    uint32_t sample_cnt1;           /* rng_clk cycles between ROSC samples */
    uint32_t blocks;                /* 192-bit EHR blocks read */
    uint32_t hw_errors;             /* VN / CRNGT / autocorrelation flags seen */
    uint32_t timeouts;              /* blocks that never became valid */
    uint32_t raw_health_failures;   /* raw buffers that failed the gate's tests */
    uint32_t autocorr_trys, autocorr_fails;
    uint64_t busy_us;               /* time spent waiting on the TRNG */
} leek_hw_rng_stats_t;
void leek_hw_rng_get_stats(leek_hw_rng_stats_t *out);

#endif
