/**
 * LeekWallet RP2350: a power-cut-safe key/value store over raw NOR flash.
 *
 * This is what nvs_* (compat/src/nvs_compat.c) runs on. It knows nothing of
 * the RP2350: the flash is three callbacks, so the host suite
 * (host-test/test_kvstore.c) drives the same code over a fake flash that can
 * lose power in the middle of any program or erase.
 *
 * What the vault needs from it (components/leek-wallet, docs/VAULT.md, and the
 * comments at every NVS call site there) is exactly ESP-IDF's NVS contract:
 *
 *   - each set or erase is durable when it returns, and atomic: after a power
 *     cut at any instant the key holds its old value or its new one, never a
 *     mix and never nothing;
 *   - writes become durable in the order they were made (the vault's "flip
 *     the version marker last" depends on it);
 *   - nvs_commit() groups nothing.
 *
 * Layout. The region is N 4 KB sectors of 16 256-byte pages. Page 0 of a used
 * sector is its header (magic, version, a sector sequence number, CRC). Every
 * record starts on a page boundary and spans 1..15 whole pages of one sector:
 * a 52-byte header (magic, a store-wide sequence number, type, the namespace
 * and key, the value length, a CRC over header and value), the value, and a
 * commit word in the last 4 bytes of its last page. A record is written in two
 * programs: everything with the commit word left erased, then the commit word.
 * A record counts only if its magic, CRC and commit word are all right, so a
 * write cut short leaves a record that does not count, and the previous one
 * still does. Of several records for one key, the highest sequence number wins.
 *
 * Old versions are destroyed, not just outvoted. After a write commits, every
 * older record for that key is programmed to all zeros in place (NOR flash can
 * always clear bits), and an erased key's tombstone does the same to the
 * value. So a superseded PIN verifier or an erased seed is gone from the chip,
 * not merely unreferenced, and no torn sector erase can bring it back: an erase
 * sets bits, and a zeroed record would need every one of its original bits back
 * to count again. Mount redoes the zeroing a power cut interrupted.
 *
 * Space comes back by compaction: the oldest sector's live records are copied
 * verbatim (same sequence number) into the newest, then it is erased. A copy
 * and its original are identical, so a cut between the two is harmless, and a
 * sector whose erase was cut short either still has its header (and is
 * compacted again) or does not (and is erased at mount). One sector is always
 * kept free so compaction has somewhere to copy to.
 */

#ifndef LEEK_KVSTORE_H
#define LEEK_KVSTORE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define KV_SECTOR_SIZE   4096u
#define KV_PAGE_SIZE     256u
#define KV_PAGES_PER_SEC (KV_SECTOR_SIZE / KV_PAGE_SIZE)
#define KV_MAX_SECTORS   16u   /* 64 KB; the index is 12 B x 15 pages per sector of RAM */
#define KV_NAME_MAX      15u      /* ESP-IDF's NVS_KEY_NAME_MAX_SIZE - 1 */
#define KV_REC_HDR_SIZE  52u
/* A record fits one sector's 15 data pages, header and commit word included.
 * The vault's largest value is a few hundred bytes; 2 KB leaves room to grow
 * without letting one record take most of a sector. */
#define KV_MAX_VALUE     2048u

typedef enum {
    KV_OK = 0,
    KV_NOT_FOUND,
    KV_NO_SPACE,
    KV_TOO_LONG,      /* value larger than KV_MAX_VALUE */
    KV_BAD_NAME,      /* empty, too long, or not NUL-terminated within limits */
    KV_IO,            /* the flash refused an operation or read back wrong */
    KV_NOT_MOUNTED,
    KV_INVALID,       /* bad arguments or region geometry */
} kv_err;

typedef enum {
    KV_T_U8      = 0x01,
    KV_T_BLOB    = 0x02,
    KV_T_NS      = 0x10,   /* namespace exists (nvs_open READWRITE made it) */
    KV_T_DEL     = 0x20,   /* key tombstone */
    KV_T_DEL_NS  = 0x21,   /* every key of a namespace, older than this, is gone */
} kv_type;

/* The flash, as offsets from the start of the region. program() is called
 * with page-aligned offsets and whole pages; erase() with one sector's offset.
 * Both return 0 on success. read() never fails on real hardware, but the host
 * fake uses its return to say the power is gone. */
typedef struct {
    void *ctx;
    uint32_t size;    /* bytes; a multiple of KV_SECTOR_SIZE, 3..KV_MAX_SECTORS sectors */
    int (*read)(void *ctx, uint32_t off, void *buf, uint32_t len);
    int (*program)(void *ctx, uint32_t off, const void *buf, uint32_t len);
    int (*erase)(void *ctx, uint32_t off);
} kv_flash;

typedef struct {
    uint32_t sectors, used, free, damaged_erased;
    uint32_t records, live_bytes;
    uint32_t next_seq;
    uint32_t compactions, scrubbed;
} kv_stats_t;

typedef struct {
    kv_flash fl;
    bool     mounted;
    uint32_t nsec;
    int32_t  head;                    /* sector being appended to, -1 = none */
    uint32_t head_page;               /* next free page in head */
    uint32_t next_seq, next_sector_seq;
    uint32_t sector_seq[KV_MAX_SECTORS];
    uint8_t  state[KV_MAX_SECTORS];   /* internal */
    kv_stats_t stats;
} kv_store;

/* Mount: classify sectors, erase any that hold nothing (a torn sector header
 * or a torn erase), find the head, and finish any zeroing a cut interrupted.
 * Never erases a sector with a valid header: those may hold the vault. */
kv_err kv_mount(kv_store *st, const kv_flash *fl);
void   kv_unmount(kv_store *st);

/* Erase the whole region. The store is left mounted and empty. */
kv_err kv_format(kv_store *st);

/* type_out may be NULL. With buf == NULL, *len is set to the stored length.
 * With a buffer shorter than the value, *len is set to the stored length and
 * KV_TOO_LONG is returned without copying. */
kv_err kv_get(kv_store *st, const char *ns, const char *key, uint8_t *type_out,
              void *buf, size_t *len);
kv_err kv_set(kv_store *st, const char *ns, const char *key, uint8_t type,
              const void *val, size_t len);
kv_err kv_erase_key(kv_store *st, const char *ns, const char *key);
kv_err kv_erase_ns(kv_store *st, const char *ns);
bool   kv_ns_exists(kv_store *st, const char *ns);
kv_err kv_ns_create(kv_store *st, const char *ns);

void   kv_get_stats(kv_store *st, kv_stats_t *out);

/* CRC-32 (IEEE 802.3, reflected), exposed for the tests. */
uint32_t kv_crc32(uint32_t crc, const void *data, size_t len);

#endif /* LEEK_KVSTORE_H */
