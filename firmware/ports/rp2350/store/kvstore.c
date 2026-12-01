/**
 * LeekWallet RP2350 key/value store. See kvstore.h for the design.
 *
 * Callers serialise: the index below is shared scratch, rebuilt from flash at
 * the start of every operation, so nothing in RAM can disagree with the chip
 * for longer than one call. Rebuilding costs a read of the region and a CRC of
 * every record (a few milliseconds for 64 KB); in exchange there is no cached
 * state for a power cut, a bug or a second store to make stale.
 */

#include "kvstore.h"

#include <string.h>

#define SEC_MAGIC     0x3153454Cu   /* "LES1" */
#define SEC_VERSION   1u
#define REC_MAGIC     0x3152454Cu   /* "LER1" */
#define COMMIT_MAGIC  0x5A17C0DEu
#define DATA_PAGES    (KV_PAGES_PER_SEC - 1u)

/* Free sectors kept back from ordinary writes so compaction always has
 * somewhere to copy to, even after a power cut wasted part of a sector in the
 * middle of an earlier compaction. Two tolerates one such cut per compaction;
 * mount also erases any sector whose live records were all copied already. */
#define GC_RESERVE    2u

enum { SEC_FREE = 0, SEC_USED = 1 };

typedef struct {
    uint32_t magic, version, sector_seq, crc;
} sec_hdr;

typedef struct {
    uint32_t magic, seq;
    uint8_t  type, ns_len, key_len, pages;
    uint16_t len, rsv;
    char     ns[16], key[16];
    uint32_t crc;           /* over the 48 bytes above, then the value */
} rec_hdr;

_Static_assert(sizeof(sec_hdr) == 16, "sector header layout");
_Static_assert(sizeof(rec_hdr) == KV_REC_HDR_SIZE, "record header layout");
_Static_assert(KV_REC_HDR_SIZE + KV_MAX_VALUE + 4 <= DATA_PAGES * KV_PAGE_SIZE,
               "the largest record must fit one sector");

/* ---------------------------------------------------------------- index */

typedef struct {
    uint8_t  sec, page, pages, type;
    uint32_t seq;
    uint32_t hash;      /* of (ns, key); key "" for KV_T_NS / KV_T_DEL_NS */
} idx_ent;

#define IDX_MAX (KV_MAX_SECTORS * DATA_PAGES)
static idx_ent idx[IDX_MAX];
static uint32_t nidx;

/* ------------------------------------------------------------- helpers */

uint32_t kv_crc32(uint32_t crc, const void *data, size_t len)
{
    static uint32_t table[256];
    static bool ready;
    if (!ready) {
        for (uint32_t i = 0; i < 256; i++) {
            uint32_t c = i;
            for (int k = 0; k < 8; k++) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            table[i] = c;
        }
        ready = true;
    }
    const uint8_t *p = data;
    crc = ~crc;
    while (len--) crc = table[(crc ^ *p++) & 0xFF] ^ (crc >> 8);
    return ~crc;
}

static uint32_t name_hash(const char *ns, const char *key)
{
    uint32_t h = 2166136261u;
    for (const char *s = ns; *s; s++) h = (h ^ (uint8_t)*s) * 16777619u;
    h = (h ^ 0xFFu) * 16777619u;
    for (const char *s = key; *s; s++) h = (h ^ (uint8_t)*s) * 16777619u;
    return h;
}

static bool is_data_type(uint8_t t) { return t == KV_T_U8 || t == KV_T_BLOB || t == KV_T_DEL; }

static uint32_t sec_off(uint32_t sec) { return sec * KV_SECTOR_SIZE; }
static uint32_t page_off(uint32_t sec, uint32_t page) { return sec * KV_SECTOR_SIZE + page * KV_PAGE_SIZE; }

static kv_err rd(kv_store *st, uint32_t off, void *buf, uint32_t len)
{
    return st->fl.read(st->fl.ctx, off, buf, len) == 0 ? KV_OK : KV_IO;
}

static bool all_ff(const uint8_t *p, size_t n)
{
    for (size_t i = 0; i < n; i++) if (p[i] != 0xFF) return false;
    return true;
}

static bool name_ok(const char *s, bool allow_empty)
{
    if (!s) return false;
    size_t n = strnlen(s, KV_NAME_MAX + 1);
    if (n > KV_NAME_MAX) return false;
    return allow_empty || n > 0;
}

static uint32_t rec_pages(size_t len)
{
    return (uint32_t)((KV_REC_HDR_SIZE + len + 4 + KV_PAGE_SIZE - 1) / KV_PAGE_SIZE);
}

/* Header checks that need no CRC: does this page plausibly start a record,
 * and how many pages does it claim. */
static bool hdr_sane(const rec_hdr *h, uint32_t page)
{
    if (h->magic != REC_MAGIC) return false;
    if (h->pages < 1 || page + h->pages > KV_PAGES_PER_SEC) return false;
    if (h->len > KV_MAX_VALUE || rec_pages(h->len) != h->pages) return false;
    if (h->ns_len < 1 || h->ns_len > KV_NAME_MAX || h->key_len > KV_NAME_MAX) return false;
    for (unsigned i = h->ns_len; i < 16; i++) if (h->ns[i]) return false;
    for (unsigned i = h->key_len; i < 16; i++) if (h->key[i]) return false;
    if (strnlen(h->ns, 16) != h->ns_len || strnlen(h->key, 16) != h->key_len) return false;
    switch (h->type) {
        case KV_T_U8:     return h->key_len > 0 && h->len == 1;
        case KV_T_BLOB:   return h->key_len > 0;
        case KV_T_DEL:    return h->key_len > 0 && h->len == 0;
        case KV_T_NS:
        case KV_T_DEL_NS: return h->key_len == 0 && h->len == 0;
        default:          return false;
    }
}

/* A record counts if its header is sane, its commit word is set and its CRC
 * matches. Anything else is a write that did not finish, or zeroed. */
static bool rec_valid(kv_store *st, uint32_t sec, uint32_t page, rec_hdr *h)
{
    if (rd(st, page_off(sec, page), h, sizeof *h) != KV_OK) return false;
    if (!hdr_sane(h, page)) return false;
    uint32_t commit;
    if (rd(st, page_off(sec, page) + h->pages * KV_PAGE_SIZE - 4, &commit, 4) != KV_OK) return false;
    if (commit != COMMIT_MAGIC) return false;
    uint32_t crc = kv_crc32(0, h, offsetof(rec_hdr, crc));
    uint8_t buf[KV_PAGE_SIZE];
    uint32_t off = page_off(sec, page) + KV_REC_HDR_SIZE;
    for (uint32_t done = 0; done < h->len;) {
        uint32_t n = h->len - done < sizeof buf ? h->len - done : (uint32_t)sizeof buf;
        if (rd(st, off + done, buf, n) != KV_OK) return false;
        crc = kv_crc32(crc, buf, n);
        done += n;
    }
    return crc == h->crc;
}

static kv_err build_index(kv_store *st)
{
    nidx = 0;
    for (uint32_t s = 0; s < st->nsec; s++) {
        if (st->state[s] != SEC_USED) continue;
        for (uint32_t p = 1; p < KV_PAGES_PER_SEC;) {
            rec_hdr h;
            if (rec_valid(st, s, p, &h)) {
                if (nidx >= IDX_MAX) return KV_INVALID;
                idx[nidx++] = (idx_ent){ (uint8_t)s, (uint8_t)p, h.pages, h.type, h.seq,
                                         name_hash(h.ns, h.key) };
                p += h.pages;
            } else {
                p++;
            }
        }
    }
    return KV_OK;
}

static kv_err ent_hdr(kv_store *st, const idx_ent *e, rec_hdr *h)
{
    return rd(st, page_off(e->sec, e->page), h, sizeof *h);
}

static bool ent_name_is(kv_store *st, const idx_ent *e, const char *ns, const char *key)
{
    if (e->hash != name_hash(ns, key)) return false;
    rec_hdr h;
    if (ent_hdr(st, e, &h) != KV_OK) return false;
    return strcmp(h.ns, ns) == 0 && strcmp(h.key, key) == 0;
}

/* Do two entries name the same thing in the same class: a key's values and
 * tombstones, one namespace's existence marker, or one namespace's erase? */
static bool same_class(kv_store *st, const idx_ent *a, const idx_ent *b)
{
    bool da = is_data_type(a->type), db = is_data_type(b->type);
    if (da != db) return false;
    if (!da && a->type != b->type) return false;
    if (a->hash != b->hash) return false;
    rec_hdr ha, hb;
    if (ent_hdr(st, a, &ha) != KV_OK || ent_hdr(st, b, &hb) != KV_OK) return false;
    return strcmp(ha.ns, hb.ns) == 0 && strcmp(ha.key, hb.key) == 0;
}

/* Highest DEL_NS sequence for a namespace, 0 if none. */
static uint32_t ns_erased_at(kv_store *st, const char *ns)
{
    uint32_t best = 0;
    for (uint32_t i = 0; i < nidx; i++) {
        if (idx[i].type == KV_T_DEL_NS && idx[i].seq > best && ent_name_is(st, &idx[i], ns, ""))
            best = idx[i].seq;
    }
    return best;
}

/* The winning data record for (ns, key), or -1. A DEL wins like any value. */
static int32_t latest_data(kv_store *st, const char *ns, const char *key)
{
    int32_t best = -1;
    for (uint32_t i = 0; i < nidx; i++) {
        if (!is_data_type(idx[i].type)) continue;
        if (best >= 0 && idx[i].seq <= idx[best].seq) continue;
        if (ent_name_is(st, &idx[i], ns, key)) best = (int32_t)i;
    }
    return best;
}

/* Is an entry the current, visible state of what it names? */
static bool ent_live(kv_store *st, uint32_t i)
{
    const idx_ent *e = &idx[i];
    if (e->type == KV_T_DEL || e->type == KV_T_DEL_NS) return false;
    for (uint32_t j = 0; j < nidx; j++) {
        if (j != i && idx[j].seq > e->seq && same_class(st, e, &idx[j])) return false;
    }
    if (e->type == KV_T_NS) return true;
    rec_hdr h;
    if (ent_hdr(st, e, &h) != KV_OK) return false;
    return ns_erased_at(st, h.ns) < e->seq;
}

/* --------------------------------------------------------------- writes */

static kv_err prog(kv_store *st, uint32_t off, const void *buf, uint32_t len)
{
    if (st->fl.program(st->fl.ctx, off, buf, len) != 0) return KV_IO;
    uint8_t chk[KV_PAGE_SIZE];
    for (uint32_t done = 0; done < len; done += KV_PAGE_SIZE) {
        if (rd(st, off + done, chk, KV_PAGE_SIZE) != KV_OK) return KV_IO;
        /* NOR programming can only clear bits: what reads back must be the
         * bits asked for, wherever the page was erased before. Checked as
         * "no bit set that we cleared" so a page programmed twice (record
         * body, then commit word) verifies too. */
        const uint8_t *want = (const uint8_t *)buf + done;
        for (uint32_t k = 0; k < KV_PAGE_SIZE; k++) {
            if ((chk[k] & (uint8_t)~want[k]) != 0) return KV_IO;
        }
    }
    return KV_OK;
}

static kv_err erase_sector(kv_store *st, uint32_t s)
{
    if (st->fl.erase(st->fl.ctx, sec_off(s)) != 0) return KV_IO;
    uint8_t chk[KV_PAGE_SIZE];
    for (uint32_t p = 0; p < KV_PAGES_PER_SEC; p++) {
        if (rd(st, page_off(s, p), chk, KV_PAGE_SIZE) != KV_OK || !all_ff(chk, KV_PAGE_SIZE))
            return KV_IO;
    }
    st->state[s] = SEC_FREE;
    return KV_OK;
}

static uint32_t count_free(kv_store *st)
{
    uint32_t n = 0;
    for (uint32_t s = 0; s < st->nsec; s++) n += st->state[s] == SEC_FREE;
    return n;
}

static kv_err open_new_head(kv_store *st)
{
    int32_t pick = -1;
    for (uint32_t s = 0; s < st->nsec; s++) {
        if (st->state[s] == SEC_FREE) { pick = (int32_t)s; break; }
    }
    if (pick < 0) return KV_NO_SPACE;

    uint8_t page[KV_PAGE_SIZE];
    if (rd(st, sec_off((uint32_t)pick), page, sizeof page) != KV_OK) return KV_IO;
    /* Free sectors were verified erased at mount or erased by us; check the
     * header page again anyway, it costs one page read. */
    if (!all_ff(page, sizeof page)) {
        kv_err e = erase_sector(st, (uint32_t)pick);
        if (e != KV_OK) return e;
    }
    memset(page, 0xFF, sizeof page);
    sec_hdr h = { SEC_MAGIC, SEC_VERSION, st->next_sector_seq, 0 };
    h.crc = kv_crc32(0, &h, offsetof(sec_hdr, crc));
    memcpy(page, &h, sizeof h);
    kv_err e = prog(st, sec_off((uint32_t)pick), page, sizeof page);
    if (e != KV_OK) return e;
    st->sector_seq[pick] = st->next_sector_seq++;
    st->state[pick] = SEC_USED;
    st->head = pick;
    st->head_page = 1;
    return KV_OK;
}

/* Program a record whose bytes come from get_page(page_index) into the head,
 * commit word last. */
typedef void (*page_src)(void *ctx, uint32_t i, uint8_t out[KV_PAGE_SIZE]);

static kv_err put_record(kv_store *st, uint32_t pages, page_src src, void *ctx)
{
    uint32_t s = (uint32_t)st->head, p0 = st->head_page;
    uint8_t page[KV_PAGE_SIZE];
    uint32_t commit = 0;
    for (uint32_t i = 0; i < pages; i++) {
        src(ctx, i, page);
        if (i == pages - 1) {
            memcpy(&commit, page + KV_PAGE_SIZE - 4, 4);
            memset(page + KV_PAGE_SIZE - 4, 0xFF, 4);
        }
        /* Advance before programming: a cut mid-record still consumes the
         * pages, and mount finds the append point past them anyway. */
        st->head_page = p0 + i + 1;
        kv_err e = prog(st, page_off(s, p0 + i), page, KV_PAGE_SIZE);
        if (e != KV_OK) return e;
    }
    memset(page, 0xFF, sizeof page);
    memcpy(page + KV_PAGE_SIZE - 4, &commit, 4);
    kv_err e = prog(st, page_off(s, p0 + pages - 1), page, KV_PAGE_SIZE);
    if (e != KV_OK) return e;
    rec_hdr h;
    return rec_valid(st, s, p0, &h) ? KV_OK : KV_IO;
}

typedef struct { kv_store *st; uint32_t sec, page; } copy_ctx;

static void copy_src(void *vctx, uint32_t i, uint8_t out[KV_PAGE_SIZE])
{
    copy_ctx *c = vctx;
    if (rd(c->st, page_off(c->sec, c->page + i), out, KV_PAGE_SIZE) != KV_OK)
        memset(out, 0, KV_PAGE_SIZE);   /* fails the verify; never a valid record */
}

typedef struct { const rec_hdr *h; const uint8_t *val; uint32_t pages; } new_ctx;

static void new_src(void *vctx, uint32_t i, uint8_t out[KV_PAGE_SIZE])
{
    new_ctx *c = vctx;
    memset(out, 0xFF, KV_PAGE_SIZE);
    /* The record as one byte stream: header, value, padding, commit word. */
    uint32_t base = i * KV_PAGE_SIZE;
    for (uint32_t k = 0; k < KV_PAGE_SIZE; k++) {
        uint32_t at = base + k;
        if (at < KV_REC_HDR_SIZE) out[k] = ((const uint8_t *)c->h)[at];
        else if (at < KV_REC_HDR_SIZE + c->h->len) out[k] = c->val[at - KV_REC_HDR_SIZE];
    }
    if (i == c->pages - 1) {
        uint32_t commit = COMMIT_MAGIC;
        memcpy(out + KV_PAGE_SIZE - 4, &commit, 4);
    }
}

/* Destroy a record in place: every byte to zero. */
static kv_err scrub(kv_store *st, const idx_ent *e)
{
    static const uint8_t zero[KV_PAGE_SIZE];
    for (uint32_t i = 0; i < e->pages; i++) {
        kv_err err = prog(st, page_off(e->sec, e->page + i), zero, KV_PAGE_SIZE);
        if (err != KV_OK) return err;
    }
    st->stats.scrubbed++;
    return KV_OK;
}

/* Zero everything a newer record outvotes. With `only` set, just what that
 * record outvotes; otherwise the whole store (mount). Equal sequence numbers
 * are a compaction copy and its original, identical, and both are kept. */
static kv_err scrub_superseded(kv_store *st, int32_t only)
{
    kv_err err = build_index(st);
    if (err != KV_OK) return err;
    for (uint32_t i = 0; i < nidx; i++) {
        const idx_ent *e = &idx[i];
        bool dead = false;
        for (uint32_t j = 0; j < nidx && !dead; j++) {
            if (only >= 0 && j != (uint32_t)only) continue;
            const idx_ent *n = &idx[j];
            if (n->seq <= e->seq) continue;
            if (same_class(st, e, n)) { dead = true; break; }
            if (n->type == KV_T_DEL_NS && is_data_type(e->type)) {
                rec_hdr he, hn;
                if (ent_hdr(st, e, &he) == KV_OK && ent_hdr(st, n, &hn) == KV_OK &&
                    strcmp(he.ns, hn.ns) == 0) dead = true;
            }
        }
        if (dead) {
            err = scrub(st, e);
            if (err != KV_OK) return err;
        }
    }
    return KV_OK;
}

/* Copy the live records of sector s that have no copy elsewhere, then erase
 * it. Called with at least one free sector, so the copies always fit. */
static kv_err compact(kv_store *st, uint32_t s)
{
    kv_err err = build_index(st);
    if (err != KV_OK) return err;
    for (uint32_t i = 0; i < nidx; i++) {
        if (idx[i].sec != s || !ent_live(st, i)) continue;
        bool copied = false;
        for (uint32_t j = 0; j < nidx && !copied; j++) {
            copied = idx[j].sec != s && idx[j].seq == idx[i].seq && same_class(st, &idx[i], &idx[j]);
        }
        if (copied) continue;
        if (st->head < 0 || st->head == (int32_t)s ||
            st->head_page + idx[i].pages > KV_PAGES_PER_SEC) {
            err = open_new_head(st);
            if (err != KV_OK) return err;
        }
        copy_ctx c = { st, s, idx[i].page };
        err = put_record(st, idx[i].pages, copy_src, &c);
        if (err != KV_OK) return err;
    }
    err = erase_sector(st, s);
    if (err == KV_OK) st->stats.compactions++;
    return err;
}

static int32_t oldest_used(kv_store *st)
{
    int32_t best = -1;
    for (uint32_t s = 0; s < st->nsec; s++) {
        if (st->state[s] != SEC_USED || (int32_t)s == st->head) continue;
        if (best < 0 || st->sector_seq[s] < st->sector_seq[best]) best = (int32_t)s;
    }
    return best;
}

/* Make room for `pages` contiguous pages in the head. */
static kv_err alloc(kv_store *st, uint32_t pages)
{
    for (uint32_t iter = 0; iter < 3 * st->nsec + 3; iter++) {
        if (st->head >= 0 && st->head_page + pages <= KV_PAGES_PER_SEC) return KV_OK;
        if (count_free(st) > GC_RESERVE) {
            kv_err e = open_new_head(st);
            if (e != KV_OK) return e;
            continue;
        }
        int32_t s = oldest_used(st);
        if (s < 0) return KV_NO_SPACE;
        kv_err e = compact(st, (uint32_t)s);
        if (e != KV_OK) return e;
    }
    return KV_NO_SPACE;
}

static kv_err write_rec(kv_store *st, uint8_t type, const char *ns, const char *key,
                        const void *val, size_t len)
{
    rec_hdr h;
    memset(&h, 0, sizeof h);
    h.magic = REC_MAGIC;
    h.type = type;
    h.ns_len = (uint8_t)strlen(ns);
    h.key_len = (uint8_t)strlen(key);
    h.len = (uint16_t)len;
    h.rsv = 0xFFFF;
    h.pages = (uint8_t)rec_pages(len);
    memcpy(h.ns, ns, h.ns_len);
    memcpy(h.key, key, h.key_len);

    kv_err err = alloc(st, h.pages);
    if (err != KV_OK) return err;

    /* Sequence assigned after compaction: copies keep theirs, and this
     * record must outrank every one of them. */
    h.seq = st->next_seq++;
    h.crc = kv_crc32(0, &h, offsetof(rec_hdr, crc));
    h.crc = kv_crc32(h.crc, val, len);

    uint32_t sec = (uint32_t)st->head, page = st->head_page;
    new_ctx c = { &h, val, h.pages };
    err = put_record(st, h.pages, new_src, &c);
    if (err != KV_OK) return err;

    /* Committed. Now destroy what it replaces. */
    err = build_index(st);
    if (err != KV_OK) return err;
    for (uint32_t i = 0; i < nidx; i++) {
        if (idx[i].sec == sec && idx[i].page == page) return scrub_superseded(st, (int32_t)i);
    }
    return KV_IO;
}

/* ------------------------------------------------------------------ API */

static uint32_t append_point(kv_store *st, uint32_t s)
{
    uint32_t append = 1;
    uint8_t page[KV_PAGE_SIZE];
    for (uint32_t p = 1; p < KV_PAGES_PER_SEC; p++) {
        if (rd(st, page_off(s, p), page, sizeof page) != KV_OK) return KV_PAGES_PER_SEC;
        if (!all_ff(page, sizeof page) && p + 1 > append) append = p + 1;
        rec_hdr h;
        memcpy(&h, page, sizeof h);
        if (hdr_sane(&h, p) && p + h.pages > append) append = p + h.pages;
    }
    return append;
}

kv_err kv_mount(kv_store *st, const kv_flash *fl)
{
    if (!st || !fl || !fl->read || !fl->program || !fl->erase) return KV_INVALID;
    if (fl->size % KV_SECTOR_SIZE) return KV_INVALID;
    uint32_t nsec = fl->size / KV_SECTOR_SIZE;
    if (nsec < GC_RESERVE + 2 || nsec > KV_MAX_SECTORS) return KV_INVALID;

    memset(st, 0, sizeof *st);
    st->fl = *fl;
    st->nsec = nsec;
    st->head = -1;

    uint32_t max_sseq = 0;
    uint8_t page[KV_PAGE_SIZE];
    for (uint32_t s = 0; s < nsec; s++) {
        if (rd(st, sec_off(s), page, sizeof page) != KV_OK) return KV_IO;
        sec_hdr h;
        memcpy(&h, page, sizeof h);
        if (h.magic == SEC_MAGIC && h.version == SEC_VERSION &&
            h.crc == kv_crc32(0, &h, offsetof(sec_hdr, crc))) {
            st->state[s] = SEC_USED;
            st->sector_seq[s] = h.sector_seq;
            if (h.sector_seq > max_sseq) max_sseq = h.sector_seq;
            if (st->head < 0 || h.sector_seq > st->sector_seq[st->head]) st->head = (int32_t)s;
            continue;
        }
        /* Not a used sector. Erased all through, or something a cut left:
         * a header program that did not finish (nothing was written after
         * it) or an erase that did not (its live records were copied out
         * first). Either way it holds nothing to keep. */
        bool erased = all_ff(page, sizeof page);
        for (uint32_t p = 1; p < KV_PAGES_PER_SEC && erased; p++) {
            if (rd(st, page_off(s, p), page, sizeof page) != KV_OK) return KV_IO;
            erased = all_ff(page, sizeof page);
        }
        st->state[s] = SEC_FREE;
        if (!erased) {
            kv_err e = erase_sector(st, s);
            if (e != KV_OK) return e;
            st->stats.damaged_erased++;
        }
    }
    st->next_sector_seq = max_sseq + 1;
    st->head_page = st->head >= 0 ? append_point(st, (uint32_t)st->head) : KV_PAGES_PER_SEC;

    kv_err e = build_index(st);
    if (e != KV_OK) return e;
    uint32_t max_seq = 0;
    for (uint32_t i = 0; i < nidx; i++) if (idx[i].seq > max_seq) max_seq = idx[i].seq;
    st->next_seq = max_seq + 1;

    e = scrub_superseded(st, -1);
    if (e != KV_OK) return e;

    /* Zero what a cut left behind in used sectors: the pages of a record
     * that never committed (a new PIN verifier, say) or of one a torn erase
     * damaged. Nothing reads them, but they are bytes of secrets all the
     * same, and the point of zeroing is that the chip holds only what the
     * store would return. */
    e = build_index(st);
    if (e != KV_OK) return e;
    for (uint32_t s = 0; s < nsec; s++) {
        if (st->state[s] != SEC_USED) continue;
        uint16_t covered = 1;   /* bit p: page p belongs to a valid record (page 0: header) */
        for (uint32_t i = 0; i < nidx; i++) {
            if (idx[i].sec != s) continue;
            for (uint32_t p = idx[i].page; p < (uint32_t)idx[i].page + idx[i].pages; p++)
                covered |= (uint16_t)(1u << p);
        }
        for (uint32_t p = 1; p < KV_PAGES_PER_SEC; p++) {
            if (covered & (1u << p)) continue;
            if (rd(st, page_off(s, p), page, sizeof page) != KV_OK) return KV_IO;
            bool zero = true;
            for (uint32_t k = 0; k < sizeof page && zero; k++) zero = page[k] == 0;
            if (all_ff(page, sizeof page) || zero) continue;
            static const uint8_t zeros[KV_PAGE_SIZE];
            e = prog(st, page_off(s, p), zeros, KV_PAGE_SIZE);
            if (e != KV_OK) return e;
            st->stats.scrubbed++;
        }
    }

    /* Finish any compaction a cut interrupted, and reclaim sectors that hold
     * nothing live: a sector none of whose live records lacks a copy
     * elsewhere is erased now, not when space runs out. */
    for (uint32_t s = 0; s < nsec; s++) {
        if (st->state[s] != SEC_USED || (int32_t)s == st->head) continue;
        e = build_index(st);
        if (e != KV_OK) return e;
        bool needed = false;
        for (uint32_t i = 0; i < nidx && !needed; i++) {
            if (idx[i].sec != s || !ent_live(st, i)) continue;
            needed = true;
            for (uint32_t j = 0; j < nidx; j++) {
                if (idx[j].sec != s && idx[j].seq == idx[i].seq && same_class(st, &idx[i], &idx[j])) {
                    needed = false;
                    break;
                }
            }
        }
        if (!needed) {
            e = erase_sector(st, s);
            if (e != KV_OK) return e;
        }
    }

    st->mounted = true;
    return KV_OK;
}

void kv_unmount(kv_store *st)
{
    if (st) st->mounted = false;
}

kv_err kv_format(kv_store *st)
{
    if (!st || !st->fl.erase) return KV_INVALID;
    st->mounted = false;
    for (uint32_t s = 0; s < st->nsec; s++) {
        kv_err e = erase_sector(st, s);
        if (e != KV_OK) return e;
    }
    kv_flash fl = st->fl;
    kv_stats_t keep = st->stats;
    kv_err e = kv_mount(st, &fl);
    st->stats.compactions = keep.compactions;
    st->stats.scrubbed = keep.scrubbed;
    return e;
}

kv_err kv_get(kv_store *st, const char *ns, const char *key, uint8_t *type_out,
              void *buf, size_t *len)
{
    if (!st || !st->mounted) return KV_NOT_MOUNTED;
    if (!name_ok(ns, false) || !name_ok(key, false) || !len) return KV_BAD_NAME;
    kv_err e = build_index(st);
    if (e != KV_OK) return e;
    int32_t i = latest_data(st, ns, key);
    if (i < 0 || idx[i].type == KV_T_DEL || ns_erased_at(st, ns) > idx[i].seq) return KV_NOT_FOUND;
    rec_hdr h;
    if (ent_hdr(st, &idx[i], &h) != KV_OK) return KV_IO;
    if (type_out) *type_out = h.type;
    if (!buf) { *len = h.len; return KV_OK; }
    if (*len < h.len) { *len = h.len; return KV_TOO_LONG; }
    if (rd(st, page_off(idx[i].sec, idx[i].page) + KV_REC_HDR_SIZE, buf, h.len) != KV_OK) return KV_IO;
    *len = h.len;
    return KV_OK;
}

kv_err kv_set(kv_store *st, const char *ns, const char *key, uint8_t type,
              const void *val, size_t len)
{
    if (!st || !st->mounted) return KV_NOT_MOUNTED;
    if (!name_ok(ns, false) || !name_ok(key, false)) return KV_BAD_NAME;
    if (type != KV_T_U8 && type != KV_T_BLOB) return KV_INVALID;
    if (type == KV_T_U8 && len != 1) return KV_INVALID;
    if (len > KV_MAX_VALUE) return KV_TOO_LONG;
    if (len && !val) return KV_INVALID;

    /* Same type and bytes already stored: nothing to write, as ESP-IDF does.
     * Spares the flash a PIN counter rewritten with the value it has. */
    kv_err e = build_index(st);
    if (e != KV_OK) return e;
    int32_t i = latest_data(st, ns, key);
    if (i >= 0 && idx[i].type == type && ns_erased_at(st, ns) < idx[i].seq) {
        rec_hdr h;
        if (ent_hdr(st, &idx[i], &h) != KV_OK) return KV_IO;
        if (h.len == len) {
            uint8_t buf[KV_PAGE_SIZE];
            uint32_t off = page_off(idx[i].sec, idx[i].page) + KV_REC_HDR_SIZE;
            bool same = true;
            for (uint32_t done = 0; done < len && same;) {
                uint32_t n = (uint32_t)(len - done < sizeof buf ? len - done : sizeof buf);
                if (rd(st, off + done, buf, n) != KV_OK) return KV_IO;
                same = memcmp(buf, (const uint8_t *)val + done, n) == 0;
                done += n;
            }
            memset(buf, 0, sizeof buf);
            if (same) return KV_OK;
        }
    }
    return write_rec(st, type, ns, key, val, len);
}

kv_err kv_erase_key(kv_store *st, const char *ns, const char *key)
{
    if (!st || !st->mounted) return KV_NOT_MOUNTED;
    if (!name_ok(ns, false) || !name_ok(key, false)) return KV_BAD_NAME;
    kv_err e = build_index(st);
    if (e != KV_OK) return e;
    int32_t i = latest_data(st, ns, key);
    if (i < 0 || idx[i].type == KV_T_DEL || ns_erased_at(st, ns) > idx[i].seq) return KV_NOT_FOUND;
    return write_rec(st, KV_T_DEL, ns, key, NULL, 0);
}

kv_err kv_erase_ns(kv_store *st, const char *ns)
{
    if (!st || !st->mounted) return KV_NOT_MOUNTED;
    if (!name_ok(ns, false)) return KV_BAD_NAME;
    return write_rec(st, KV_T_DEL_NS, ns, "", NULL, 0);
}

bool kv_ns_exists(kv_store *st, const char *ns)
{
    if (!st || !st->mounted || !name_ok(ns, false)) return false;
    if (build_index(st) != KV_OK) return false;
    for (uint32_t i = 0; i < nidx; i++) {
        if (idx[i].type == KV_T_NS && ent_name_is(st, &idx[i], ns, "")) return true;
    }
    return false;
}

kv_err kv_ns_create(kv_store *st, const char *ns)
{
    if (!st || !st->mounted) return KV_NOT_MOUNTED;
    if (!name_ok(ns, false)) return KV_BAD_NAME;
    if (kv_ns_exists(st, ns)) return KV_OK;
    return write_rec(st, KV_T_NS, ns, "", NULL, 0);
}

void kv_get_stats(kv_store *st, kv_stats_t *out)
{
    memset(out, 0, sizeof *out);
    if (!st) return;
    *out = st->stats;
    out->sectors = st->nsec;
    for (uint32_t s = 0; s < st->nsec; s++) {
        out->used += st->state[s] == SEC_USED;
        out->free += st->state[s] == SEC_FREE;
    }
    out->next_seq = st->next_seq;
    if (st->mounted && build_index(st) == KV_OK) {
        for (uint32_t i = 0; i < nidx; i++) {
            if (!ent_live(st, i)) continue;
            out->records++;
            out->live_bytes += idx[i].pages * KV_PAGE_SIZE;
        }
    }
}
