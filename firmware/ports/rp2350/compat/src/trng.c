/**
 * RP2350 compat: esp_random(), esp_fill_random() and the entropy gate's
 * hardware source, on the RP2350 TRNG peripheral read directly.
 *
 * NOT pico_rand. get_rand_32/64 are a xoroshiro-style PRNG that pico_rand
 * seeds from the TRNG, the ring oscillator and the timer; fine for jitter,
 * not a CSPRNG, and nothing here links it.
 *
 * The source: the TRNG samples its ring oscillator every SAMPLE_CNT1 clocks,
 * runs the bits through its von Neumann corrector and its two hardware tests
 * (CRNGT: two identical 192-bit blocks; autocorrelation), and holds 192 bits
 * in EHR_DATA[0..5]. Every hardware test stays ON (TRNG_DEBUG_CONTROL = 0),
 * unlike pico_rand, which bypasses them to stream raw ROSC bits.
 *
 * What the firmware gets:
 *
 *   raw   = EHR blocks, as many as needed for 2 raw bytes per output byte
 *   check = entropy_health_check(raw) - the entropy gate's own SP 800-90B
 *           style tests, run on the RAW bytes, before any hashing could hide
 *           a stuck or biased source; plus the TRNG's VN/CRNGT/autocorrelation
 *           flags on every block
 *   out   = SHA-256("LEEK-RP2350-TRNG1" || counter || 64 raw bytes) per 32
 *           bytes out, a 2:1 conditioning
 *
 * Inside an entropy-gate window (leek_hw_rng_open/close, from entropy.c) a
 * failure zeroes the output and is reported at close, so the gate refuses,
 * as it is built to: "fail loudly and refuse to produce output". Outside a
 * window (esp_random() for blinding and the RedPallas nonce in zsign-c) a
 * hardware flag is retried once after a TRNG reset and otherwise panics:
 * those callers have no error path, and a nonce from a dead source is
 * worse than a reboot.
 */
#include "leek_hw_rng.h"
#include "esp_random.h"
#include "entropy.h"
#include "memzero.h"
#include "sha2.h"

#include <string.h>

#include "pico/stdlib.h"
#include "pico/mutex.h"
#include "hardware/resets.h"
#include "hardware/structs/trng.h"
#include "hardware/regs/trng.h"

/* rng_clk (clk_sys) cycles between two ring-oscillator samples. The reset
 * value is 0xFFFF (~0.3 s per 24 bytes at 150 MHz with the corrector on);
 * the datasheet's floor with the corrector bypassed is 17. 256 gives about
 * 1.3 ms per block and leaves the jitter of 256 oscillator-vs-clock cycles
 * between samples. leek_core_test reports the autocorrelation statistics so
 * this can be tuned on the board. */
#ifndef LEEK_TRNG_SAMPLE_CNT1
#define LEEK_TRNG_SAMPLE_CNT1 256u
#endif

#define BLOCK_WORDS    6
#define BLOCK_BYTES    24
#define BLOCK_TIMEOUT_US 200000u
#define RAW_PER_OUT    2                       /* raw bytes per output byte */
#define RAW_CHUNK      1032u                   /* 43 blocks: 512 out bytes */
#define ERR_BITS (TRNG_RNG_ISR_VN_ERR_BITS | TRNG_RNG_ISR_CRNGT_ERR_BITS | TRNG_RNG_ISR_AUTOCORR_ERR_BITS)

auto_init_recursive_mutex(trng_lock);

static bool started;
static bool startup_tested;
static bool window_open;
static EntropyResult window_fault;
static uint64_t counter;
static leek_hw_rng_stats_t stats;

/* Shared scratch, under trng_lock; zeroed after every use. */
static uint8_t raw[RAW_CHUNK];
static uint8_t pool[32];
static uint8_t pool_left;

static void trng_configure(void)
{
    trng_hw->rnd_source_enable = 0;
    trng_hw->trng_sw_reset = 1;
    /* The SW reset takes effect over a few rng_clk cycles; the registers
     * below are written after it, as the TRNG's programming sequence says. */
    busy_wait_us_32(10);
    trng_hw->rng_imr = 0xF;                    /* polled, no interrupts */
    trng_hw->trng_debug_control = 0;           /* VN corrector, CRNGT, autocorr all on */
    trng_hw->sample_cnt1 = LEEK_TRNG_SAMPLE_CNT1;
    trng_hw->trng_config = 0;                  /* shortest inverter chain */
    trng_hw->rng_icr = 0xF;
    trng_hw->rst_bits_counter = 1;
    trng_hw->rnd_source_enable = 1;
}

static void trng_start(void)
{
    if (started) return;
    reset_unreset_block_num_wait_blocking(RESET_TRNG);
    trng_configure();
    stats.sample_cnt1 = trng_hw->sample_cnt1;
    started = true;
}

typedef enum { BLK_OK, BLK_HW_ERR, BLK_TIMEOUT } blk_rc;

static blk_rc read_block(uint8_t out[BLOCK_BYTES])
{
    uint64_t t0 = time_us_64();
    for (;;) {
        uint32_t isr = trng_hw->rng_isr;
        if (isr & ERR_BITS) {
            stats.hw_errors++;
            uint32_t ac = trng_hw->autocorr_statistic;
            stats.autocorr_trys += ac & 0x3FFFu;
            stats.autocorr_fails += (ac >> 14) & 0xFFu;
            /* AUTOCORR_ERR clears only on a TRNG reset. */
            trng_configure();
            stats.busy_us += time_us_64() - t0;
            return BLK_HW_ERR;
        }
        if (isr & TRNG_RNG_ISR_EHR_VALID_BITS) break;
        if (time_us_64() - t0 > BLOCK_TIMEOUT_US) {
            stats.timeouts++;
            stats.busy_us += time_us_64() - t0;
            return BLK_TIMEOUT;
        }
    }
    for (int i = 0; i < BLOCK_WORDS; i++) {
        uint32_t w = trng_hw->ehr_data[i];
        memcpy(out + 4 * i, &w, 4);
    }
    trng_hw->rng_icr = TRNG_RNG_ISR_EHR_VALID_BITS;
    stats.blocks++;
    stats.busy_us += time_us_64() - t0;
    return BLK_OK;
}

/* n raw bytes into raw[], n <= RAW_CHUNK. */
static EntropyResult gather(size_t n)
{
    trng_start();
    for (size_t got = 0; got < n; got += BLOCK_BYTES) {
        uint8_t b[BLOCK_BYTES];
        blk_rc rc = read_block(b);
        if (rc != BLK_OK) {
            memzero(b, sizeof b);
            return ENTROPY_FAIL_NO_SOURCE;
        }
        size_t take = n - got < BLOCK_BYTES ? n - got : BLOCK_BYTES;
        memcpy(raw + got, b, take);
        memzero(b, sizeof b);
    }
    EntropyResult r = entropy_health_check(raw, n);
    if (r != ENTROPY_OK) stats.raw_health_failures++;
    return r;
}

static void condition(const uint8_t *in64, uint8_t out32[32])
{
    static const char DOMAIN[] = "LEEK-RP2350-TRNG1";
    SHA256_CTX c;
    sha256_Init(&c);
    sha256_Update(&c, (const uint8_t *)DOMAIN, sizeof DOMAIN - 1);
    uint8_t ctr[8];
    for (int i = 0; i < 8; i++) ctr[i] = (uint8_t)(counter >> (8 * i));
    counter++;
    sha256_Update(&c, ctr, sizeof ctr);
    sha256_Update(&c, in64, 64);
    sha256_Final(&c, out32);
    memzero(&c, sizeof c);
}

/* Conditioned bytes, raw-checked; on failure `out` is zeroed. */
static EntropyResult draw(uint8_t *out, size_t len)
{
    EntropyResult result = ENTROPY_OK;
    size_t done = 0;
    while (done < len && result == ENTROPY_OK) {
        size_t want = len - done;
        size_t blocks32 = (want + 31) / 32;
        if (blocks32 * 64 > RAW_CHUNK - (RAW_CHUNK % 64)) blocks32 = (RAW_CHUNK - RAW_CHUNK % 64) / 64;
        result = gather(blocks32 * 64);
        for (size_t i = 0; i < blocks32 && result == ENTROPY_OK; i++) {
            uint8_t o[32];
            condition(raw + 64 * i, o);
            size_t take = len - done < 32 ? len - done : 32;
            memcpy(out + done, o, take);
            memzero(o, sizeof o);
            done += take;
        }
        memzero(raw, sizeof raw);
    }
    if (result != ENTROPY_OK) memzero(out, len);
    return result;
}

static EntropyResult startup_test(void)
{
    if (startup_tested) return ENTROPY_OK;
    /* One 512-byte raw sample, the size the proportion test needs. */
    EntropyResult r = gather(512);
    memzero(raw, sizeof raw);
    if (r == ENTROPY_OK) startup_tested = true;
    return r;
}

/* Outside a gate window: no way to say no, so retry once, then stop. */
static void draw_or_panic(uint8_t *out, size_t len)
{
    EntropyResult r = startup_test();
    if (r == ENTROPY_OK) r = draw(out, len);
    if (r != ENTROPY_OK) {
        r = startup_test();
        if (r == ENTROPY_OK) r = draw(out, len);
    }
    if (r != ENTROPY_OK) {
        panic("RP2350 TRNG unhealthy (%s): refusing to produce random bytes", entropy_result_str(r));
    }
}

/* ------------------------------------------------------------------ API */

void esp_fill_random(void *buf, size_t len)
{
    if (!buf || !len) return;
    recursive_mutex_enter_blocking(&trng_lock);
    if (window_open) {
        /* Fresh draws only inside the gate, never the pool. */
        EntropyResult r = draw(buf, len);
        if (r != ENTROPY_OK && window_fault == ENTROPY_OK) window_fault = r;
    } else {
        draw_or_panic(buf, len);
    }
    recursive_mutex_exit(&trng_lock);
}

uint32_t esp_random(void)
{
    uint32_t v;
    recursive_mutex_enter_blocking(&trng_lock);
    if (window_open) {
        EntropyResult r = draw((uint8_t *)&v, sizeof v);
        if (r != ENTROPY_OK && window_fault == ENTROPY_OK) window_fault = r;
    } else {
        if (pool_left < sizeof v) {
            draw_or_panic(pool, sizeof pool);
            pool_left = sizeof pool;
        }
        memcpy(&v, pool + sizeof pool - pool_left, sizeof v);
        memzero(pool + sizeof pool - pool_left, sizeof v);
        pool_left -= sizeof v;
    }
    recursive_mutex_exit(&trng_lock);
    return v;
}

EntropyResult leek_hw_rng_open(void)
{
    recursive_mutex_enter_blocking(&trng_lock);
    trng_start();
    window_open = true;
    window_fault = startup_test();
    if (window_fault != ENTROPY_OK) {
        window_open = false;
        EntropyResult r = window_fault;
        recursive_mutex_exit(&trng_lock);
        return r;
    }
    /* Held until close(): nobody else draws inside the gate's window. */
    return ENTROPY_OK;
}

EntropyResult leek_hw_rng_close(void)
{
    EntropyResult r = window_fault;
    window_open = false;
    window_fault = ENTROPY_OK;
    recursive_mutex_exit(&trng_lock);
    return r;
}

void leek_hw_rng_raw(uint8_t *buf, size_t len)
{
    recursive_mutex_enter_blocking(&trng_lock);
    trng_start();
    for (size_t done = 0; done < len; done += BLOCK_BYTES) {
        uint8_t b[BLOCK_BYTES];
        if (read_block(b) != BLK_OK) memset(b, 0, sizeof b);
        size_t take = len - done < BLOCK_BYTES ? len - done : BLOCK_BYTES;
        memcpy(buf + done, b, take);
    }
    recursive_mutex_exit(&trng_lock);
}

void leek_hw_rng_get_stats(leek_hw_rng_stats_t *out)
{
    recursive_mutex_enter_blocking(&trng_lock);
    leek_hw_rng_stats_t s = stats;
    if (started) {
        /* The live counters since the last TRNG reset, on top of those
         * banked at each reset. */
        uint32_t ac = trng_hw->autocorr_statistic;
        s.sample_cnt1 = trng_hw->sample_cnt1;
        s.autocorr_trys += ac & 0x3FFFu;
        s.autocorr_fails += (ac >> 14) & 0xFFu;
    }
    *out = s;
    recursive_mutex_exit(&trng_lock);
}
