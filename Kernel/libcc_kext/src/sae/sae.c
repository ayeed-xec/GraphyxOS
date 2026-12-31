/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * SAE / Dragonfly over P-256 (see ccsae.h for the construction).
 *
 * "seed = temp mod (p-1) + 1" needs arithmetic modulo p-1, which is even and so
 * has no Montgomery form; it is done here on bytes, eight doublings per input
 * byte, with masked subtractions so the running value stays below p-1 without
 * a branch. Nothing is allocated: the password element's base string is hashed
 * incrementally, because the kernel has no heap here.
 */

#include <corecrypto/cc.h>
#include <corecrypto/ccdigest.h>
#include <corecrypto/ccmem.h>
#include <corecrypto/ccnistkdf.h>
#include <corecrypto/ccp256.h>
#include <corecrypto/ccsae.h>
#include <corecrypto/ccsha2.h>

#define SAE_NBYTES CCSAE_P256_SCALAR_NBYTES
#define SAE_PNBYTES CCSAE_P256_POINT_NBYTES

/* p - 1 for P-256, big-endian. */
static const unsigned char sae_p_minus_1[SAE_NBYTES] = {
    0xff, 0xff, 0xff, 0xff, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xfe,
};

static const char sae_hunt_label[] = "Dragonfly Hunting And Pecking";
static const char sae_derive_label[] = "Dragonfly Key Derivation";

/* r = a + b mod (p-1), both already reduced; constant time. */
static void sae_mod_add(unsigned char r[SAE_NBYTES], const unsigned char a[SAE_NBYTES],
                        const unsigned char b[SAE_NBYTES])
{
    unsigned char sum[SAE_NBYTES], diff[SAE_NBYTES];
    unsigned int carry = 0, borrow = 0;

    for (int i = SAE_NBYTES - 1; i >= 0; i--) {
        unsigned int t = (unsigned int)a[i] + (unsigned int)b[i] + carry;

        sum[i] = (unsigned char)t;
        carry = t >> 8;
    }
    for (int i = SAE_NBYTES - 1; i >= 0; i--) {
        unsigned int t = (unsigned int)sum[i] - (unsigned int)sae_p_minus_1[i] - borrow;

        diff[i] = (unsigned char)t;
        borrow = (t >> 8) & 1;
    }
    /* Take the difference when the sum overflowed 2^256 or was >= p-1. */
    {
        unsigned char mask = (unsigned char)(0u - (carry | (borrow ^ 1u)));

        for (int i = 0; i < SAE_NBYTES; i++) {
            r[i] = (unsigned char)((diff[i] & mask) | (sum[i] & (unsigned char)~mask));
        }
    }
    cc_clear(sizeof(sum), sum);
    cc_clear(sizeof(diff), diff);
}

/* r = in mod (p-1) for any big-endian input, by doublings. */
static void sae_mod_reduce(unsigned char r[SAE_NBYTES], const unsigned char *in, size_t in_len)
{
    unsigned char acc[SAE_NBYTES], add[SAE_NBYTES];

    memset(acc, 0, sizeof(acc));
    for (size_t i = 0; i < in_len; i++) {
        for (int bit = 7; bit >= 0; bit--) {
            sae_mod_add(acc, acc, acc);
            memset(add, 0, sizeof(add));
            add[SAE_NBYTES - 1] = (unsigned char)((in[i] >> bit) & 1);
            sae_mod_add(acc, acc, add);
        }
    }
    memcpy(r, acc, SAE_NBYTES);
    cc_clear(sizeof(acc), acc);
}

static int sae_kdf(unsigned char *out, size_t out_len, const unsigned char key[32],
                   const char *label)
{
    return ccnistkdf_ctr_hmac(ccsha256_di(), 32, key, strlen(label), label, 0, NULL, out_len, out);
}

int ccsae_p256_pwe(unsigned char pwe[CCSAE_P256_POINT_NBYTES], size_t password_len,
                   const void *password, size_t id_a_len, const void *id_a, size_t id_b_len,
                   const void *id_b)
{
    const void *first = id_a, *second = id_b;
    size_t first_len = id_a_len, second_len = id_b_len;
    const struct ccdigest_info *di = ccsha256_di();
    unsigned char base[32], temp[CCSAE_P256_KCK_NBYTES], seed[SAE_NBYTES];
    unsigned char found_x[SAE_NBYTES];
    unsigned char found_parity = 0;
    int found = 0;
    int rc = -1;

    if ((password_len != 0 && password == NULL) || (id_a_len != 0 && id_a == NULL) ||
        (id_b_len != 0 && id_b == NULL)) {
        return -1;
    }
    /* max(idA,idB) || min(idA,idB): the longer string first, then by bytes. */
    if (id_a_len != id_b_len) {
        if (id_a_len < id_b_len) {
            first = id_b;
            first_len = id_b_len;
            second = id_a;
            second_len = id_a_len;
        }
    }
    else if (id_a_len != 0 && memcmp(id_a, id_b, id_a_len) < 0) {
        first = id_b;
        first_len = id_b_len;
        second = id_a;
        second_len = id_a_len;
    }

    for (unsigned int counter = 1; counter <= CCSAE_K; counter++) {
        unsigned char c = (unsigned char)counter;
        ccdigest_di_decl(di, ctx);

        ccdigest_init(di, ctx);
        ccdigest_update(di, ctx, first_len, first);
        ccdigest_update(di, ctx, second_len, second);
        ccdigest_update(di, ctx, password_len, password);
        ccdigest_update(di, ctx, 1, &c);
        ccdigest_final(di, ctx, base);
        ccdigest_di_clear(di, ctx);

        if (sae_kdf(temp, sizeof(temp), base, sae_hunt_label) != 0) {
            goto out;
        }
        sae_mod_reduce(seed, temp, sizeof(temp));

        /* seed += 1, so it is in [1, p-1]. */
        {
            unsigned char one[SAE_NBYTES];

            memset(one, 0, sizeof(one));
            one[SAE_NBYTES - 1] = 1;
            sae_mod_add(seed, seed, one);
        }
        if (ccp256_point_from_x(pwe, seed, (int)(base[31] & 1)) == 0 && found == 0) {
            memcpy(found_x, seed, sizeof(found_x));
            found_parity = (unsigned char)(base[31] & 1);
            found = 1;
        }
    }

    if (found == 0) {
        goto out;
    }
    rc = ccp256_point_from_x(pwe, found_x, (int)found_parity);

out:
    cc_clear(sizeof(temp), temp);
    cc_clear(sizeof(seed), seed);
    cc_clear(sizeof(found_x), found_x);
    return rc;
}

int ccsae_p256_commit(ccsae_p256_state *state, ccsae_role role,
                      const unsigned char pwe[CCSAE_P256_POINT_NBYTES],
                      const unsigned char scalar[CCSAE_P256_SCALAR_NBYTES],
                      const unsigned char mask[CCSAE_P256_SCALAR_NBYTES],
                      unsigned char commit_scalar[CCSAE_P256_SCALAR_NBYTES],
                      unsigned char element[CCSAE_P256_POINT_NBYTES])
{
    unsigned char zero[SAE_NBYTES], reduced[SAE_NBYTES], masked[SAE_PNBYTES], negated[SAE_PNBYTES];

    memset(zero, 0, sizeof(zero));
    if (ccp256_point_valid(pwe) != 0) {
        return -1;
    }
    ccp256_scalar_reduce(reduced, scalar);
    if (memcmp(reduced, zero, SAE_NBYTES) == 0) {
        return -1;
    }
    ccp256_scalar_reduce(reduced, mask);
    if (memcmp(reduced, zero, SAE_NBYTES) == 0) {
        return -1;
    }

    state->role = role;
    memcpy(state->pwe, pwe, SAE_PNBYTES);
    memcpy(state->scalar, scalar, SAE_NBYTES);
    memcpy(state->mask, mask, SAE_NBYTES);

    /* commit scalar = private + mask mod n. */
    if (ccp256_scalar_add(state->commit_scalar, scalar, mask) != 0) {
        return -1;
    }
    /* element = -(mask * PE): the RFC's inverse(scalar-op(mask, PE)). */
    if (ccp256_point_mul(masked, mask, pwe) != 0 || ccp256_point_neg(negated, masked) != 0) {
        cc_clear(sizeof(*state), state);
        return -1;
    }
    memcpy(state->element, negated, SAE_PNBYTES);
    memcpy(commit_scalar, state->commit_scalar, SAE_NBYTES);
    memcpy(element, state->element, SAE_PNBYTES);

    cc_clear(sizeof(reduced), reduced);
    cc_clear(sizeof(masked), masked);
    cc_clear(sizeof(negated), negated);
    return 0;
}

int ccsae_p256_finish(ccsae_p256_state *state,
                      const unsigned char peer_scalar[CCSAE_P256_SCALAR_NBYTES],
                      const unsigned char peer_element[CCSAE_P256_POINT_NBYTES],
                      unsigned char kck[CCSAE_P256_KCK_NBYTES],
                      unsigned char mk[CCSAE_P256_MK_NBYTES])
{
    unsigned char zero[SAE_NBYTES], reduced[SAE_NBYTES];
    unsigned char peer_scaled[SAE_PNBYTES], sum[SAE_PNBYTES], ss_point[SAE_PNBYTES];
    unsigned char ss[SAE_NBYTES], keys[CCSAE_P256_KCK_NBYTES + CCSAE_P256_MK_NBYTES];
    int rc = -1;

    memset(zero, 0, sizeof(zero));
    if (ccp256_point_valid(peer_element) != 0) {
        return -1;
    }
    if (memcmp(peer_element, state->element, SAE_PNBYTES) == 0) {
        return -1;
    }
    ccp256_scalar_reduce(reduced, peer_scalar);
    if (memcmp(reduced, zero, SAE_NBYTES) == 0) {
        return -1;
    }

    if (ccp256_point_mul(peer_scaled, peer_scalar, state->pwe) != 0 ||
        ccp256_point_add(sum, peer_element, peer_scaled) != 0 ||
        ccp256_point_mul(ss_point, state->scalar, sum) != 0) {
        goto out;
    }
    memcpy(ss, ss_point + 1, SAE_NBYTES); /* F(): the X coordinate */

    if (sae_kdf(keys, sizeof(keys), ss, sae_derive_label) != 0) {
        goto out;
    }
    memcpy(kck, keys, CCSAE_P256_KCK_NBYTES);
    memcpy(mk, keys + CCSAE_P256_KCK_NBYTES, CCSAE_P256_MK_NBYTES);
    rc = 0;

out:
    cc_clear(sizeof(peer_scaled), peer_scaled);
    cc_clear(sizeof(sum), sum);
    cc_clear(sizeof(ss_point), ss_point);
    cc_clear(sizeof(ss), ss);
    cc_clear(sizeof(keys), keys);
    cc_clear(sizeof(reduced), reduced);
    return rc;
}

int ccsae_p256_confirm(const ccsae_p256_state *state,
                       const unsigned char peer_scalar[CCSAE_P256_SCALAR_NBYTES],
                       const unsigned char peer_element[CCSAE_P256_POINT_NBYTES],
                       size_t sender_id_len, const void *sender_id,
                       const unsigned char kck[CCSAE_P256_KCK_NBYTES],
                       unsigned char out[CCSAE_P256_CONFIRM_NBYTES])
{
    const struct ccdigest_info *di = ccsha256_di();
    ccdigest_di_decl(di, ctx);

    if (sender_id_len != 0 && sender_id == NULL) {
        return -1;
    }
    ccdigest_init(di, ctx);
    ccdigest_update(di, ctx, CCSAE_P256_KCK_NBYTES, kck);
    ccdigest_update(di, ctx, SAE_NBYTES, state->commit_scalar);
    ccdigest_update(di, ctx, SAE_NBYTES, peer_scalar);
    ccdigest_update(di, ctx, SAE_PNBYTES, state->element);
    ccdigest_update(di, ctx, SAE_PNBYTES, peer_element);
    ccdigest_update(di, ctx, sender_id_len, sender_id);
    ccdigest_final(di, ctx, out);
    ccdigest_di_clear(di, ctx);
    return 0;
}

int ccsae_p256_check_confirm(const unsigned char expected[CCSAE_P256_CONFIRM_NBYTES],
                             const unsigned char got[CCSAE_P256_CONFIRM_NBYTES])
{
    unsigned char diff = 0;

    for (size_t i = 0; i < CCSAE_P256_CONFIRM_NBYTES; i++) {
        diff |= (unsigned char)(expected[i] ^ got[i]);
    }
    return diff == 0 ? 0 : -1;
}

int ccsae_p256_verify_confirm(const ccsae_p256_state *state,
                              const unsigned char peer_scalar[CCSAE_P256_SCALAR_NBYTES],
                              const unsigned char peer_element[CCSAE_P256_POINT_NBYTES],
                              size_t peer_id_len, const void *peer_id,
                              const unsigned char kck[CCSAE_P256_KCK_NBYTES],
                              const unsigned char got[CCSAE_P256_CONFIRM_NBYTES])
{
    const struct ccdigest_info *di = ccsha256_di();
    unsigned char expected[CCSAE_P256_CONFIRM_NBYTES];
    ccdigest_di_decl(di, ctx);
    int rc;

    if (peer_id_len != 0 && peer_id == NULL) {
        return -1;
    }
    ccdigest_init(di, ctx);
    ccdigest_update(di, ctx, CCSAE_P256_KCK_NBYTES, kck);
    ccdigest_update(di, ctx, SAE_NBYTES, peer_scalar);
    ccdigest_update(di, ctx, SAE_NBYTES, state->commit_scalar);
    ccdigest_update(di, ctx, SAE_PNBYTES, peer_element);
    ccdigest_update(di, ctx, SAE_PNBYTES, state->element);
    ccdigest_update(di, ctx, peer_id_len, peer_id);
    ccdigest_final(di, ctx, expected);
    ccdigest_di_clear(di, ctx);

    rc = ccsae_p256_check_confirm(expected, got);
    cc_clear(sizeof(expected), expected);
    return rc;
}

void ccsae_p256_clear(ccsae_p256_state *state)
{
    cc_clear(sizeof(*state), state);
}
