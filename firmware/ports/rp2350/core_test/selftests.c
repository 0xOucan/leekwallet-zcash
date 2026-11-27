/**
 * The on-target self-tests. Each prints one line
 *
 *     LEEKCORE PASS|FAIL <name> <ms>
 *
 * (details on "  " lines before it), then a summary and the memory figures
 * (LEEKMEM lines). The Zcash work runs on the firmware's own worker task, so
 * its stack figure is the real one.
 *
 * The vectors are the sim's: vectors/keys_vectors.h (librustzcash key
 * derivations) and vectors/pczt_vectors.h with the vectors/pczt files
 * embedded (pczt_blobs.c), the same checks test_zcash_pczt_c.c makes.
 *
 * Flash: the vault round trip and the store tests run on the SCRATCH region
 * only (leek_flash_layout.h). The MAIN region, where a vault would live, is
 * read through XIP and reported, never mounted or written.
 */
#include "selftests.h"

#include <stdio.h>
#include <string.h>

#include "pico/stdlib.h"
#include "hardware/regs/addressmap.h"
#include "hardware/clocks.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "bip39.h"
#include "memzero.h"
#include "rand.h"
#include "entropy.h"
#include "esp_heap_caps.h"
#include "esp_random.h"
#include "leek-wallet.h"
#include "vault-crypt.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "kvstore.h"
#include "nvs_port.h"
#include "leek_flash_layout.h"
#include "leek_nvs_select.h"
#include "leek_hw_rng.h"
#include "zcash-account.h"
#include "zcash-worker.h"
#include "zsign_c.h"
#include "pczt_blobs.h"

#include "keys_vectors.h"
#include "pczt_vectors.h"

/* ------------------------------------------------------------ reporting */

static int n_pass, n_fail;
static uint64_t run_start_us, run_ms;
static int sub_fails;   /* failed checks inside the current test */

#define CHECK(c, ...) do { if (!(c)) { printf("  check failed: " __VA_ARGS__); printf("\n"); sub_fails++; } } while (0)

static uint64_t now_us(void) { return time_us_64(); }

static void report(const char *name, bool ok, uint64_t t0)
{
    uint64_t ms = (now_us() - t0 + 500) / 1000;
    printf("LEEKCORE %s %s %llu\n", ok ? "PASS" : "FAIL", name, (unsigned long long)ms);
    if (ok) n_pass++; else n_fail++;
}

/* Begin / end a test whose verdict is "no CHECK failed". */
#define BEGIN() uint64_t t0_ = now_us(); sub_fails = 0
#define END(name) report((name), sub_fails == 0, t0_)

/* ------------------------------------------------------------- worker */

typedef struct { void (*fn)(void *); void *ctx; } job_t;

static void on_worker(void (*fn)(void *), void *ctx)
{
    if (!zcash_worker_run(fn, ctx)) {
        printf("  the Zcash worker did not run the job\n");
        sub_fails++;
    }
}

/* ---------------------------------------------------------------- tests */

static void t_heap_caps(void)
{
    BEGIN();
    void *p = heap_caps_malloc(64, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    CHECK(p == NULL, "MALLOC_CAP_SPIRAM must fail: there is no PSRAM");
    void *q = heap_caps_calloc(1, 64, MALLOC_CAP_SPIRAM);
    CHECK(q == NULL, "calloc with MALLOC_CAP_SPIRAM must fail");
    void *r = heap_caps_malloc(64, MALLOC_CAP_8BIT);
    CHECK(r != NULL, "internal allocation");
    heap_caps_free(r);
    CHECK(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) == 0, "no SPIRAM free size");
    END("compat_heap_caps");
}

extern char __flash_binary_end;

static void t_flash_layout(void)
{
    BEGIN();
    uint32_t end = (uint32_t)&__flash_binary_end - XIP_BASE;
    printf("  image ends at 0x%06lx; app limit 0x%06x; scratch 0x%06x+%u; NVS 0x%06x+%u; final sector 0x%06x untouched\n",
           (unsigned long)end, LEEK_FLASH_APP_LIMIT, LEEK_NVS_SCRATCH_OFFSET, LEEK_NVS_SCRATCH_SIZE,
           LEEK_NVS_OFFSET, LEEK_NVS_SIZE, LEEK_FLASH_TOTAL_BYTES - LEEK_FLASH_SECTOR);
    CHECK(end <= LEEK_FLASH_APP_LIMIT, "image overlaps the store region");
    /* MAIN: read only, reported. */
    const uint8_t *m = (const uint8_t *)(XIP_BASE + LEEK_NVS_OFFSET);
    uint32_t used = 0;
    for (uint32_t i = 0; i < LEEK_NVS_SIZE; i++) used += m[i] != 0xFF;
    printf("  MAIN store region (not mounted by this image): %s (%lu non-erased bytes)\n",
           used ? "holds data" : "blank", (unsigned long)used);
    END("flash_layout");
}

static void t_trng_gate(void)
{
    BEGIN();
    static uint8_t a[32], b[32];
    uint64_t t = now_us();
    random_buffer(a, sizeof a);     /* trezor-crypto's entry: src/rand_esp32.c -> entropy_fill */
    uint64_t first = now_us() - t;
    CHECK(entropy_last_result() == ENTROPY_OK,
          "random_buffer did not go through the entropy gate (last result %s)",
          entropy_result_str(entropy_last_result()));
    t = now_us();
    CHECK(entropy_fill(b, sizeof b), "entropy_fill(32) refused: %s", entropy_result_str(entropy_last_result()));
    uint64_t second = now_us() - t;
    CHECK(memcmp(a, b, 32) != 0, "two seed draws are equal");
    uint8_t n12[12];
    t = now_us();
    CHECK(entropy_fill(n12, sizeof n12), "entropy_fill(12) refused");
    uint64_t nonce = now_us() - t;
    printf("  seed draw (32 B): first %llu us (start-up + deep check), next %llu us; nonce (12 B) %llu us\n",
           (unsigned long long)first, (unsigned long long)second, (unsigned long long)nonce);
    memzero(a, sizeof a);
    memzero(b, sizeof b);
    memzero(n12, sizeof n12);
    END("trng_entropy_gate");
}

static void t_trng_raw(void)
{
    BEGIN();
    static uint8_t w[512];
    uint32_t windows = 64, failed = 0, ones = 0, maxcount = 0;
    uint64_t t = now_us();
    for (uint32_t k = 0; k < windows; k++) {
        leek_hw_rng_raw(w, sizeof w);
        if (entropy_health_check(w, sizeof w) != ENTROPY_OK) failed++;
        uint16_t hist[256] = { 0 };
        for (size_t i = 0; i < sizeof w; i++) {
            ones += (uint32_t)__builtin_popcount(w[i]);
            if (++hist[w[i]] > maxcount) maxcount = hist[w[i]];
        }
    }
    uint64_t us = now_us() - t;
    memzero(w, sizeof w);
    leek_hw_rng_stats_t s;
    leek_hw_rng_get_stats(&s);
    uint32_t bits = windows * 512 * 8;
    printf("  raw: %lu windows of 512 B, %lu failed the gate's health tests; ones %lu/%lu (%lu ppm off 1/2); "
           "most frequent byte %lu/512 (cutoff 16)\n",
           (unsigned long)windows, (unsigned long)failed, (unsigned long)ones, (unsigned long)bits,
           (unsigned long)((ones > bits / 2 ? ones - bits / 2 : bits / 2 - ones) * 1000000ull / bits),
           (unsigned long)maxcount);
    printf("  raw throughput %llu B/s; SAMPLE_CNT1=%lu blocks=%lu hw_errors=%lu timeouts=%lu "
           "raw_health_failures=%lu autocorr trys=%lu fails=%lu\n",
           (unsigned long long)(windows * 512ull * 1000000ull / (us ? us : 1)),
           (unsigned long)s.sample_cnt1, (unsigned long)s.blocks, (unsigned long)s.hw_errors,
           (unsigned long)s.timeouts, (unsigned long)s.raw_health_failures,
           (unsigned long)s.autocorr_trys, (unsigned long)s.autocorr_fails);
    CHECK(failed == 0, "raw TRNG windows failed the health tests");
    CHECK(s.timeouts == 0, "TRNG timed out");
    END("trng_raw_health");
}

static void t_esp_random(void)
{
    BEGIN();
    uint32_t first = esp_random(), same = 0;
    for (int i = 0; i < 1000; i++) same += esp_random() == first;
    CHECK(same < 2, "esp_random repeats");
    uint8_t buf[64];
    esp_fill_random(buf, sizeof buf);
    CHECK(entropy_health_check(buf, sizeof buf) == ENTROPY_OK, "esp_fill_random output");
    memzero(buf, sizeof buf);
    END("esp_random");
}

static void selftest_job(void *p) { *(int32_t *)p = zc_selftest(); }

static void t_zc_selftest(void)
{
    BEGIN();
    int32_t rc = -1;
    on_worker(selftest_job, &rc);
    CHECK(rc == 0, "zc_selftest (Poseidon known answer, Sinsemilla table) rc=%ld", (long)rc);
    END("zc_selftest");
}

static void t_bip39(void)
{
    BEGIN();
    static uint8_t seed[64];
    int done = 0;
    uint64_t total = 0;
    for (size_t i = 0; i < ZV_KEYS_COUNT && done < 6; i++) {
        const zv_key_vector *v = &ZV_KEYS[i];
        bool dup = false;
        for (size_t j = 0; j < i; j++)
            dup |= !strcmp(ZV_KEYS[j].mnemonic, v->mnemonic) && !strcmp(ZV_KEYS[j].passphrase, v->passphrase);
        if (dup) continue;
        uint64_t t = now_us();
        mnemonic_to_seed(v->mnemonic, v->passphrase, seed, NULL);
        total += now_us() - t;
        CHECK(memcmp(seed, v->seed, 64) == 0, "%s: BIP39 seed", v->name);
        done++;
    }
    memzero(seed, sizeof seed);
    printf("  %d mnemonics -> seed (PBKDF2-HMAC-SHA512, 2048 rounds): %llu ms each\n", done,
           (unsigned long long)(total / 1000 / (done ? done : 1)));
    END("bip39_seed");
}

typedef struct { const zv_key_vector *v; int32_t rc, ro; zs_account a, o; uint64_t us; } derive_job;

static void derive_fn(void *p)
{
    derive_job *j = p;
    uint64_t t = now_us();
    j->rc = zc_account_derive(j->v->seed, j->v->account, j->v->network, j->v->transparent_account_pubkey,
                              j->v->transparent_receiver, &j->a);
    j->us = now_us() - t;
    j->ro = zc_account_derive(j->v->seed, j->v->account, j->v->network, NULL, NULL, &j->o);
}

static void t_zip32(void)
{
    BEGIN();
    static derive_job j;
    uint64_t mn = UINT64_MAX, mx = 0, sum = 0;
    int ok = 0;
    for (size_t i = 0; i < ZV_KEYS_COUNT; i++) {
        j.v = &ZV_KEYS[i];
        on_worker(derive_fn, &j);
        bool good = j.rc == ZS_OK && j.ro == ZS_OK &&
                    !memcmp(j.a.seed_fingerprint, j.v->seed_fingerprint, 32) &&
                    !memcmp(j.a.orchard_fvk, j.v->orchard_fvk, 96) &&
                    !memcmp(j.a.orchard_address, j.v->orchard_address_raw, 43) &&
                    !strcmp(j.a.ufvk, j.v->ufvk) && !strcmp(j.a.ua, j.v->ua) &&
                    !strcmp(j.o.ua, j.v->ua_orchard_only);
        CHECK(good, "%s: seed fp, FVK, address, UFVK, UA", j.v->name);
        ok += good;
        if (j.us < mn) mn = j.us;
        if (j.us > mx) mx = j.us;
        sum += j.us;
    }
    printf("  %d/%u key vectors; one account (zc_account_derive, ZIP 32 Orchard + UFVK/UA): "
           "min %llu ms, avg %llu ms, max %llu ms (ESP32-S3: 750 ms)\n",
           ok, (unsigned)ZV_KEYS_COUNT, (unsigned long long)(mn / 1000),
           (unsigned long long)(sum / 1000 / ZV_KEYS_COUNT), (unsigned long long)(mx / 1000));
    memzero(&j, sizeof j);
    END("zip32_account");
}

/* ----------------------------------------------------------------- PCZT */

static const pczt_blob *blob_for(const char *file)
{
    const char *base = strrchr(file, '/');
    base = base ? base + 1 : file;
    for (unsigned i = 0; i < PCZT_BLOB_COUNT; i++)
        if (!strcmp(PCZT_BLOBS[i].name, base)) return &PCZT_BLOBS[i];
    return NULL;
}

typedef struct {
    const zv_pczt_vector *v;
    const pczt_blob *b;
    uint8_t seed[64];
    int32_t check_rc, sign_rc, verify_bad, refused_sign;
    uint32_t n, verified;
    uint64_t check_us, sign_us;
    zs_summary sum;
    zs_sig sigs[ZS_MAX_SIGS];
    char sighash[65];
} pczt_job;

static void hex32(const uint8_t *b, char out[65])
{
    static const char d[] = "0123456789abcdef";
    for (int i = 0; i < 32; i++) { out[2 * i] = d[b[i] >> 4]; out[2 * i + 1] = d[b[i] & 15]; }
    out[64] = 0;
}

static void pczt_fn(void *p)
{
    pczt_job *j = p;
    j->n = j->verified = 0;
    j->verify_bad = j->refused_sign = 0;
    j->sign_rc = -999;
    uint64_t t = now_us();
    int32_t err = 0;
    zc_ctx *ctx = zc_pczt_new(j->b->data, j->b->len, &err);
    j->check_rc = ctx ? zc_pczt_check(ctx, j->seed, j->v->account, j->v->network, &j->sum) : err;
    j->check_us = now_us() - t;
    /* Not even parsed: there is no context to sign with, which is the
       refusal (the host suite skips the sign attempt the same way). */
    if (!ctx) { j->refused_sign = 1; return; }
    if (j->check_rc != ZS_OK) {
        uint32_t n = 0;
        j->refused_sign = zc_pczt_sign(ctx, j->seed, j->v->account, j->v->network, j->sigs, ZS_MAX_SIGS, &n)
                          == ZS_E_NOT_CHECKED;
        zc_pczt_free(ctx);
        return;
    }
    hex32(j->sum.sighash, j->sighash);
    t = now_us();
    j->sign_rc = zc_pczt_sign(ctx, j->seed, j->v->account, j->v->network, j->sigs, ZS_MAX_SIGS, &j->n);
    j->sign_us = now_us() - t;
    for (uint32_t i = 0; i < j->n; i++) j->verified += zc_pczt_verify_sig(ctx, &j->sigs[i]) == 0;
    if (j->n) {
        zs_sig bad = j->sigs[0];
        bad.sig[5] ^= 1;
        j->verify_bad = zc_pczt_verify_sig(ctx, &bad) != 0;
    }
    zc_pczt_free(ctx);
}

static void t_pczt(void)
{
    static pczt_job j;
    static char last_mn[512], last_pp[128];
    static uint8_t last_seed[64];
    bool have_seed = false;
    uint64_t sign_total = 0, check_total = 0;
    int signed_n = 0;
    for (size_t i = 0; i < ZV_PCZT_COUNT; i++) {
        BEGIN();
        j.v = &ZV_PCZT[i];
        j.b = blob_for(j.v->file);
        char name[80];
        snprintf(name, sizeof name, "pczt_%s", j.v->name);
        CHECK(j.b != NULL, "vector file %s not embedded", j.v->file);
        if (!j.b) { END(name); continue; }
        /* PBKDF2 once per (mnemonic, passphrase), as the vectors repeat them. */
        if (!have_seed || strcmp(last_mn, j.v->mnemonic) || strcmp(last_pp, j.v->passphrase)) {
            mnemonic_to_seed(j.v->mnemonic, j.v->passphrase, last_seed, NULL);
            snprintf(last_mn, sizeof last_mn, "%s", j.v->mnemonic);
            snprintf(last_pp, sizeof last_pp, "%s", j.v->passphrase);
            have_seed = true;
        }
        memcpy(j.seed, last_seed, 64);
        on_worker(pczt_fn, &j);
        if (j.v->expect != 0) {
            CHECK(j.check_rc == j.v->expect, "refused with %ld, expected %ld", (long)j.check_rc,
                  (long)j.v->expect);
            CHECK(j.refused_sign, "a refused PCZT must not be signable");
        } else {
            CHECK(j.check_rc == ZS_OK, "check rc=%ld", (long)j.check_rc);
            if (j.check_rc == ZS_OK) {
                CHECK(!strcmp(j.sighash, j.v->sighash), "sighash %s, librustzcash %s", j.sighash, j.v->sighash);
                CHECK(j.sum.branch_id == j.v->branch_id, "branch id");
                CHECK(j.sum.fee == j.v->fee, "fee");
                CHECK(j.sum.n_outputs == j.v->n_outputs, "output count");
                CHECK(j.sum.n_tinputs == j.v->n_tinputs, "transparent input count");
                for (int k = 0; k < j.v->n_tinputs && k < j.sum.n_tinputs; k++) {
                    char sh[65];
                    hex32(j.sum.tinputs[k].sighash, sh);
                    CHECK(!strcmp(sh, j.v->tinputs[k].sighash), "transparent sighash %d", k);
                }
                CHECK(j.sign_rc == ZS_OK && j.n >= 1, "sign rc=%ld n=%lu", (long)j.sign_rc, (unsigned long)j.n);
                CHECK(j.verified == j.n, "%lu of %lu signatures verify", (unsigned long)j.verified,
                      (unsigned long)j.n);
                CHECK(j.verify_bad, "a corrupted signature verified");
                printf("  check %llu ms, sign %llu ms (%lu sigs)\n", (unsigned long long)(j.check_us / 1000),
                       (unsigned long long)(j.sign_us / 1000), (unsigned long)j.n);
                check_total += j.check_us;
                sign_total += j.sign_us;
                signed_n++;
            }
        }
        END(name);
    }
    if (signed_n)
        printf("  PCZT: %d signed; average check %llu ms, sign %llu ms\n", signed_n,
               (unsigned long long)(check_total / 1000 / signed_n),
               (unsigned long long)(sign_total / 1000 / signed_n));
    memzero(&j, sizeof j);
    memzero(last_seed, sizeof last_seed);
}

/* ---------------------------------------------------------------- flash */

static bool scratch_contains(const void *needle, size_t len)
{
    const uint8_t *m = (const uint8_t *)(XIP_BASE + LEEK_NVS_SCRATCH_OFFSET);
    for (size_t i = 0; i + len <= LEEK_NVS_SCRATCH_SIZE; i++)
        if (m[i] == *(const uint8_t *)needle && !memcmp(m + i, needle, len)) return true;
    return false;
}

static bool scratch_begin(void)
{
    nvs_flash_deinit();
    if (leek_nvs_select(LEEK_NVS_SCRATCH) != 0) return false;
    return nvs_flash_erase() == ESP_OK && nvs_flash_init() == ESP_OK;
}

static void scratch_end(void)
{
    nvs_flash_erase();          /* leave nothing behind, then point back at MAIN */
    leek_nvs_select(LEEK_NVS_MAIN);
}

static void t_nvs_scratch(void)
{
    BEGIN();
    CHECK(scratch_begin(), "format and mount the scratch region");
    nvs_handle_t h;
    uint8_t v1[48], v2[48], out[64];
    for (int i = 0; i < 48; i++) { v1[i] = (uint8_t)(0x31 + i); v2[i] = (uint8_t)(0xC1 ^ i); }
    uint64_t t = now_us();
    CHECK(nvs_open("lk_test", NVS_READWRITE, &h) == ESP_OK, "open");
    CHECK(nvs_set_blob(h, "k", v1, sizeof v1) == ESP_OK, "set");
    uint64_t set_us = now_us() - t;
    size_t len = sizeof out;
    t = now_us();
    CHECK(nvs_get_blob(h, "k", out, &len) == ESP_OK && len == 48 && !memcmp(out, v1, 48), "get");
    uint64_t get_us = now_us() - t;
    CHECK(nvs_set_blob(h, "k", v2, sizeof v2) == ESP_OK, "overwrite");
    CHECK(!scratch_contains(v1, sizeof v1), "overwritten value still on the chip");
    CHECK(nvs_set_u8(h, "u", 7) == ESP_OK, "u8");
    nvs_close(h);
    /* Reboot of the store. */
    CHECK(nvs_flash_deinit() == ESP_OK && nvs_flash_init() == ESP_OK, "remount");
    CHECK(nvs_open("lk_test", NVS_READONLY, &h) == ESP_OK, "namespace after remount");
    len = sizeof out;
    CHECK(nvs_get_blob(h, "k", out, &len) == ESP_OK && !memcmp(out, v2, 48), "value after remount");
    uint8_t u = 0;
    CHECK(nvs_get_u8(h, "u", &u) == ESP_OK && u == 7, "u8 after remount");
    nvs_close(h);
    CHECK(nvs_open("lk_test", NVS_READWRITE, &h) == ESP_OK && nvs_erase_key(h, "k") == ESP_OK, "erase");
    CHECK(!scratch_contains(v2, sizeof v2), "erased value still on the chip");
    /* Enough rewrites to compact every sector of the scratch region. */
    uint8_t big[700];
    t = now_us();
    int writes = 0;
    for (int r = 0; r < 120; r++) {
        memset(big, r, sizeof big);
        if (nvs_set_blob(h, "big", big, sizeof big) == ESP_OK) writes++;
    }
    uint64_t churn_us = now_us() - t;
    CHECK(writes == 120, "rewrites %d/120", writes);
    len = sizeof big;
    CHECK(nvs_get_blob(h, "big", big, &len) == ESP_OK && big[0] == 119 && big[699] == 119, "last rewrite");
    nvs_close(h);
    kv_stats_t s;
    kv_get_stats(leek_nvs_store(), &s);
    printf("  set %llu us, get %llu us; 120 x 700 B rewrites %llu ms (%llu ms each) with %lu compactions, "
           "%lu records zeroed\n", (unsigned long long)set_us, (unsigned long long)get_us,
           (unsigned long long)(churn_us / 1000), (unsigned long long)(churn_us / 120000),
           (unsigned long)s.compactions, (unsigned long)s.scrubbed);
    CHECK(s.compactions >= LEEK_NVS_SCRATCH_SIZE / KV_SECTOR_SIZE, "compaction not exercised");
    scratch_end();
    END("nvs_scratch_store");
}

static const zv_key_vector *vault_vector(void)
{
    for (size_t i = 0; i < ZV_KEYS_COUNT; i++)
        if (ZV_KEYS[i].network == ZCASH_NET_TEST && ZV_KEYS[i].account == 0 && !ZV_KEYS[i].passphrase[0])
            return &ZV_KEYS[i];
    return &ZV_KEYS[0];
}

static void t_vault(void)
{
    BEGIN();
    static ZcashAccount a;
    const zv_key_vector *v = vault_vector();
    static const char PIN[] = "246810";
    CHECK(scratch_begin(), "format and mount the scratch region");

    /* vault-crypt alone: a scratch key's blob through the store. */
    static uint8_t key[32], blob[96 + VAULT_CRYPT_OVERHEAD], back[96], plain[96];
    random_buffer(key, sizeof key);
    for (int i = 0; i < 96; i++) plain[i] = (uint8_t)(i * 7 + 1);
    size_t n = vault_encrypt(plain, sizeof plain, key, blob, sizeof blob);
    CHECK(n == sizeof plain + VAULT_CRYPT_OVERHEAD, "vault_encrypt");
    nvs_handle_t h;
    CHECK(nvs_open("lk_test", NVS_READWRITE, &h) == ESP_OK && nvs_set_blob(h, "scratch", blob, n) == ESP_OK,
          "store the sealed blob");
    nvs_close(h);
    CHECK(nvs_flash_deinit() == ESP_OK && nvs_flash_init() == ESP_OK, "remount");
    size_t len = sizeof blob;
    memset(blob, 0, sizeof blob);
    CHECK(nvs_open("lk_test", NVS_READONLY, &h) == ESP_OK && nvs_get_blob(h, "scratch", blob, &len) == ESP_OK,
          "read the sealed blob back");
    nvs_close(h);
    CHECK(vault_decrypt(blob, len, key, back, sizeof back) == sizeof plain && !memcmp(back, plain, 96),
          "vault_decrypt after the round trip");
    blob[20] ^= 1;
    CHECK(vault_decrypt(blob, len, key, back, sizeof back) == 0, "a tampered blob must not decrypt");
    memzero(key, sizeof key);
    memzero(back, sizeof back);

    /* The real vault, end to end. */
    CHECK(wallet_init() == WALLET_OK, "wallet_init");
    uint64_t t = now_us();
    CHECK(wallet_set_password(PIN, strlen(PIN)) == WALLET_OK, "wallet_set_password");
    uint64_t setpw = now_us() - t;
    t = now_us();
    CHECK(wallet_unlock(PIN, strlen(PIN)) == WALLET_OK, "wallet_unlock");
    uint64_t unlock = now_us() - t;
    uint8_t slot = wallet_add_mnemonic(v->mnemonic);
    CHECK(wallet_select_wallet(slot) == WALLET_OK, "store and select the mnemonic (slot %u)", slot);
    t = now_us();
    CHECK(zcash_account_derive(v->account, v->network, &a) == WALLET_OK, "zcash_account_derive");
    uint64_t derive = now_us() - t;
    CHECK(!strcmp(a.keys.ufvk, v->ufvk), "UFVK through the vault");
    CHECK(!strcmp(a.keys.ua, v->ua), "UA through the vault");
    CHECK(!strcmp(a.t_address, v->transparent_address), "t-address through the vault");
    CHECK(!scratch_contains(v->mnemonic, 24), "the mnemonic is on the chip in plaintext");
    wallet_lock();
    CHECK(zcash_account_derive(v->account, v->network, &a) == WALLET_ERROR_LOCKED, "derived while locked");
    CHECK(wallet_unlock("999999", 6) == WALLET_ERROR_WRONG_PASSWORD, "wrong PIN accepted");
    CHECK(wallet_unlock(PIN, strlen(PIN)) == WALLET_OK, "unlock again");
    static char mn[256];
    CHECK(wallet_get_mnemonic(mn, sizeof mn) == WALLET_OK && !strcmp(mn, v->mnemonic),
          "the stored mnemonic reads back");
    memzero(mn, sizeof mn);
    printf("  %s: set PIN %llu ms, unlock %llu ms, derive (vault + worker) %llu ms\n", v->name,
           (unsigned long long)(setpw / 1000), (unsigned long long)(unlock / 1000),
           (unsigned long long)(derive / 1000));
    CHECK(wallet_wipe() == WALLET_OK, "wallet_wipe");
    wallet_lock();
    memzero(&a, sizeof a);
    scratch_end();
    END("vault_roundtrip");
}

/* --------------------------------------------------------------- memory */

extern char __data_start__, __data_end__, __bss_start__, __bss_end__, __end__, __HeapLimit;
extern char __StackLimit, __StackTop;

static void memory_report(void)
{
    printf("LEEKMEM data %lu bss %lu heap_total %lu heap_free_now %lu heap_min_free %lu\n",
           (unsigned long)(&__data_end__ - &__data_start__), (unsigned long)(&__bss_end__ - &__bss_start__),
           (unsigned long)(&__HeapLimit - &__end__), (unsigned long)heap_caps_get_free_size(MALLOC_CAP_8BIT),
           (unsigned long)heap_caps_get_minimum_free_size(MALLOC_CAP_8BIT));
    printf("LEEKMEM main_stack %lu (exceptions and pre-scheduler only)\n",
           (unsigned long)(&__StackTop - &__StackLimit));
    static TaskStatus_t st[12];
    UBaseType_t n = uxTaskGetSystemState(st, 12, NULL);
    for (UBaseType_t i = 0; i < n; i++) {
        printf("LEEKMEM task %s stack_free_min %lu\n", st[i].pcTaskName,
               (unsigned long)(st[i].usStackHighWaterMark * sizeof(StackType_t)));
    }
    printf("LEEKMEM zcash_worker_stack %u selftest_stack %u (bytes allocated)\n",
           (unsigned)ZCASH_WORKER_STACK, 24u * 1024u);
}

void leek_selftests_print_summary(void)
{
    printf("LEEKCORE SUMMARY pass=%d fail=%d total_ms=%llu %s\n", n_pass, n_fail,
           (unsigned long long)run_ms, n_fail ? "FAIL" : "PASS");
}

void leek_selftests_run(void)
{
    printf("\nLEEKCORE begin: LeekWallet core on RP2350, %lu Hz, FreeRTOS single core\n",
           (unsigned long)clock_get_hz(clk_sys));
    run_start_us = now_us();
    n_pass = n_fail = 0;
    t_heap_caps();
    t_flash_layout();
    t_trng_gate();
    t_trng_raw();
    t_esp_random();
    t_zc_selftest();
    t_bip39();
    t_zip32();
    t_pczt();
    t_nvs_scratch();
    t_vault();
    run_ms = (now_us() - run_start_us) / 1000;
    memory_report();
    leek_selftests_print_summary();
}
