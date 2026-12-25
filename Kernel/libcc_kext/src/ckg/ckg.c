/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Collaborative key generation over P-256 (see cccKg.h for the protocol).
 *
 * The commitment is a SHA-256 over a domain string, the contributor's scalar
 * and its nonce; the shared secret is HKDF-SHA256 over the X coordinate of the
 * resulting point, so neither side has to transmit a point-derived secret.
 */

#include <corecrypto/cc.h>
#include <corecrypto/ccckg.h>
#include <corecrypto/ccdigest.h>
#include <corecrypto/cchkdf.h>
#include <corecrypto/ccmem.h>
#include <corecrypto/ccsha2.h>

#define CKG_COMMIT_DOMAIN "GRAPHYX CKG v1 commitment"
#define CKG_SECRET_INFO "GRAPHYX CKG v1 shared secret"

static int ckg_is_zero(const unsigned char s[CCCKG_SCALAR_NBYTES])
{
    unsigned char acc = 0;

    for (size_t i = 0; i < CCCKG_SCALAR_NBYTES; i++) {
        acc |= s[i];
    }
    return acc == 0 ? 1 : 0;
}

static void ckg_commitment(const unsigned char d_c[CCCKG_SCALAR_NBYTES],
                           const unsigned char rho[CCCKG_SCALAR_NBYTES],
                           unsigned char out[CCCKG_COMMIT_NBYTES])
{
    unsigned char buf[sizeof(CKG_COMMIT_DOMAIN) - 1 + CCCKG_OPENING_NBYTES];
    size_t n = sizeof(CKG_COMMIT_DOMAIN) - 1;

    memcpy(buf, CKG_COMMIT_DOMAIN, n);
    memcpy(buf + n, d_c, CCCKG_SCALAR_NBYTES);
    memcpy(buf + n + CCCKG_SCALAR_NBYTES, rho, CCCKG_SCALAR_NBYTES);
    ccdigest(ccsha256_di(), n + CCCKG_OPENING_NBYTES, buf, out);
    cc_clear(sizeof(buf), buf);
}

static void ckg_secret(const unsigned char pub[CCCKG_POINT_NBYTES],
                       unsigned char sk[CCCKG_SECRET_NBYTES])
{
    (void)cchkdf(ccsha256_di(), CCCKG_SCALAR_NBYTES, pub + 1, 0, NULL, sizeof(CKG_SECRET_INFO) - 1,
                 CKG_SECRET_INFO, CCCKG_SECRET_NBYTES, sk);
}

int ccckg_contributor_commit(ccckg_contributor *c, const unsigned char d_c[CCCKG_SCALAR_NBYTES],
                             const unsigned char rho[CCCKG_SCALAR_NBYTES],
                             unsigned char commitment[CCCKG_COMMIT_NBYTES])
{
    unsigned char reduced[CCCKG_SCALAR_NBYTES];

    if (ckg_is_zero(d_c) != 0 || ckg_is_zero(rho) != 0) {
        return -1;
    }
    ccp256_scalar_reduce(reduced, d_c);
    if (ckg_is_zero(reduced) != 0) {
        cc_clear(sizeof(reduced), reduced);
        return -1;
    }
    memcpy(c->d_c, d_c, CCCKG_SCALAR_NBYTES);
    memcpy(c->rho, rho, CCCKG_SCALAR_NBYTES);
    ckg_commitment(c->d_c, c->rho, commitment);
    cc_clear(sizeof(reduced), reduced);
    return 0;
}

int ccckg_owner_share(ccckg_owner *o, const unsigned char commitment[CCCKG_COMMIT_NBYTES],
                      const unsigned char d_o[CCCKG_SCALAR_NBYTES],
                      unsigned char share_o[CCCKG_POINT_NBYTES])
{
    if (ckg_is_zero(d_o) != 0) {
        return -1;
    }
    memcpy(o->commitment, commitment, CCCKG_COMMIT_NBYTES);
    memcpy(o->d_o, d_o, CCCKG_SCALAR_NBYTES);
    if (ccp256_point_mul_base(o->share_o, o->d_o) != 0) {
        cc_clear(sizeof(*o), o);
        return -1;
    }
    memcpy(share_o, o->share_o, CCCKG_POINT_NBYTES);
    return 0;
}

int ccckg_contributor_finish(const ccckg_contributor *c,
                             const unsigned char share_o[CCCKG_POINT_NBYTES],
                             unsigned char pub[CCCKG_POINT_NBYTES],
                             unsigned char sk[CCCKG_SECRET_NBYTES],
                             unsigned char opening[CCCKG_OPENING_NBYTES])
{
    unsigned char dcg[CCCKG_POINT_NBYTES];
    int rc = -1;

    if (ccp256_point_valid(share_o) != 0) {
        return -1;
    }
    if (ccp256_point_mul_base(dcg, c->d_c) != 0 || ccp256_point_add(pub, dcg, share_o) != 0) {
        goto out;
    }
    ckg_secret(pub, sk);
    memcpy(opening, c->d_c, CCCKG_SCALAR_NBYTES);
    memcpy(opening + CCCKG_SCALAR_NBYTES, c->rho, CCCKG_SCALAR_NBYTES);
    rc = 0;

out:
    cc_clear(sizeof(dcg), dcg);
    return rc;
}

int ccckg_owner_finish(ccckg_owner *o, const unsigned char opening[CCCKG_OPENING_NBYTES],
                       unsigned char pub[CCCKG_POINT_NBYTES], unsigned char sk[CCCKG_SECRET_NBYTES])
{
    const unsigned char *d_c = opening;
    const unsigned char *rho = opening + CCCKG_SCALAR_NBYTES;
    unsigned char check[CCCKG_COMMIT_NBYTES];
    unsigned char diff = 0;

    ckg_commitment(d_c, rho, check);
    for (size_t i = 0; i < CCCKG_COMMIT_NBYTES; i++) {
        diff |= (unsigned char)(check[i] ^ o->commitment[i]);
    }
    cc_clear(sizeof(check), check);
    if (diff != 0) {
        return -1;
    }

    /* d = d_c + d_o mod n; a zero result would be a key nobody can use. */
    if (ccp256_scalar_add(o->d, d_c, o->d_o) != 0) {
        return -1;
    }
    if (ccp256_point_mul_base(pub, o->d) != 0) {
        cc_clear(sizeof(o->d), o->d);
        return -1;
    }
    ckg_secret(pub, sk);
    return 0;
}

void ccckg_owner_private_key(const ccckg_owner *o, unsigned char d[CCCKG_SCALAR_NBYTES])
{
    memcpy(d, o->d, CCCKG_SCALAR_NBYTES);
}
