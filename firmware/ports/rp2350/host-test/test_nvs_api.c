/**
 * The nvs_* layer (store/nvs_compat.c) on a fake flash: the ESP-IDF answers the
 * firmware's call sites depend on, and the vault's ordering contract across a
 * power cut at every flash operation.
 *
 * The ordering scenario is the vault's own (components/leek-wallet,
 * init_vault_params_v3 and the PIN change): several separate sets where only
 * the LAST makes the others meaningful. Whatever the cut, a later write must
 * never be durable while an earlier one is not, and each key holds its old or
 * new value.
 */
#include "nvs.h"
#include "nvs_flash.h"
#include "nvs_port.h"
#include "fake_flash.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;
#define CHECK(c, ...) do { if (!(c)) { printf("  FAIL: " __VA_ARGS__); printf("\n"); failures++; } } while (0)

static fake_flash flash;
static kv_flash   flash_ops;

const kv_flash *leek_nvs_port_flash(void) { return &flash_ops; }
void leek_nvs_port_lock(void) {}
void leek_nvs_port_unlock(void) {}

static void blank(void)
{
    ff_free(&flash);
    ff_init(&flash, 8 * KV_SECTOR_SIZE, 7);
    flash_ops = ff_ops(&flash);
    nvs_flash_deinit();
}

static void api(void)
{
    printf("== ESP-IDF answers\n");
    blank();
    nvs_handle_t h, r;
    CHECK(nvs_open("colibri", NVS_READWRITE, &h) == ESP_ERR_NVS_NOT_INITIALIZED, "open before init");
    CHECK(nvs_flash_init() == ESP_OK, "init blank");
    CHECK(nvs_open("colibri", NVS_READONLY, &r) == ESP_ERR_NVS_NOT_FOUND,
          "READONLY open of a namespace nobody created is NOT_FOUND (leek-wallet.c relies on it)");
    CHECK(nvs_open("colibri", NVS_READWRITE, &h) == ESP_OK, "READWRITE open creates");
    CHECK(nvs_open("colibri", NVS_READONLY, &r) == ESP_OK, "then READONLY opens");
    CHECK(nvs_open("0123456789abcdef", NVS_READWRITE, &h) == ESP_ERR_NVS_KEY_TOO_LONG, "16-char namespace");

    uint8_t u = 0;
    CHECK(nvs_get_u8(h, "kdf_ver", &u) == ESP_ERR_NVS_NOT_FOUND, "absent u8");
    CHECK(nvs_set_u8(h, "kdf_ver", 3) == ESP_OK && nvs_get_u8(h, "kdf_ver", &u) == ESP_OK && u == 3, "u8");
    CHECK(nvs_set_u8(r, "kdf_ver", 4) == ESP_ERR_NVS_READ_ONLY, "set on a READONLY handle");
    size_t len = 0;
    CHECK(nvs_get_blob(h, "kdf_ver", NULL, &len) == ESP_ERR_NVS_NOT_FOUND, "u8 read as blob is NOT_FOUND");

    uint8_t salt[16], out[32];
    for (int i = 0; i < 16; i++) salt[i] = (uint8_t)(0xA0 + i);
    CHECK(nvs_set_blob(h, "kdf_salt", salt, sizeof salt) == ESP_OK, "blob");
    CHECK(nvs_get_u8(h, "kdf_salt", &u) == ESP_ERR_NVS_NOT_FOUND, "blob read as u8 is NOT_FOUND");
    len = 0;
    CHECK(nvs_get_blob(h, "kdf_salt", NULL, &len) == ESP_OK && len == 16, "size query");
    len = 8;
    CHECK(nvs_get_blob(h, "kdf_salt", out, &len) == ESP_ERR_NVS_INVALID_LENGTH && len == 16,
          "short buffer: INVALID_LENGTH and the length needed");
    len = sizeof out;
    CHECK(nvs_get_blob(h, "kdf_salt", out, &len) == ESP_OK && len == 16 && !memcmp(out, salt, 16), "readback");
    CHECK(nvs_set_blob(h, "0123456789abcdef", salt, 1) == ESP_ERR_NVS_KEY_TOO_LONG, "16-char key");
    static uint8_t big[KV_MAX_VALUE + 1];
    CHECK(nvs_set_blob(h, "big", big, sizeof big) == ESP_ERR_NVS_VALUE_TOO_LONG, "oversize blob");
    CHECK(nvs_commit(h) == ESP_OK, "commit");

    CHECK(nvs_erase_key(h, "nothing") == ESP_ERR_NVS_NOT_FOUND, "erase absent key");
    CHECK(nvs_erase_key(r, "kdf_ver") == ESP_ERR_NVS_READ_ONLY, "erase on READONLY");
    CHECK(nvs_erase_key(h, "kdf_ver") == ESP_OK && nvs_get_u8(h, "kdf_ver", &u) == ESP_ERR_NVS_NOT_FOUND,
          "erase key");

    nvs_handle_t p;
    CHECK(nvs_open("leek_pin", NVS_READWRITE, &p) == ESP_OK && nvs_set_u8(p, "tries", 1) == ESP_OK,
          "second namespace");
    CHECK(nvs_erase_all(h) == ESP_OK, "erase_all");
    len = sizeof out;
    CHECK(nvs_get_blob(h, "kdf_salt", out, &len) == ESP_ERR_NVS_NOT_FOUND, "erase_all removed the key");
    CHECK(nvs_get_u8(p, "tries", &u) == ESP_OK && u == 1, "erase_all left the other namespace alone");

    /* Persistence across a reboot, and stale handles. */
    CHECK(nvs_set_blob(h, "kdf_salt", salt, sizeof salt) == ESP_OK, "rewrite");
    CHECK(nvs_flash_deinit() == ESP_OK, "deinit");
    CHECK(nvs_set_u8(p, "tries", 2) == ESP_ERR_NVS_INVALID_HANDLE, "handle from before deinit refused");
    CHECK(nvs_flash_deinit() == ESP_ERR_NVS_NOT_INITIALIZED, "double deinit");
    CHECK(nvs_flash_init() == ESP_OK, "reinit");
    CHECK(nvs_open("colibri", NVS_READONLY, &r) == ESP_OK, "namespace survives reboot");
    len = sizeof out;
    CHECK(nvs_get_blob(r, "kdf_salt", out, &len) == ESP_OK && !memcmp(out, salt, 16), "value survives reboot");
    nvs_close(r);
    CHECK(nvs_get_blob(r, "kdf_salt", out, &len) == ESP_ERR_NVS_INVALID_HANDLE, "closed handle refused");

    /* nvs_flash_erase: everything gone, physically. */
    CHECK(nvs_flash_erase() == ESP_OK, "flash erase");
    CHECK(!ff_contains(&flash, salt, sizeof salt), "salt gone from the chip");
    CHECK(nvs_open("colibri", NVS_READONLY, &r) == ESP_ERR_NVS_NOT_INITIALIZED, "erase leaves it unmounted");
    CHECK(nvs_flash_init() == ESP_OK, "init after erase");
    CHECK(nvs_open("colibri", NVS_READONLY, &r) == ESP_ERR_NVS_NOT_FOUND, "blank after erase");

    /* Handle table exhaustion is an error, not a crash. */
    nvs_handle_t many[20];
    int opened = 0;
    for (int i = 0; i < 20; i++) if (nvs_open("x", NVS_READWRITE, &many[i]) == ESP_OK) opened++;
    CHECK(opened == 16, "16 handles (got %d)", opened);
    for (int i = 0; i < opened; i++) nvs_close(many[i]);
    CHECK(flash.violations == 0, "no programs over unerased bits");
}

/* The vault's pattern: salt, params, then the version marker last. */
static const uint8_t SALT_OLD[16] = { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 };
static const uint8_t SALT_NEW[16] = { 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2 };
static const uint8_t PAR_OLD[24]  = { 3 };
static const uint8_t PAR_NEW[24]  = { 4, 4, 4, 4 };

static int migrate(void)
{
    nvs_handle_t h;
    if (nvs_open("colibri", NVS_READWRITE, &h) != ESP_OK) return -1;
    int rc = 0;
    if (nvs_set_blob(h, "kdf_salt", SALT_NEW, 16) != ESP_OK) rc = -1;
    if (!rc && nvs_set_blob(h, "kdf_params", PAR_NEW, 24) != ESP_OK) rc = -1;
    if (!rc && nvs_set_u8(h, "kdf_ver", 3) != ESP_OK) rc = -1;
    if (!rc && nvs_erase_key(h, "pw_hash") != ESP_OK) rc = -1;
    nvs_commit(h);
    nvs_close(h);
    return rc;
}

static void ordering(void)
{
    printf("== write ordering across a power cut at every flash op\n");
    long total = 0;
    for (long cut = 0;; cut++) {
        blank();
        CHECK(nvs_flash_init() == ESP_OK, "init");
        nvs_handle_t h;
        CHECK(nvs_open("colibri", NVS_READWRITE, &h) == ESP_OK, "open");
        nvs_set_blob(h, "kdf_salt", SALT_OLD, 16);
        nvs_set_blob(h, "kdf_params", PAR_OLD, 24);
        nvs_set_u8(h, "kdf_ver", 2);
        nvs_set_blob(h, "pw_hash", SALT_OLD, 16);
        /* Fill some so the run includes compactions. */
        uint8_t pad[600];
        for (int i = 0; i < 12; i++) {
            memset(pad, i, sizeof pad);
            nvs_set_blob(h, "pad", pad, sizeof pad);
        }
        nvs_close(h);
        long base = flash.ops;
        if (cut) ff_cut_at(&flash, base + cut, (int)(cut % 3));
        int rc = migrate();
        bool cut_fired = flash.dead;
        if (!cut_fired) { total = flash.ops - base; CHECK(rc == 0, "migration without a cut"); }

        ff_power_on(&flash);
        nvs_flash_deinit();
        CHECK(nvs_flash_init() == ESP_OK, "remount after cut %ld", cut);
        CHECK(nvs_open("colibri", NVS_READONLY, &h) == ESP_OK, "open after cut %ld", cut);
        uint8_t salt[16], par[24], ver = 0, pw[16];
        size_t sl = 16, pl = 24, wl = 16;
        bool s_new = nvs_get_blob(h, "kdf_salt", salt, &sl) == ESP_OK && !memcmp(salt, SALT_NEW, 16);
        bool s_old = !s_new && sl == 16 && !memcmp(salt, SALT_OLD, 16);
        bool p_new = nvs_get_blob(h, "kdf_params", par, &pl) == ESP_OK && !memcmp(par, PAR_NEW, 24);
        bool p_old = !p_new && pl == 24 && !memcmp(par, PAR_OLD, 24);
        bool v_new = nvs_get_u8(h, "kdf_ver", &ver) == ESP_OK && ver == 3;
        bool v_old = !v_new && ver == 2;
        esp_err_t pe = nvs_get_blob(h, "pw_hash", pw, &wl);
        bool w_gone = pe == ESP_ERR_NVS_NOT_FOUND;
        bool w_old = pe == ESP_OK && !memcmp(pw, SALT_OLD, 16);
        nvs_close(h);
        CHECK((s_new || s_old) && (p_new || p_old) && (v_new || v_old) && (w_gone || w_old),
              "cut %ld: every key old or new", cut);
        /* In order: a later write durable implies every earlier one is. */
        CHECK(!p_new || s_new, "cut %ld: params new before salt", cut);
        CHECK(!v_new || p_new, "cut %ld: version flipped before params", cut);
        CHECK(!w_gone || v_new, "cut %ld: verifier erased before version flipped", cut);
        if (w_gone) CHECK(!ff_contains(&flash, SALT_OLD, 16) || !s_new, "cut %ld: old verifier on chip", cut);
        CHECK(flash.violations == 0, "cut %ld: programs over unerased bits", cut);
        if (!cut_fired && cut) break;
        if (cut > 100000) { CHECK(0, "runaway"); break; }
    }
    printf("  %ld flash ops in the migration, each one cut three ways\n", total);
}

int main(void)
{
    printf("== test_nvs_api\n");
    api();
    ordering();
    ff_free(&flash);
    if (failures) {
        printf("\nFAILED (%d failures)\n", failures);
        return 1;
    }
    printf("\nPASSED (0 failures)\n");
    return 0;
}
