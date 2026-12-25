/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * <cche.h>, the homomorphic-encryption entry points. The scheme is BFV
 * (Brakerski/Fan/Vercauteren, ACL 2012 section 3) over the same
 * Z_p[x]/(x^n + 1) ring <ccpolyzp_po2cyc.h> carries:
 *
 *   secret   s   <- ternary in {-1, +1} (the caller supplies the seed)
 *   public   (a, b = a*s + e)
 *   encrypt  c0 = b*u + e1 + Delta*m,  c1 = a*u + e2,  Delta = q/t
 *   decrypt  (c0 - c1*s) mod q, rounded to the nearest multiple of Delta
 *   add      coefficient-wise on (c0, c1)          -- ct + ct
 *   mul      every coefficient times a plaintext    -- ct * plaintext
 *
 * Ciphertext-by-ciphertext multiplication is not implemented. A tensor
 * product with a relinearisation key (an encryption of Delta*s^2) was built
 * and did not decrypt correctly in the suite's product check, so it was
 * withdrawn rather than shipped; the module table records it as open.
 *
 * Apple names the module `cche` but ships no vectors; the tests are the
 * scheme's own algebra, as with our SAE and CKG.
 */

#ifndef _CORECRYPTO_CCHE_H_
#define _CORECRYPTO_CCHE_H_

#include <corecrypto/cc.h>
#include <corecrypto/ccpolyzp_po2cyc.h>
#include <stddef.h>
#include <stdint.h>

#define CCHE_MAX_DEGREE CCPOLYZP_PO2CYC_MAX_DEGREE

/* Context for one (degree, q, t) parameter set. */
struct cche_ctx {
    struct ccpolyzp_po2cyc_ctx ring;
    uint64_t t; /* plaintext modulus, 2 <= t < q */
    uint64_t q; /* ciphertext modulus == ring modulus */
};

/* Ciphertext: two ring elements. */
struct cche_ct {
    uint64_t c0[CCHE_MAX_DEGREE];
    uint64_t c1[CCHE_MAX_DEGREE];
};

#define CCHE_CTX_SIZE (sizeof(struct cche_ctx))
#define CCHE_CT_SIZE (sizeof(struct cche_ct))

/* Builds the ring and stores (q, t). q must be prime and 1 mod 2n (the NTT
 * requirement); t must satisfy 2 <= t < q. Returns -1 on a refused
 * parameter. */
int cche_ctx_init(struct cche_ctx *ctx, uint32_t degree, uint64_t q, uint64_t t);

/* Ternary expansion of seed words into {-1, +1} mod q, two coefficients per
 * word. */
void cche_ternary_from_seed(const uint64_t *seed_words, uint32_t n, uint64_t q, uint64_t *out);

/* Key generation from a caller-supplied ternary secret in [0, q). Writes the
 * public pair (a, b = a*s + e). */
int cche_make_pub(const struct cche_ctx *ctx, const uint64_t *secret, uint64_t *pub_a,
                  uint64_t *pub_b);

/* Encryption of one plaintext word m < t. `noises` seeds the ternary u. */
int cche_encrypt(const struct cche_ctx *ctx, const uint64_t *pub_a, const uint64_t *pub_b,
                 uint64_t m, uint64_t noise_bnd, const uint64_t noises[3], struct cche_ct *ct);

/* Decryption: the nearest multiple of Delta to (c0 - c1*s) mod q, reduced mod
 * t. */
int cche_decrypt(const struct cche_ctx *ctx, const uint64_t *secret, const struct cche_ct *ct,
                 uint64_t *m);

/* Homomorphic add of two ciphertexts. Any of the three may alias another. */
int cche_add(const struct cche_ctx *ctx, struct cche_ct *out, const struct cche_ct *a,
             const struct cche_ct *b);

/* Homomorphic multiply of a ciphertext by a plaintext scalar m < t: the result
 * decrypts to (dec(a) * m) mod t. out may alias a. */
int cche_mul(const struct cche_ctx *ctx, struct cche_ct *out, const struct cche_ct *a, uint64_t m);

#endif /* _CORECRYPTO_CCHE_H_ */
