/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* The X25519 key exchange with the checks of RFC 7748 section 6.1. */

#include <corecrypto/cc.h>
#include <corecrypto/cccurve25519.h>
#include <corecrypto/ccmem.h>

int ccx25519_shared_secret(size_t private_key_nbytes, const uint8_t *private_key,
                           size_t public_key_nbytes, const uint8_t *public_key,
                           size_t *shared_secret_nbytes, uint8_t *shared_secret)
{
    uint8_t secret[CCX25519_KEY_SIZE];
    int rc;

    if (private_key == NULL || public_key == NULL || shared_secret_nbytes == NULL ||
        shared_secret == NULL || private_key_nbytes != CCX25519_KEY_SIZE ||
        public_key_nbytes != CCX25519_KEY_SIZE || *shared_secret_nbytes < CCX25519_KEY_SIZE) {
        return -1;
    }
    rc = ccx25519(secret, private_key, public_key);
    if (rc != 0 || ccx25519_verify_zero(secret)) {
        cc_clear(sizeof(secret), secret);
        return -1;
    }
    memcpy(shared_secret, secret, sizeof(secret));
    *shared_secret_nbytes = sizeof(secret);
    cc_clear(sizeof(secret), secret);
    return 0;
}
