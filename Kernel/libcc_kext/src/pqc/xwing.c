/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * X-Wing (draft-connolly-cfrg-xwing-kem-11), written from the draft's
 * algorithms:
 *
 *   expandDecapsulationKey  section 5.2,   SHAKE256(seed, 96) and KeyGen_internal
 *   Combiner                section 5.3,   SHA3-256 of the two secrets and the
 *                                          X25519 ciphertext and public key,
 *                                          then the six-byte XWingLabel
 *   EncapsulateDerand       section 5.4.1, the deterministic encapsulation
 *   Decapsulate             section 5.5,   re-expansion and the same combiner
 *
 * The randomness is explicit, as in mlkem.c: `sk` is the 32-byte seed and
 * `eseed` supplies the ML-KEM message and the X25519 ephemeral scalar. The
 * primitive layers are untouched: ccmlkem_* for ML-KEM-768 and ccx25519_* for
 * the curve, with the combiner and the key expansion the only new code.
 *
 * The draft requires ML-KEM's encapsulation key check (FIPS 203 section 7.2)
 * on encapsulation, and ccmlkem_encaps does not perform it, so
 * xw_encapsulation_key_check does: it accepts only 12-bit coefficients below
 * q, which is exactly the condition the standard's ByteEncode/ByteDecode
 * round trip imposes.
 */

#include <corecrypto/cc.h>
#include <corecrypto/cccurve25519.h>
#include <corecrypto/ccmlkem.h>
#include <corecrypto/ccsha3.h>
#include <corecrypto/ccxwing.h>

#include <corecrypto/ccmem.h>

/* ML-KEM-768 decapsulation key and polynomial-vector sizes (FIPS 203 Table 2). */
#define XW_MLKEM_SK_NBYTES 2400
#define XW_MLKEM_T_BYTES 1152 /* k * 384: the encoded t_hat before rho */
#define XW_MLKEM_Q 3329

#define XW_EXPANDED_NBYTES 96

static const uint8_t xw_label[6] = {0x5c, 0x2e, 0x2f, 0x2f, 0x5e, 0x5c};

/*
 * expandDecapsulationKey (section 5.2): the seed is the whole decapsulation
 * key, and SHAKE256 stretches it to ML-KEM's d || z and the X25519 scalar.
 * The encapsulation key is written as pk_M || pk_X.
 */
static void xw_expand(const uint8_t sk[CCXWING_SEED_NBYTES], uint8_t pk[CCXWING_PK_NBYTES],
                      uint8_t sk_m[XW_MLKEM_SK_NBYTES], uint8_t sk_x[CCXWING_X25519_NBYTES])
{
    uint8_t expanded[XW_EXPANDED_NBYTES];

    ccshake256(sizeof(expanded), expanded, CCXWING_SEED_NBYTES, sk);
    ccmlkem_keygen(CCMLKEM_768, expanded, expanded + CCXWING_SEED_NBYTES, pk, sk_m);
    memcpy(sk_x, expanded + 2 * CCXWING_SEED_NBYTES, CCXWING_X25519_NBYTES);
    ccx25519_base(pk + CCXWING_MLKEM_PK_NBYTES, sk_x);
    cc_clear(sizeof(expanded), expanded);
}

/*
 * Combiner (section 5.3): SHA3-256(ss_M || ss_X || ct_X || pk_X || XWingLabel),
 * fed piece by piece so the 134-byte concatenation is never assembled.
 */
static void xw_combine(uint8_t ss[CCXWING_SS_NBYTES], const uint8_t ss_m[CCXWING_SS_NBYTES],
                       const uint8_t ss_x[CCXWING_SS_NBYTES],
                       const uint8_t ct_x[CCXWING_X25519_NBYTES],
                       const uint8_t pk_x[CCXWING_X25519_NBYTES])
{
    const struct ccdigest_info *di = ccsha3_256_di();
    struct ccsha3_ctx ctx;

    ccsha3_init(di, &ctx);
    ccsha3_update(di, &ctx, CCXWING_SS_NBYTES, ss_m);
    ccsha3_update(di, &ctx, CCXWING_SS_NBYTES, ss_x);
    ccsha3_update(di, &ctx, CCXWING_X25519_NBYTES, ct_x);
    ccsha3_update(di, &ctx, CCXWING_X25519_NBYTES, pk_x);
    ccsha3_update(di, &ctx, sizeof(xw_label), xw_label);
    ccsha3_final(di, &ctx, ss);
}

/*
 * The encapsulation key check of FIPS 203 section 7.2: t_hat is packed two
 * 12-bit coefficients per three bytes, and each must be the reduction of a
 * value the encoder produced, i.e. below q. The 32 bytes of rho follow and are
 * unconstrained.
 */
static int xw_encapsulation_key_check(const uint8_t pk_m[CCXWING_MLKEM_PK_NBYTES])
{
    size_t i;

    for (i = 0; i < XW_MLKEM_T_BYTES; i += 3) {
        unsigned lo = (unsigned)pk_m[i] | (((unsigned)pk_m[i + 1] & 0x0fU) << 8);
        unsigned hi = ((unsigned)pk_m[i + 1] >> 4) | ((unsigned)pk_m[i + 2] << 4);

        if (lo >= XW_MLKEM_Q || hi >= XW_MLKEM_Q) {
            return -1;
        }
    }
    return 0;
}

int ccxwing_keygen(const uint8_t sk[CCXWING_SEED_NBYTES], uint8_t pk[CCXWING_PK_NBYTES])
{
    uint8_t sk_m[XW_MLKEM_SK_NBYTES];
    uint8_t sk_x[CCXWING_X25519_NBYTES];

    if (sk == NULL || pk == NULL) {
        return -1;
    }
    xw_expand(sk, pk, sk_m, sk_x);
    cc_clear(sizeof(sk_m), sk_m);
    cc_clear(sizeof(sk_x), sk_x);
    return 0;
}

int ccxwing_encaps(const uint8_t pk[CCXWING_PK_NBYTES], const uint8_t eseed[CCXWING_ESEED_NBYTES],
                   uint8_t ct[CCXWING_CT_NBYTES], uint8_t ss[CCXWING_SS_NBYTES])
{
    const uint8_t *pk_m = pk;
    const uint8_t *pk_x = pk + CCXWING_MLKEM_PK_NBYTES;
    uint8_t ct_x[CCXWING_X25519_NBYTES];
    uint8_t ss_m[CCXWING_SS_NBYTES];
    uint8_t ss_x[CCXWING_SS_NBYTES];

    if (pk == NULL || eseed == NULL || ct == NULL || ss == NULL) {
        return -1;
    }
    if (xw_encapsulation_key_check(pk_m) != 0) {
        return -1;
    }

    /* ct_X = X25519(ek_X, BASE) and ss_X = X25519(ek_X, pk_X), ek_X = eseed[32:64]. */
    ccx25519_base(ct_x, eseed + CCXWING_SEED_NBYTES);
    ccx25519(ss_x, eseed + CCXWING_SEED_NBYTES, pk_x);

    /* EncapsDerand(pk_M, eseed[0:32]): ct_M leads the X-Wing ciphertext. */
    ccmlkem_encaps(CCMLKEM_768, pk_m, eseed, ct, ss_m);
    memcpy(ct + CCXWING_MLKEM_CT_NBYTES, ct_x, CCXWING_X25519_NBYTES);
    xw_combine(ss, ss_m, ss_x, ct_x, pk_x);

    cc_clear(sizeof(ss_m), ss_m);
    cc_clear(sizeof(ss_x), ss_x);
    return 0;
}

int ccxwing_decaps(const uint8_t sk[CCXWING_SEED_NBYTES], const uint8_t ct[CCXWING_CT_NBYTES],
                   uint8_t ss[CCXWING_SS_NBYTES])
{
    uint8_t pk[CCXWING_PK_NBYTES];
    uint8_t sk_m[XW_MLKEM_SK_NBYTES];
    uint8_t sk_x[CCXWING_X25519_NBYTES];
    uint8_t ss_m[CCXWING_SS_NBYTES];
    uint8_t ss_x[CCXWING_SS_NBYTES];

    if (sk == NULL || ct == NULL || ss == NULL) {
        return -1;
    }

    xw_expand(sk, pk, sk_m, sk_x);
    ccmlkem_decaps(CCMLKEM_768, sk_m, ct, ss_m);
    ccx25519(ss_x, sk_x, ct + CCXWING_MLKEM_CT_NBYTES);
    xw_combine(ss, ss_m, ss_x, ct + CCXWING_MLKEM_CT_NBYTES, pk + CCXWING_MLKEM_PK_NBYTES);

    cc_clear(sizeof(sk_m), sk_m);
    cc_clear(sizeof(sk_x), sk_x);
    cc_clear(sizeof(ss_m), ss_m);
    cc_clear(sizeof(ss_x), ss_x);
    return 0;
}
