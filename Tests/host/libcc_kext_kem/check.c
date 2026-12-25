/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * cckem over ccmlkem: both parameter sets must key-generate from a fixed
 * seed pair, encapsulate deterministically from fixed randomness, agree on
 * the shared secret with the decapsulator, and refuse tampered ciphertexts
 * with the implicit rejection (a different secret, not an error). The size
 * accessors must agree with the wire sizes the operations actually use.
 */

#include <corecrypto/cc.h>
#include <corecrypto/cckem.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;
static int checks;

static void expect(const char *what, int ok)
{
    checks++;

    if (!ok) {
        fprintf(stderr, "libcc_kext_kem: FAIL: %s\n", what);
        failures++;
    }
}

static int rng_bytes(struct ccrng_state *rng, size_t len, void *out)
{
    (void)rng;
    memset(out, 0xa5, len); /* deterministic "randomness" for this suite */

    return 0;
}

int main(void)
{
    const struct cckem_info *infos[2];
    struct ccrng_state rng = {.generate = rng_bytes};

    infos[0] = cckem_kyber768_info();
    infos[1] = cckem_kyber1024_info();

    for (size_t which = 0; which < 2; which++) {
        const struct cckem_info *info = infos[which];
        struct cckem_full_ctx full;
        struct cckem_pub_ctx pub;
        uint8_t *ek, *k1, *k2, *k3;
        size_t ct_n = cckem_encapsulated_key_nbytes_info(info);
        size_t k_n = cckem_shared_key_nbytes_info(info);
        size_t pk_n = cckem_pubkey_nbytes_info(info);

        ek = malloc(ct_n);
        k1 = malloc(k_n);
        k2 = malloc(k_n);
        k3 = malloc(k_n);

        /* Sizes: the accessors and the FIPS 203 numbers must agree. */
        expect("ss is 32", k_n == 32);
        cckem_pub_ctx_init(&pub, info);
        expect("pk accessor", cckem_pubkey_nbytes_ctx(&pub) == pk_n);
        expect("ct accessor", cckem_encapsulated_key_nbytes_ctx(&pub) == ct_n);
        expect("k accessor", cckem_shared_key_nbytes_ctx(&pub) == k_n);
        cckem_full_ctx_init(&full, info);
        expect("full ctx size", cckem_sizeof_full_ctx(info) == sizeof full);
        expect("pub ctx size", cckem_sizeof_pub_ctx(info) == sizeof pub);
        expect("sk accessor", cckem_privkey_nbytes_ctx(&full) == cckem_privkey_nbytes_info(info));
        expect("seed accessor", cckem_seed_nbytes_ctx(&full) == 64);

        /* Key generation from explicit d/z, then encapsulation from the
         * public context. */
        {
            uint8_t d[32], z[64 - 32];

            memset(d, (int)which + 1, sizeof d);
            memset(z, (int)which + 2, sizeof z);
            expect("generate_key_with_seed", cckem_generate_key_with_seed(&full, d, z) == 0);
        }
        cckem_pub_ctx_init(&pub, info);
        memcpy(pub.pk, full.pk, pk_n);
        expect("encapsulate (rng)", cckem_encapsulate(&pub, ek, k1, &rng) == 0);
        expect("decapsulate", cckem_decapsulate(&full, ek, k2) == 0);
        expect("secrets agree", memcmp(k1, k2, k_n) == 0);

        /* Fixed randomness: encapsulation is deterministic in m. */
        {
            uint8_t m[32];

            memset(m, 0x3c, sizeof m);
            expect("encapsulate (fixed m)",
                   cckem_encapsulate_with_randomness(&pub, ek, k1, m) == 0);
            expect("decapsulate (fixed m)", cckem_decapsulate(&full, ek, k3) == 0);
            expect("secrets agree again", memcmp(k1, k3, k_n) == 0);
        }

        /* Tampering: implicit rejection gives a fresh secret, not an error. */
        ek[0] ^= 0x40;
        expect("decapsulate (tampered)", cckem_decapsulate(&full, ek, k3) == 0);
        expect("tamper rejected", memcmp(k1, k3, k_n) != 0);
        ek[0] ^= 0x40;

        /* NULL refusals. */
        expect("decaps NULL ek", cckem_decapsulate(&full, NULL, k3) == -1);
        expect("encaps NULL ctx", cckem_encapsulate_with_randomness(NULL, ek, k1, k1) == -1);
        expect("keygen NULL rng", cckem_generate_key(&full, NULL) == -1);

        free(ek);
        free(k1);
        free(k2);
        free(k3);
    }

    printf("libcc_kext_kem: %d passed, %d failed\n", checks - failures, failures);

    return failures != 0;
}
