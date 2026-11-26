/**
 * RP2350 compat: esp_random.h.
 *
 * Both draw on the RP2350 TRNG peripheral directly (compat/src/trng.c): raw
 * ring-oscillator bits through the TRNG's own von Neumann corrector and its
 * CRNGT and autocorrelation tests, health-checked as raw bytes with the
 * entropy gate's tests, then conditioned 2:1 with SHA-256. NOT pico_rand,
 * which is a fast PRNG seeded from the TRNG and is not a CSPRNG.
 *
 * Outside an entropy-gate window a TRNG fault panics: these return void and
 * have no other way to say no. Inside the window (leek_hw_rng.h) a fault is
 * reported to the gate instead, which refuses to hand out the bytes.
 */
#ifndef LEEK_COMPAT_ESP_RANDOM_H
#define LEEK_COMPAT_ESP_RANDOM_H
#include <stddef.h>
#include <stdint.h>
uint32_t esp_random(void);
void     esp_fill_random(void *buf, size_t len);
#endif
