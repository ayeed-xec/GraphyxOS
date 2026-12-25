/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The Diffie-Hellman half of Apple's `ccdh`, for the one group this library
 * carries: Curve25519, where X25519 (RFC 7748) is the whole protocol.
 *
 * Apple's header also names the NIST prime groups (`ccdh_gp_appleECS521` and
 * the rest). They are not here, and `ccdh_gp_curve25519()` is the only group a
 * caller can ask for; a group that is not in the tree cannot be selected by
 * accident.
 */

#ifndef _CORECRYPTO_CCDH_H_
#define _CORECRYPTO_CCDH_H_

#include <corecrypto/cc.h>

/* A group, opaque to the caller: the sizes it works in and a name. */
struct ccdh_gp;

/* The 32-byte Curve25519 group, or NULL if this build has no X25519. */
const struct ccdh_gp *ccdh_gp_curve25519(void);

/*
 * `shared_secret = X25519(private_key, public_key)`, with both keys
 * `ccdh_gp_public_key_nbytes()` bytes. On success *nbytes is the secret's
 * length and 0 is returned. A wrong length, a NULL argument, or a public key
 * of small order (whose shared secret is all zero, and which would make the
 * exchange predictable) returns -1 and leaves the output cleared.
 */
int ccdh_compute_shared_secret(const struct ccdh_gp *gp, size_t private_key_nbytes,
                               const void *private_key, size_t public_key_nbytes,
                               const void *public_key, size_t *shared_secret_nbytes,
                               void *shared_secret);

size_t ccdh_gp_public_key_nbytes(const struct ccdh_gp *gp);
size_t ccdh_gp_shared_secret_nbytes(const struct ccdh_gp *gp);

#endif /* _CORECRYPTO_CCDH_H_ */
