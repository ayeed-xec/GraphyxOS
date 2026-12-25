/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * ccecies: round trip with a fixed ephemeral (deterministic), tamper
 * refusal on each of the three composite parts, wrong-key refusal, the
 * size helpers' consistency, and the NULL/short-buffer refusals.
 */

#include <corecrypto/ccecies.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;
static int checks;

static void expect(const char *what, int ok)
{
    checks++;

    if (!ok) {
        fprintf(stderr, "libcc_kext_ecies: FAIL: %s\n", what);
        failures++;
    }
}

static int rng_bytes(struct ccrng_state *rng, size_t len, void *out)
{
    (void)rng;
    memset(out, 0x77, len);

    return 0;
}

int main(void)
{
    struct ccrng_state rng = {.generate = rng_bytes};
    unsigned char pub[64];
    unsigned char priv[32];
    unsigned char seed[32];

    memset(seed, 0x11, sizeof seed);
    expect("keygen", ccp256_keygen(pub, priv, seed) == 0);

    expect("ct size", ccecies_ciphertext_size(10) == 10 + 16 + 64);
    expect("pt size", ccecies_plaintext_size(10 + 16 + 64) == 10);
    expect("pt size short", ccecies_plaintext_size(10) == 0);

    {
        size_t pn = 32;
        unsigned char pt[32];
        unsigned char ct[32 + 16 + 64];
        unsigned char back[32];
        unsigned char eph[32];

        memset(pt, 0x5c, sizeof pt);
        memset(eph, 0x22, sizeof eph);

        expect("encrypt", ccecies_encrypt_gcm(pub, &rng, NULL, 0, pn, pt, sizeof ct, ct, eph) == 0);
        expect("decrypt", ccecies_decrypt_gcm(priv, NULL, 0, sizeof ct, ct, pn, back) == 0);
        expect("roundtrip", memcmp(pt, back, pn) == 0);

        /* Tampering: each part must break authentication. */
        for (size_t part = 0; part < 3; part++) {
            unsigned char bad[sizeof ct];
            size_t off = part == 0 ? 3 : part == 1 ? pn + 2 : pn + 16 + 40;

            memcpy(bad, ct, sizeof bad);
            bad[off] ^= 0x80;
            expect("tamper refused",
                   ccecies_decrypt_gcm(priv, NULL, 0, sizeof bad, bad, pn, back) == -1);
        }

        /* Wrong key: a second key pair must not open it. The original pub
         * is restored afterwards because the salt block below encrypts to
         * it. */
        {
            unsigned char priv2[32];
            unsigned char pub2[64];

            memset(seed, 0x99, sizeof seed);
            expect("keygen 2", ccp256_keygen(pub2, priv2, seed) == 0);
            expect("wrong key refused",
                   ccecies_decrypt_gcm(priv2, NULL, 0, sizeof ct, ct, pn, back) == -1);
        }

        /* A salt binds the keys; a different salt must refuse. */
        {
            static const unsigned char salt[4] = {'s', 'a', 'l', 't'};

            expect("encrypt salted", ccecies_encrypt_gcm(pub, &rng, salt, sizeof salt, pn, pt,
                                                         sizeof ct, ct, eph) == 0);
            expect("salt change refused",
                   ccecies_decrypt_gcm(priv, NULL, 0, sizeof ct, ct, pn, back) == -1);
            expect("decrypt salted",
                   ccecies_decrypt_gcm(priv, salt, sizeof salt, sizeof ct, ct, pn, back) == 0);
        }

        /* Refusals. */
        expect("short buffer refused",
               ccecies_encrypt_gcm(pub, &rng, NULL, 0, pn, pt, sizeof ct - 1, ct, eph) == -1);
        expect("null rng refused",
               ccecies_encrypt_gcm(pub, NULL, NULL, 0, pn, pt, sizeof ct, ct, eph) == -1);
        expect("null ct refused",
               ccecies_decrypt_gcm(priv, NULL, 0, sizeof ct, NULL, pn, back) == -1);
    }

    printf("libcc_kext_ecies: %d passed, %d failed\n", checks - failures, failures);

    return failures != 0;
}
