/**
 * RP2350: the Rust signer backend is not built for this port.
 *
 * zcash-sign.c and zcash-account.c name it, and run only the C backend on a
 * device build (ZSIGN_BACKEND_C is the default there; the S3 measured the Rust
 * one at 97 s per account against 0.75 s for C). These definitions satisfy
 * the link and refuse, so selecting the Rust or BOTH backend fails closed
 * with ZS_E_INTERNAL instead of signing with half a cross-check.
 */
#include "zsign_rust.h"

int32_t zs_account_derive(const uint8_t seed[64], uint32_t account, uint8_t net,
                          const uint8_t *t_account, const uint8_t *t_receiver, zs_account *out)
{
    (void)seed; (void)account; (void)net; (void)t_account; (void)t_receiver; (void)out;
    return ZS_E_INTERNAL;
}

zs_ctx *zs_pczt_new(const uint8_t *bytes, size_t len, int32_t *err)
{
    (void)bytes; (void)len;
    if (err) *err = ZS_E_INTERNAL;
    return NULL;
}

void zs_pczt_free(zs_ctx *ctx) { (void)ctx; }

int32_t zs_pczt_check(zs_ctx *ctx, const uint8_t seed[64], uint32_t account, uint8_t net,
                      zs_summary *out)
{
    (void)ctx; (void)seed; (void)account; (void)net; (void)out;
    return ZS_E_INTERNAL;
}

int32_t zs_pczt_sign(zs_ctx *ctx, const uint8_t seed[64], uint32_t account, uint8_t net,
                     zs_sig *sigs, uint32_t max, uint32_t *n_out)
{
    (void)ctx; (void)seed; (void)account; (void)net; (void)sigs; (void)max;
    if (n_out) *n_out = 0;
    return ZS_E_INTERNAL;
}

int32_t zs_pczt_verify_sig(const zs_ctx *ctx, const zs_sig *sig)
{
    (void)ctx; (void)sig;
    return ZS_E_INTERNAL;
}
