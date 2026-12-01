/**
 * The .zsig answer (docs/zcash/FORMATS.md), shared by the SD card flow and
 * the QR one. Apart from sd-sign.c because it needs no card: a board without
 * an SD slot (the RP2350) still answers a scanned PCZT with it.
 */
#include <string.h>

#include "sd-sign.h"
#include "zcash-sign.h"

size_t sdsign_zsig_encode(const uint8_t sha256[32], const zs_sig *sigs, uint32_t n,
                          uint8_t *out, size_t cap)
{
    /* Version 1 unless an entry is transparent: a shielded-only file stays
     * byte for byte what version 1 readers expect. */
    uint8_t version = 1;
    for (uint32_t i = 0; i < n; i++)
        if (sigs[i].pool == ZS_POOL_TRANSPARENT) version = 2;
    if (n > 0xFFFF || cap < 39) return 0;
    memcpy(out, "ZSIG", 4);
    out[4] = version;
    memcpy(out + 5, sha256, 32);
    out[37] = (uint8_t)n;
    out[38] = (uint8_t)(n >> 8);
    size_t at = 39;
    for (uint32_t i = 0; i < n; i++) {
        uint8_t der[ZCASH_TSIG_MAX];
        size_t dl = 0, need = 69;
        if (sigs[i].pool == ZS_POOL_TRANSPARENT) {
            dl = zcash_tsig_encode(&sigs[i], der);
            need = 1 + 4 + 1 + dl + 33;
        }
        if (cap - at < need) return 0;
        uint8_t *e = out + at;
        e[0] = sigs[i].pool;
        e[1] = (uint8_t)sigs[i].index;
        e[2] = (uint8_t)(sigs[i].index >> 8);
        e[3] = (uint8_t)(sigs[i].index >> 16);
        e[4] = (uint8_t)(sigs[i].index >> 24);
        if (sigs[i].pool == ZS_POOL_TRANSPARENT) {
            e[5] = (uint8_t)dl;
            memcpy(e + 6, der, dl);
            memcpy(e + 6 + dl, sigs[i].pubkey, 33);
        } else {
            memcpy(e + 5, sigs[i].sig, 64);
        }
        at += need;
    }
    return at;
}
