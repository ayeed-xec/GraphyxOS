/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * SPAKE2+ (RFC 9383), P-256 / SHA-256 / HKDF-SHA256 / HMAC-SHA256.
 *
 * The group elements M and N are the ones in RFC 9383 section 4.1, printed
 * there in compressed form; they are stored here uncompressed (SEC1 0x04) so
 * the point arithmetic takes them directly. The transcript, key schedule and
 * confirmation tags follow sections 3.3 and 3.4 exactly, including the 8-byte
 * little-endian lengths RFC 9383 section 3.1 specifies.
 */

#include <corecrypto/cc.h>
#include <corecrypto/ccdigest.h>
#include <corecrypto/cchkdf.h>
#include <corecrypto/cchmac.h>
#include <corecrypto/ccmem.h>
#include <corecrypto/ccp256.h>
#include <corecrypto/ccsha2.h>
#include <corecrypto/ccspake.h>

#define SPAKE_NBYTES CCSPAKE_P256_SCALAR_NBYTES
#define SPAKE_PNBYTES CCSPAKE_P256_POINT_NBYTES

/* TT = 3 length-prefixed strings, then M, N, shareP, shareV, Z, V, w0. */
#define SPAKE_TT_NBYTES                                                                            \
    (8 + CCSPAKE_MAX_CONTEXT_NBYTES + 8 + CCSPAKE_MAX_ID_NBYTES + 8 + CCSPAKE_MAX_ID_NBYTES +      \
     6 * (8 + SPAKE_PNBYTES) + 8 + SPAKE_NBYTES)

_Static_assert(SPAKE_TT_NBYTES == 758, "transcript buffer size");

static const unsigned char spake_m[SPAKE_PNBYTES] = {
    0x04, 0x88, 0x6e, 0x2f, 0x97, 0xac, 0xe4, 0x6e, 0x55, 0xba, 0x9d, 0xd7, 0x24,
    0x25, 0x79, 0xf2, 0x99, 0x3b, 0x64, 0xe1, 0x6e, 0xf3, 0xdc, 0xab, 0x95, 0xaf,
    0xd4, 0x97, 0x33, 0x3d, 0x8f, 0xa1, 0x2f, 0x5f, 0xf3, 0x55, 0x16, 0x3e, 0x43,
    0xce, 0x22, 0x4e, 0x0b, 0x0e, 0x65, 0xff, 0x02, 0xac, 0x8e, 0x5c, 0x7b, 0xe0,
    0x94, 0x19, 0xc7, 0x85, 0xe0, 0xca, 0x54, 0x7d, 0x55, 0xa1, 0x2e, 0x2d, 0x20,
};

static const unsigned char spake_n[SPAKE_PNBYTES] = {
    0x04, 0xd8, 0xbb, 0xd6, 0xc6, 0x39, 0xc6, 0x29, 0x37, 0xb0, 0x4d, 0x99, 0x7f,
    0x38, 0xc3, 0x77, 0x07, 0x19, 0xc6, 0x29, 0xd7, 0x01, 0x4d, 0x49, 0xa2, 0x4b,
    0x4f, 0x98, 0xba, 0xa1, 0x29, 0x2b, 0x49, 0x07, 0xd6, 0x0a, 0xa6, 0xbf, 0xad,
    0xe4, 0x50, 0x08, 0xa6, 0x36, 0x33, 0x7f, 0x51, 0x68, 0xc6, 0x4d, 0x9b, 0xd3,
    0x60, 0x34, 0x80, 0x8c, 0xd5, 0x64, 0x49, 0x0b, 0x1e, 0x65, 0x6e, 0xdb, 0xe7,
};

static void spake_put_len(unsigned char out[8], size_t len)
{
    for (int i = 0; i < 8; i++) {
        out[i] = (unsigned char)(len >> (8 * i));
    }
}

/* Appends 8-byte little-endian length || value, advancing *p. */
static void spake_put_field(unsigned char **p, const void *data, size_t len)
{
    spake_put_len(*p, len);
    *p += 8;
    if (len != 0) {
        memcpy(*p, data, len);
        *p += len;
    }
}

static void spake_hash(unsigned char out[SPAKE_NBYTES], const void *data, size_t len)
{
    ccdigest(ccsha256_di(), len, data, out);
}

static void spake_kdf(unsigned char *out, size_t out_len, const unsigned char ikm[SPAKE_NBYTES],
                      const char *info)
{
    (void)cchkdf(ccsha256_di(), SPAKE_NBYTES, ikm, 0, NULL, strlen(info), info, out_len, out);
}

/* RFC 9383 section 3.4: K_main, the two confirmation keys and K_shared. */
static void spake_key_schedule(const unsigned char *tt, size_t tt_len, ccspake_p256_keys *keys)
{
    unsigned char confirm[2 * SPAKE_NBYTES];

    spake_hash(keys->k_main, tt, tt_len);
    spake_kdf(confirm, sizeof(confirm), keys->k_main, "ConfirmationKeys");
    memcpy(keys->k_confirm_p, confirm, SPAKE_NBYTES);
    memcpy(keys->k_confirm_v, confirm + SPAKE_NBYTES, SPAKE_NBYTES);
    spake_kdf(keys->k_shared, SPAKE_NBYTES, keys->k_main, "SharedKey");
    cc_clear(sizeof(confirm), confirm);
}

static int spake_tt(const ccspake_p256_transcript *tt, const unsigned char share_p[SPAKE_PNBYTES],
                    const unsigned char share_v[SPAKE_PNBYTES],
                    const unsigned char z[SPAKE_PNBYTES], const unsigned char v[SPAKE_PNBYTES],
                    const unsigned char w0[SPAKE_NBYTES], unsigned char out[SPAKE_TT_NBYTES],
                    size_t *out_len)
{
    unsigned char *p = out;

    if (tt->prefix_len > sizeof(tt->prefix)) {
        return -1;
    }
    memcpy(p, tt->prefix, tt->prefix_len);
    p += tt->prefix_len;

    spake_put_field(&p, spake_m, SPAKE_PNBYTES);
    spake_put_field(&p, spake_n, SPAKE_PNBYTES);
    spake_put_field(&p, share_p, SPAKE_PNBYTES);
    spake_put_field(&p, share_v, SPAKE_PNBYTES);
    spake_put_field(&p, z, SPAKE_PNBYTES);
    spake_put_field(&p, v, SPAKE_PNBYTES);
    spake_put_field(&p, w0, SPAKE_NBYTES);

    *out_len = (size_t)(p - out);
    return 0;
}

int ccspake_p256_register(ccspake_p256_record *rec,
                          const unsigned char w0s[CCSPAKE_P256_SCALAR_NBYTES],
                          const unsigned char w1s[CCSPAKE_P256_SCALAR_NBYTES])
{
    memcpy(rec->w0, w0s, SPAKE_NBYTES);
    memcpy(rec->w1, w1s, SPAKE_NBYTES);
    if (ccp256_point_mul_base(rec->l, rec->w1) != 0) {
        cc_clear(sizeof(*rec), rec);
        return -1;
    }
    return 0;
}

int ccspake_p256_transcript_init(ccspake_p256_transcript *tt, size_t context_len,
                                 const void *context, size_t id_prover_len, const void *id_prover,
                                 size_t id_verifier_len, const void *id_verifier)
{
    unsigned char *p = tt->prefix;

    if (context_len > CCSPAKE_MAX_CONTEXT_NBYTES || id_prover_len > CCSPAKE_MAX_ID_NBYTES ||
        id_verifier_len > CCSPAKE_MAX_ID_NBYTES) {
        return -1;
    }
    if ((context_len != 0 && context == NULL) || (id_prover_len != 0 && id_prover == NULL) ||
        (id_verifier_len != 0 && id_verifier == NULL)) {
        return -1;
    }

    spake_put_field(&p, context, context_len);
    spake_put_field(&p, id_prover, id_prover_len);
    spake_put_field(&p, id_verifier, id_verifier_len);
    tt->prefix_len = (size_t)(p - tt->prefix);
    return 0;
}

int ccspake_p256_prover_start(ccspake_p256_prover *p,
                              const unsigned char w0[CCSPAKE_P256_SCALAR_NBYTES],
                              const unsigned char w1[CCSPAKE_P256_SCALAR_NBYTES],
                              const unsigned char x[CCSPAKE_P256_SCALAR_NBYTES],
                              const ccspake_p256_transcript *tt,
                              unsigned char share_p[CCSPAKE_P256_POINT_NBYTES])
{
    unsigned char xg[SPAKE_PNBYTES], wm[SPAKE_PNBYTES];

    memcpy(p->w0, w0, SPAKE_NBYTES);
    memcpy(p->w1, w1, SPAKE_NBYTES);
    memcpy(p->x, x, SPAKE_NBYTES);
    p->tt = *tt;

    if (ccp256_point_mul_base(xg, p->x) != 0 || ccp256_point_mul(wm, p->w0, spake_m) != 0 ||
        ccp256_point_add(p->share_p, xg, wm) != 0) {
        cc_clear(sizeof(*p), p);
        return -1;
    }
    memcpy(share_p, p->share_p, SPAKE_PNBYTES);
    cc_clear(sizeof(xg), xg);
    cc_clear(sizeof(wm), wm);
    return 0;
}

int ccspake_p256_prover_finish(ccspake_p256_prover *p,
                               const unsigned char share_v[CCSPAKE_P256_POINT_NBYTES],
                               unsigned char z[CCSPAKE_P256_POINT_NBYTES],
                               unsigned char v[CCSPAKE_P256_POINT_NBYTES], ccspake_p256_keys *keys)
{
    unsigned char wn[SPAKE_PNBYTES], diff[SPAKE_PNBYTES], nwn[SPAKE_PNBYTES];
    unsigned char tt[SPAKE_TT_NBYTES];
    size_t tt_len = 0;
    int rc = -1;

    /* X and Y must be on the curve; P-256's cofactor is 1, so that is the
     * large-prime-order-subgroup check RFC 9383 section 6 requires. */
    if (ccp256_point_valid(share_v) != 0) {
        return -1;
    }
    if (ccp256_point_mul(wn, p->w0, spake_n) != 0 || ccp256_point_neg(nwn, wn) != 0 ||
        ccp256_point_add(diff, share_v, nwn) != 0) {
        cc_clear(sizeof(wn), wn);
        return -1;
    }

    if (ccp256_point_mul(z, p->x, diff) != 0 || ccp256_point_mul(v, p->w1, diff) != 0) {
        goto out;
    }
    if (spake_tt(&p->tt, p->share_p, share_v, z, v, p->w0, tt, &tt_len) != 0) {
        goto out;
    }
    spake_key_schedule(tt, tt_len, keys);
    rc = 0;

out:
    cc_clear(sizeof(wn), wn);
    cc_clear(sizeof(diff), diff);
    cc_clear(sizeof(nwn), nwn);
    cc_clear(sizeof(tt), tt);
    return rc;
}

int ccspake_p256_verifier_start(ccspake_p256_verifier *ver,
                                const unsigned char w0[CCSPAKE_P256_SCALAR_NBYTES],
                                const unsigned char l[CCSPAKE_P256_POINT_NBYTES],
                                const unsigned char y[CCSPAKE_P256_SCALAR_NBYTES],
                                const ccspake_p256_transcript *tt,
                                unsigned char share_v[CCSPAKE_P256_POINT_NBYTES])
{
    unsigned char yg[SPAKE_PNBYTES], wn[SPAKE_PNBYTES];

    memcpy(ver->w0, w0, SPAKE_NBYTES);
    memcpy(ver->l, l, SPAKE_PNBYTES);
    memcpy(ver->y, y, SPAKE_NBYTES);
    ver->tt = *tt;

    if (ccp256_point_valid(ver->l) != 0) {
        return -1;
    }
    if (ccp256_point_mul_base(yg, ver->y) != 0 || ccp256_point_mul(wn, ver->w0, spake_n) != 0 ||
        ccp256_point_add(ver->share_v, yg, wn) != 0) {
        cc_clear(sizeof(*ver), ver);
        return -1;
    }
    memcpy(share_v, ver->share_v, SPAKE_PNBYTES);
    cc_clear(sizeof(yg), yg);
    cc_clear(sizeof(wn), wn);
    return 0;
}

int ccspake_p256_verifier_finish(ccspake_p256_verifier *ver,
                                 const unsigned char share_p[CCSPAKE_P256_POINT_NBYTES],
                                 unsigned char z[CCSPAKE_P256_POINT_NBYTES],
                                 ccspake_p256_keys *keys)
{
    unsigned char wm[SPAKE_PNBYTES], nwm[SPAKE_PNBYTES], diff[SPAKE_PNBYTES], v[SPAKE_PNBYTES];
    unsigned char tt[SPAKE_TT_NBYTES];
    size_t tt_len = 0;
    int rc = -1;

    if (ccp256_point_valid(share_p) != 0) {
        return -1;
    }
    if (ccp256_point_mul(wm, ver->w0, spake_m) != 0 || ccp256_point_neg(nwm, wm) != 0 ||
        ccp256_point_add(diff, share_p, nwm) != 0) {
        cc_clear(sizeof(wm), wm);
        return -1;
    }

    if (ccp256_point_mul(z, ver->y, diff) != 0 || ccp256_point_mul(v, ver->y, ver->l) != 0) {
        goto out;
    }
    if (spake_tt(&ver->tt, share_p, ver->share_v, z, v, ver->w0, tt, &tt_len) != 0) {
        goto out;
    }
    spake_key_schedule(tt, tt_len, keys);
    rc = 0;

out:
    cc_clear(sizeof(wm), wm);
    cc_clear(sizeof(nwm), nwm);
    cc_clear(sizeof(diff), diff);
    cc_clear(sizeof(v), v);
    cc_clear(sizeof(tt), tt);
    return rc;
}

int ccspake_p256_confirm_p(const ccspake_p256_keys *keys,
                           const unsigned char share_v[CCSPAKE_P256_POINT_NBYTES],
                           unsigned char out[CCSPAKE_P256_KEY_NBYTES])
{
    cchmac(ccsha256_di(), SPAKE_NBYTES, keys->k_confirm_p, SPAKE_PNBYTES, share_v, out);
    return 0;
}

int ccspake_p256_confirm_v(const ccspake_p256_keys *keys,
                           const unsigned char share_p[CCSPAKE_P256_POINT_NBYTES],
                           unsigned char out[CCSPAKE_P256_KEY_NBYTES])
{
    cchmac(ccsha256_di(), SPAKE_NBYTES, keys->k_confirm_v, SPAKE_PNBYTES, share_p, out);
    return 0;
}

int ccspake_p256_check_confirm(const unsigned char expected[CCSPAKE_P256_KEY_NBYTES],
                               const unsigned char got[CCSPAKE_P256_KEY_NBYTES])
{
    unsigned char diff = 0;

    for (size_t i = 0; i < SPAKE_NBYTES; i++) {
        diff |= (unsigned char)(expected[i] ^ got[i]);
    }
    return diff == 0 ? 0 : -1;
}
