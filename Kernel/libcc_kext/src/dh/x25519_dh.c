/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * `ccdh` over Curve25519: the group table says 32 bytes for both keys, and the
 * exchange itself is `ccx25519()`. The one piece of policy here is the
 * small-order check: X25519 cannot fail, but a peer that sends a low-order
 * point makes every shared secret the same, so the all-zero result is refused
 * rather than returned.
 */

#include <corecrypto/cccurve25519.h>
#include <corecrypto/ccdh.h>
#include <corecrypto/ccmem.h>

struct ccdh_gp {
    size_t public_key_nbytes;
    size_t shared_secret_nbytes;
};

static const struct ccdh_gp curve25519_gp = {
    .public_key_nbytes = CCX25519_KEY_SIZE,
    .shared_secret_nbytes = CCX25519_KEY_SIZE,
};

const struct ccdh_gp *ccdh_gp_curve25519(void)
{
    return &curve25519_gp;
}

size_t ccdh_gp_public_key_nbytes(const struct ccdh_gp *gp)
{
    return gp->public_key_nbytes;
}

size_t ccdh_gp_shared_secret_nbytes(const struct ccdh_gp *gp)
{
    return gp->shared_secret_nbytes;
}

int ccdh_compute_shared_secret(const struct ccdh_gp *gp, size_t private_key_nbytes,
                               const void *private_key, size_t public_key_nbytes,
                               const void *public_key, size_t *shared_secret_nbytes,
                               void *shared_secret)
{
    uint8_t secret[CCX25519_KEY_SIZE];
    int rc;

    if (gp == NULL || private_key == NULL || public_key == NULL || shared_secret_nbytes == NULL ||
        shared_secret == NULL) {
        return -1;
    }
    if (private_key_nbytes != gp->public_key_nbytes || public_key_nbytes != gp->public_key_nbytes ||
        *shared_secret_nbytes < gp->shared_secret_nbytes) {
        return -1;
    }
    rc = ccx25519(secret, (const uint8_t *)private_key, (const uint8_t *)public_key);
    if (rc != 0 || ccx25519_verify_zero(secret)) {
        cc_clear(sizeof(secret), secret);
        return -1;
    }
    memcpy(shared_secret, secret, gp->shared_secret_nbytes);
    *shared_secret_nbytes = gp->shared_secret_nbytes;
    cc_clear(sizeof(secret), secret);
    return 0;
}
