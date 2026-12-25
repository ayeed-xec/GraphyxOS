/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include <corecrypto/ccmldsa.h>
#include <corecrypto/ccmlkem.h>

#include <stdint.h>
#include <stdio.h>
#include <string.h>

int ccmldsa_arith_matches(void);
int ccmlkem_arith_matches(void);

static int mlkem_cases(void)
{
    static const enum ccmlkem_param sets[3] = {CCMLKEM_512, CCMLKEM_768, CCMLKEM_1024};
    static uint8_t pk[1568], sk[3168], ct[1568];
    uint8_t d[32], z[32], m[32], ss[32], back[32];
    int bad = 0;

    for (unsigned round = 0; round < 48; round++) {
        const enum ccmlkem_param set = sets[round % 3];

        for (unsigned i = 0; i < 32; i++) {
            d[i] = (uint8_t)(round * 7u + i);
            z[i] = (uint8_t)(round * 11u + 3u * i + 1u);
            m[i] = (uint8_t)(round < 3 ? 0xffu : round * 13u + 5u * i + 2u);
        }
        if (ccmlkem_keygen(set, d, z, pk, sk) != 0 || ccmlkem_encaps(set, pk, m, ct, ss) != 0 ||
            ccmlkem_decaps(set, sk, ct, back) != 0 || memcmp(ss, back, 32) != 0) {
            fprintf(stderr, "ml-kem: round %u does not round-trip\n", round);
            bad = 1;
        }
        fwrite(pk, 1, ccmlkem_pk_nbytes(set), stdout);
        fwrite(sk, 1, ccmlkem_sk_nbytes(set), stdout);
        fwrite(ct, 1, ccmlkem_ct_nbytes(set), stdout);
        fwrite(ss, 1, 32, stdout);

        ct[round % ccmlkem_ct_nbytes(set)] ^= (uint8_t)(1u << (round % 8));
        if (ccmlkem_decaps(set, sk, ct, back) != 0 || memcmp(ss, back, 32) == 0) {
            fprintf(stderr, "ml-kem: round %u accepts a changed ciphertext\n", round);
            bad = 1;
        }
        fwrite(back, 1, 32, stdout);

        ct[round % ccmlkem_ct_nbytes(set)] ^= (uint8_t)(1u << (round % 8));
        ct[ccmlkem_ct_nbytes(set) - 1] ^= 0x01;
        if (ccmlkem_decaps(set, sk, ct, back) != 0 || memcmp(ss, back, 32) == 0) {
            fprintf(stderr, "ml-kem: round %u accepts a changed last ciphertext byte\n", round);
            bad = 1;
        }
        fwrite(back, 1, 32, stdout);
    }
    return bad;
}

static int swap_two_hints(uint8_t *sig, size_t sig_len, unsigned k, unsigned omega)
{
    uint8_t *hints = sig + sig_len - omega - k;
    unsigned start = 0;

    for (unsigned i = 0; i < k; i++) {
        const unsigned end = hints[omega + i];

        if (end >= start + 2) {
            const uint8_t first = hints[start];

            hints[start] = hints[start + 1];
            hints[start + 1] = first;
            return 1;
        }
        start = end;
    }
    return 0;
}

static int mldsa_cases(void)
{
    static const enum ccmldsa_param sets[3] = {CCMLDSA_44, CCMLDSA_65, CCMLDSA_87};
    static uint8_t pk[2592], sk[4896], sig[4627], msg[256];
    static const unsigned rows[3] = {4, 6, 8};
    static const unsigned omega[3] = {80, 55, 75};
    uint8_t xi[32], rnd[32];
    unsigned swapped = 0;
    int bad = 0;

    for (unsigned round = 0; round < 30; round++) {
        const enum ccmldsa_param set = sets[round % 3];
        const size_t len = round * 7u;
        const size_t sig_len = ccmldsa_sig_nbytes(set);

        for (unsigned i = 0; i < 32; i++) {
            xi[i] = (uint8_t)(round * 5u + i);
            rnd[i] = (uint8_t)(round < 6 ? 0 : round * 17u + 3u * i);
        }
        for (unsigned i = 0; i < sizeof(msg); i++) {
            msg[i] = (uint8_t)(round + 31u * i);
        }
        if (ccmldsa_keygen(set, xi, pk, sk) != 0 ||
            ccmldsa_sign(set, sk, rnd, msg, len, sig) != 0 ||
            ccmldsa_verify(set, pk, msg, len, sig) != 0) {
            fprintf(stderr, "ml-dsa: round %u does not verify\n", round);
            bad = 1;
        }
        fwrite(pk, 1, ccmldsa_pk_nbytes(set), stdout);
        fwrite(sk, 1, ccmldsa_sk_nbytes(set), stdout);
        fwrite(sig, 1, sig_len, stdout);

        if (swap_two_hints(sig, sig_len, rows[round % 3], omega[round % 3])) {
            swapped++;
            if (ccmldsa_verify(set, pk, msg, len, sig) == 0) {
                fprintf(stderr, "ml-dsa: round %u accepts hints out of order\n", round);
                bad = 1;
            }
            swap_two_hints(sig, sig_len, rows[round % 3], omega[round % 3]);
        }
        sig[(round * 131u) % sig_len] ^= (uint8_t)(1u << (round % 8));
        if (ccmldsa_verify(set, pk, msg, len, sig) == 0) {
            fprintf(stderr, "ml-dsa: round %u accepts a changed signature\n", round);
            bad = 1;
        }
    }
    if (swapped < 20) {
        fprintf(stderr, "ml-dsa: only %u signatures had two hints in one row\n", swapped);
        bad = 1;
    }
    return bad;
}

int main(void)
{
    int bad = 0;

    if (ccmldsa_arith_matches() != 1) {
        fprintf(stderr,
                "ml-dsa: the reductions, table or transforms differ from plain arithmetic\n");
        return 1;
    }
    if (ccmlkem_arith_matches() != 1) {
        fprintf(stderr,
                "ml-kem: the reductions, tables or transforms differ from plain arithmetic\n");
        return 1;
    }
    bad |= mldsa_cases();
    bad |= mlkem_cases();
    return bad;
}
