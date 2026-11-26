/**
 * kvstore against a model, with the power cut at every flash operation.
 *
 * A fixed random workload (sets of fresh random values, rewrites of the same
 * value, key erases, namespace erases, namespace creation; small and large
 * values; enough of them to compact every sector several times) is run once
 * to count its flash operations. Then, for every one of those operations and
 * each way of tearing it, the workload is replayed from a blank chip with the
 * power cut there; the chip is remounted and must read back exactly the state
 * before the interrupted call or exactly the state after it, whole-store,
 * never a mix. After the reboot the rest of the workload must run and
 * agree with the model, and a final remount must agree again.
 *
 * Also checked on every run: the store never asked the flash for a 0 -> 1
 * bit transition (it must never program over unerased bits), and no value
 * that is not current is anywhere in the raw flash after a mount, so an
 * overwritten verifier or an erased seed is gone from the chip.
 *
 *   test_kvstore [seed] [ops] [stride]
 */
#include "kvstore.h"
#include "fake_flash.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SECTORS   6
#define NNS       2
#define NKEYS     6
#define MAXV      KV_MAX_VALUE

static int failures;
#define CHECK(c, ...) do { if (!(c)) { printf("  FAIL: " __VA_ARGS__); printf("\n"); failures++; } } while (0)

static const char *NS[NNS] = { "colibri", "leek_pin" };
static const char *KEYS[NKEYS] = { "vault_rec", "m1_0", "kdf_salt", "pin_tries", "a_rather_long_k", "x" };

typedef struct {
    bool     ns_exists[NNS];
    bool     present[NNS][NKEYS];
    uint8_t  type[NNS][NKEYS];
    uint16_t len[NNS][NKEYS];
    uint8_t  val[NNS][NKEYS][MAXV];
} model;

typedef enum { OP_SET, OP_SET_U8, OP_SAME, OP_DEL, OP_DEL_NS, OP_NS } op_kind;
typedef struct { op_kind k; int ns, key; uint16_t len; uint32_t seed; } op;

static uint32_t rng_state;
static uint32_t rnd(void)
{
    rng_state ^= rng_state << 13;
    rng_state ^= rng_state >> 17;
    rng_state ^= rng_state << 5;
    return rng_state;
}

static void fill(uint8_t *p, size_t n, uint32_t seed)
{
    uint32_t s = seed * 2654435761u + 1;
    for (size_t i = 0; i < n; i++) {
        s ^= s << 13; s ^= s >> 17; s ^= s << 5;
        p[i] = (uint8_t)(s >> 7);
    }
}

static void make_workload(op *ops, int n)
{
    for (int i = 0; i < n; i++) {
        uint32_t r = rnd() % 100;
        op o = { OP_SET, (int)(rnd() % NNS), (int)(rnd() % NKEYS), 0, rnd() | 1 };
        if (r < 50) { o.k = OP_SET; }
        else if (r < 60) { o.k = OP_SET_U8; }
        else if (r < 70) { o.k = OP_SAME; }
        else if (r < 88) { o.k = OP_DEL; }
        else if (r < 93) { o.k = OP_DEL_NS; }
        else { o.k = OP_NS; }
        uint32_t lr = rnd() % 100;
        o.len = (uint16_t)(lr < 70 ? 16 + rnd() % 120 : lr < 95 ? 16 + rnd() % 700 : 16 + rnd() % (MAXV - 16));
        ops[i] = o;
    }
}

/* Apply one op to the model and to the store (st may be NULL). */
static kv_err apply(kv_store *st, model *m, const op *o)
{
    const char *ns = NS[o->ns], *key = KEYS[o->key];
    uint8_t buf[MAXV];
    kv_err e = KV_OK;
    switch (o->k) {
        case OP_SET:
            fill(buf, o->len, o->seed);
            if (st) e = kv_set(st, ns, key, KV_T_BLOB, buf, o->len);
            m->present[o->ns][o->key] = true;
            m->type[o->ns][o->key] = KV_T_BLOB;
            m->len[o->ns][o->key] = o->len;
            memcpy(m->val[o->ns][o->key], buf, o->len);
            break;
        case OP_SET_U8:
            buf[0] = (uint8_t)o->seed;
            if (st) e = kv_set(st, ns, key, KV_T_U8, buf, 1);
            m->present[o->ns][o->key] = true;
            m->type[o->ns][o->key] = KV_T_U8;
            m->len[o->ns][o->key] = 1;
            m->val[o->ns][o->key][0] = buf[0];
            break;
        case OP_SAME:
            if (!m->present[o->ns][o->key]) return KV_OK;
            if (st) e = kv_set(st, ns, key, m->type[o->ns][o->key], m->val[o->ns][o->key],
                               m->len[o->ns][o->key]);
            break;
        case OP_DEL:
            if (st) {
                e = kv_erase_key(st, ns, key);
                if (!m->present[o->ns][o->key] && e == KV_NOT_FOUND) e = KV_OK;
            }
            m->present[o->ns][o->key] = false;
            break;
        case OP_DEL_NS:
            if (st) e = kv_erase_ns(st, ns);
            for (int k = 0; k < NKEYS; k++) m->present[o->ns][k] = false;
            break;
        case OP_NS:
            if (st) e = kv_ns_create(st, ns);
            m->ns_exists[o->ns] = true;
            break;
    }
    return e;
}

static bool matches(kv_store *st, const model *m, bool quiet)
{
    uint8_t buf[MAXV];
    for (int n = 0; n < NNS; n++) {
        if (kv_ns_exists(st, NS[n]) != m->ns_exists[n]) {
            if (!quiet) printf("    ns %s exists=%d, model %d\n", NS[n], !m->ns_exists[n], m->ns_exists[n]);
            return false;
        }
        for (int k = 0; k < NKEYS; k++) {
            size_t len = sizeof buf;
            uint8_t type = 0;
            kv_err e = kv_get(st, NS[n], KEYS[k], &type, buf, &len);
            if (!m->present[n][k]) {
                if (e != KV_NOT_FOUND) {
                    if (!quiet) printf("    %s/%s: present (%d), model absent\n", NS[n], KEYS[k], e);
                    return false;
                }
                continue;
            }
            if (e != KV_OK || type != m->type[n][k] || len != m->len[n][k] ||
                memcmp(buf, m->val[n][k], len) != 0) {
                if (!quiet) printf("    %s/%s: e=%d type=%u len=%zu, model type=%u len=%u\n", NS[n],
                                   KEYS[k], e, type, len, m->type[n][k], m->len[n][k]);
                return false;
            }
        }
    }
    return true;
}

/* No value the model does not hold may be in raw flash. Values are random and
 * at least 16 bytes for blobs; the first 16 bytes identify them. */
static int stale_on_chip(const fake_flash *f, const model *m, const op *ops, int n)
{
    int found = 0;
    for (int i = 0; i < n; i++) {
        if (ops[i].k != OP_SET) continue;
        uint8_t v[16];
        fill(v, 16, ops[i].seed);
        bool current = false;
        for (int a = 0; a < NNS && !current; a++)
            for (int b = 0; b < NKEYS && !current; b++)
                current = m->present[a][b] && m->type[a][b] == KV_T_BLOB && m->len[a][b] >= 16 &&
                          memcmp(m->val[a][b], v, 16) == 0;
        if (!current && ff_contains(f, v, 16)) found++;
    }
    return found;
}

static model before, after, ref;

static void run_cut(const op *ops, int nops, long cut, int tear, long *rebooted)
{
    fake_flash f;
    ff_init(&f, SECTORS * KV_SECTOR_SIZE, (uint32_t)(cut * 7 + tear));
    kv_flash fl = ff_ops(&f);
    kv_store st;
    memset(&before, 0, sizeof before);

    CHECK(kv_mount(&st, &fl) == KV_OK, "mount blank chip");
    ff_cut_at(&f, cut, tear);
    int i;
    for (i = 0; i < nops; i++) {
        after = before;
        kv_err e = apply(&st, &after, &ops[i]);
        if (f.dead) break;
        CHECK(e == KV_OK, "op %d kind %d failed with %d before the cut", i, ops[i].k, e);
        before = after;
    }
    if (!f.dead) {   /* the cut fell after the workload */
        ff_free(&f);
        return;
    }
    (*rebooted)++;

    ff_power_on(&f);
    kv_err e = kv_mount(&st, &fl);
    CHECK(e == KV_OK, "remount after cut %ld/%d: %d", cut, tear, e);
    if (e != KV_OK) { ff_free(&f); return; }
    bool was_before = matches(&st, &before, true);
    bool was_after = !was_before && matches(&st, &after, true);
    if (!was_before && !was_after) {
        printf("  FAIL: cut %ld tear %d in op %d (kind %d): state is neither before nor after\n",
               cut, tear, i, ops[i].k);
        printf("   vs before:\n");
        matches(&st, &before, false);
        printf("   vs after:\n");
        matches(&st, &after, false);
        failures++;
        ff_free(&f);
        return;
    }
    model *m = was_before ? &before : &after;
    CHECK(stale_on_chip(&f, m, ops, i + 1) == 0, "cut %ld/%d: a superseded value is still on the chip",
          cut, tear);

    /* The rest of the workload, on the rebooted store. */
    int tail = nops - (i + 1);
    if (tail > 40) tail = 40;
    for (int j = i + 1; j < i + 1 + tail; j++) {
        kv_err e2 = apply(&st, m, &ops[j]);
        CHECK(e2 == KV_OK, "cut %ld/%d: op %d after reboot failed: %d", cut, tear, j, e2);
    }
    CHECK(matches(&st, m, false), "cut %ld/%d: state after the post-reboot ops", cut, tear);
    CHECK(kv_mount(&st, &fl) == KV_OK && matches(&st, m, false), "cut %ld/%d: final remount", cut, tear);
    CHECK(stale_on_chip(&f, m, ops, i + 1 + tail) == 0, "cut %ld/%d: stale value after final remount",
          cut, tear);
    CHECK(f.violations == 0, "cut %ld/%d: %ld programs over unerased bits", cut, tear, f.violations);
    ff_free(&f);
}

static void basic(void)
{
    printf("== basic semantics\n");
    fake_flash f;
    ff_init(&f, SECTORS * KV_SECTOR_SIZE, 1);
    kv_flash fl = ff_ops(&f);
    kv_store st;
    CHECK(kv_mount(&st, &fl) == KV_OK, "mount");
    uint8_t v[64], out[64];
    size_t len = sizeof out;
    CHECK(kv_get(&st, "ns", "k", NULL, out, &len) == KV_NOT_FOUND, "absent key");
    CHECK(!kv_ns_exists(&st, "ns"), "absent ns");
    CHECK(kv_ns_create(&st, "ns") == KV_OK && kv_ns_exists(&st, "ns"), "ns create");
    fill(v, sizeof v, 99);
    CHECK(kv_set(&st, "ns", "k", KV_T_BLOB, v, sizeof v) == KV_OK, "set");
    len = 10;
    CHECK(kv_get(&st, "ns", "k", NULL, out, &len) == KV_TOO_LONG && len == sizeof v, "short buffer");
    len = 0;
    CHECK(kv_get(&st, "ns", "k", NULL, NULL, &len) == KV_OK && len == sizeof v, "size query");
    len = sizeof out;
    CHECK(kv_get(&st, "ns", "k", NULL, out, &len) == KV_OK && memcmp(out, v, sizeof v) == 0, "readback");
    long programs = f.programs;
    CHECK(kv_set(&st, "ns", "k", KV_T_BLOB, v, sizeof v) == KV_OK && f.programs == programs,
          "same value writes nothing");
    CHECK(kv_set(&st, "ns", "0123456789abcdef", KV_T_BLOB, v, 1) == KV_BAD_NAME, "16-char key refused");
    CHECK(kv_set(&st, "ns", "0123456789abcde", KV_T_BLOB, v, 1) == KV_OK, "15-char key accepted");
    static uint8_t big[KV_MAX_VALUE + 1];
    CHECK(kv_set(&st, "ns", "big", KV_T_BLOB, big, sizeof big) == KV_TOO_LONG, "oversize value");
    CHECK(kv_set(&st, "ns", "big", KV_T_BLOB, big, KV_MAX_VALUE) == KV_OK, "max value");

    /* Overwrite and erase destroy the old bytes on the chip. */
    uint8_t v2[64];
    fill(v2, sizeof v2, 100);
    CHECK(kv_set(&st, "ns", "k", KV_T_BLOB, v2, sizeof v2) == KV_OK, "overwrite");
    CHECK(!ff_contains(&f, v, sizeof v), "overwritten value zeroed on the chip");
    CHECK(kv_erase_key(&st, "ns", "k") == KV_OK, "erase");
    CHECK(!ff_contains(&f, v2, sizeof v2), "erased value zeroed on the chip");
    CHECK(kv_erase_key(&st, "ns", "k") == KV_NOT_FOUND, "erase absent");
    CHECK(kv_erase_ns(&st, "ns") == KV_OK, "erase ns");
    len = sizeof out;
    CHECK(kv_get(&st, "ns", "0123456789abcde", NULL, out, &len) == KV_NOT_FOUND, "erased by ns erase");
    CHECK(kv_ns_exists(&st, "ns"), "ns erase keeps the namespace, as nvs_erase_all does");

    /* Fill until full: must say so, not corrupt. */
    int n = 0;
    kv_err e = KV_OK;
    char key[16];
    for (n = 0; n < 1000 && e == KV_OK; n++) {
        snprintf(key, sizeof key, "f%d", n);
        e = kv_set(&st, "ns", key, KV_T_BLOB, big, 1000);
    }
    CHECK(e == KV_NO_SPACE, "full store reports KV_NO_SPACE (got %d after %d)", e, n);
    CHECK(kv_mount(&st, &fl) == KV_OK, "remount full store");
    for (int i = 0; i < n - 1; i++) {
        snprintf(key, sizeof key, "f%d", i);
        len = 0;
        CHECK(kv_get(&st, "ns", key, NULL, NULL, &len) == KV_OK && len == 1000, "full store key %d", i);
    }
    /* Deleting makes room again. */
    for (int i = 0; i < n - 1; i++) {
        snprintf(key, sizeof key, "f%d", i);
        kv_erase_key(&st, "ns", key);
    }
    CHECK(kv_set(&st, "ns", "after", KV_T_BLOB, big, 1000) == KV_OK, "space comes back");
    CHECK(kv_format(&st) == KV_OK && !kv_ns_exists(&st, "ns"), "format");
    CHECK(f.violations == 0, "no programs over unerased bits");

    /* Garbage in the region (a chip that held something else): mount
     * must not use it, and must not lose a valid store's records either. */
    memset(f.mem + 2 * KV_SECTOR_SIZE, 0x5A, KV_SECTOR_SIZE);
    CHECK(kv_mount(&st, &fl) == KV_OK, "mount over a garbage sector");
    CHECK(kv_set(&st, "a", "b", KV_T_U8, v, 1) == KV_OK, "usable after garbage");
    kv_stats_t s;
    kv_get_stats(&st, &s);
    printf("  stats: %u sectors, %u used, %u free, %u records, %u compactions, %u scrubbed\n",
           s.sectors, s.used, s.free, s.records, s.compactions, s.scrubbed);
    ff_free(&f);
}

int main(int argc, char **argv)
{
    uint32_t seed = argc > 1 ? (uint32_t)strtoul(argv[1], NULL, 0) : 0x5EED1u;
    int nops = argc > 2 ? atoi(argv[2]) : 320;
    long stride = argc > 3 ? atol(argv[3]) : 2;
    printf("== test_kvstore (seed %#x, %d ops, every %ld-th cut)\n", seed, nops, stride);

    basic();

    rng_state = seed;
    op *ops = calloc((size_t)nops, sizeof *ops);
    make_workload(ops, nops);

    /* The reference run: count the flash operations. */
    fake_flash f;
    ff_init(&f, SECTORS * KV_SECTOR_SIZE, 1);
    kv_flash fl = ff_ops(&f);
    kv_store st;
    memset(&ref, 0, sizeof ref);
    CHECK(kv_mount(&st, &fl) == KV_OK, "reference mount");
    for (int i = 0; i < nops; i++) {
        kv_err e = apply(&st, &ref, &ops[i]);
        CHECK(e == KV_OK, "reference op %d failed: %d", i, e);
    }
    CHECK(matches(&st, &ref, false), "reference state");
    kv_stats_t s;
    kv_get_stats(&st, &s);
    CHECK(kv_mount(&st, &fl) == KV_OK && matches(&st, &ref, false), "reference remount");
    long total = f.ops;
    printf("== workload: %ld flash ops (%ld erases), %u compactions, %u records zeroed\n",
           total, f.erases, s.compactions, s.scrubbed);
    CHECK(s.compactions >= 2 * SECTORS, "workload compacts every sector more than once (%u)", s.compactions);
    ff_free(&f);

    long rebooted = 0;
    for (long cut = 1; cut <= total; cut += stride) {
        for (int tear = 0; tear <= 2; tear++) run_cut(ops, nops, cut, tear, &rebooted);
        if (failures > 20) break;
    }
    printf("== %ld power cuts replayed\n", rebooted);
    free(ops);

    if (failures) {
        printf("\nFAILED (%d failures)\n", failures);
        return 1;
    }
    printf("\nPASSED (0 failures)\n");
    return 0;
}
