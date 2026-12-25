/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * SRP-6a, the password-authenticated key exchange of RFC 5054 (SRP-6a is in
 * Appendix A of RFC 5054 and in RFC 2945; the group parameters below are
 * Appendix A's).
 *
 * Every value the wire carries -- A, B, v, S -- is gp->n_len bytes, big
 * endian, zero padded on the left, which is what the RFC's PAD() means and
 * what the hashes are taken over. Scalars (a, b, x, u) are whatever length
 * the caller has, big endian: a and b are the parties' secrets, x is the
 * verifier's exponent and u is a hash.
 *
 * The digest is a parameter rather than fixed, so SHA-1 (as in the RFC's test
 * vector) and SHA-256 both work; a suite that mixes digests between calls
 * produces a proof that fails to verify, which is the intended outcome.
 */

#ifndef _CORECRYPTO_CCSRP_H_
#define _CORECRYPTO_CCSRP_H_

#include <corecrypto/ccdigest.h>

#include <stddef.h>
#include <stdint.h>

/* 2048 bits: the largest group this implementation takes. */
#define CCSRP_MAX_GROUP_BYTES 256

struct ccsrp_group {
    /* The prime N, big endian. */
    const uint8_t *n;
    size_t n_len;
    /* The generator g, big endian, normally 0x02. */
    const uint8_t *g;
    size_t g_len;
};

/* RFC 5054 Appendix A, the 1024-bit group the test vector uses; g = 2. */
extern const struct ccsrp_group ccsrp_group_1024;

/*
 * k = H(N || PAD(g)) (RFC 5054 section 2.5/2.6: the generator is padded to the
 * width of N, which is what the TLS-SRP test vector's k is). `k` holds the
 * digest size. A zero-length N or g, a NULL argument or an unsupported group
 * is -1.
 */
int ccsrp_k(const struct ccdigest_info *di, const struct ccsrp_group *gp, uint8_t *k);

/*
 * x = H(salt || H(username ":" password)). `x` holds the digest size. The
 * colon is the RFC's separator and is not escaped, so a username may not
 * contain one.
 */
int ccsrp_x(const struct ccdigest_info *di, const uint8_t *salt, size_t salt_len,
            const void *username, size_t username_len, const void *password, size_t password_len,
            uint8_t *x);

/* v = g^x mod N. */
int ccsrp_verifier(const struct ccsrp_group *gp, const uint8_t *x, size_t x_len, uint8_t *v);

/* A = g^a mod N, the client's public value. */
int ccsrp_client_public(const struct ccsrp_group *gp, const uint8_t *a, size_t a_len, uint8_t *A);

/*
 * B = (k*v + g^b) mod N, the server's public value. `k` is the digest-size
 * output of ccsrp_k() and `v` is gp->n_len bytes, as produced by
 * ccsrp_verifier().
 */
int ccsrp_server_public(const struct ccsrp_group *gp, const uint8_t *k, size_t k_len,
                        const uint8_t *v, const uint8_t *b, size_t b_len, uint8_t *B);

/* u = H(PAD(A) || PAD(B)), written to the digest size. */
int ccsrp_u(const struct ccdigest_info *di, const uint8_t *A, const uint8_t *B, size_t n_len,
            uint8_t *u);

/*
 * S = (B - k*g^x)^(a + u*x) mod N, the client's premaster secret. Note that
 * a + u*x is wider than N; the exponent is handled at its full width.
 */
int ccsrp_client_secret(const struct ccsrp_group *gp, const uint8_t *B, const uint8_t *k,
                        size_t k_len, const uint8_t *x, size_t x_len, const uint8_t *a,
                        size_t a_len, const uint8_t *u, size_t u_len, uint8_t *S);

/* S = (A * v^u)^b mod N, the server's premaster secret; the same value. */
int ccsrp_server_secret(const struct ccsrp_group *gp, const uint8_t *A, const uint8_t *v,
                        const uint8_t *u, size_t u_len, const uint8_t *b, size_t b_len, uint8_t *S);

/* K = H(S), the session key both sides derive. */
int ccsrp_session_key(const struct ccdigest_info *di, const uint8_t *S, size_t s_len, uint8_t *K);

#endif /* _CORECRYPTO_CCSRP_H_ */
