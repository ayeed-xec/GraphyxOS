/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * HKDF (RFC 5869) over a `struct ccdigest_info`, the way HMAC is: the caller
 * names the hash and owns every buffer. `cchkdf_extract` is HMAC with the salt
 * as key; an empty salt is HashLen zero bytes (RFC 5869 §2.2).
 * `cchkdf_expand` builds T(1)..T(n) and refuses an output longer than
 * 255 * HashLen, the limit the one-byte block counter imposes (§2.3).
 */

#ifndef _CORECRYPTO_CCHKDF_H_
#define _CORECRYPTO_CCHKDF_H_

#include <corecrypto/ccdigest.h>

/* The longest OKM `cchkdf_expand` will produce for this digest. */
#define cchkdf_max_okm(di) ((size_t)255 * (di)->output_size)

/*
 * RFC 5869 §2.2: PRK = HMAC-Hash(salt, IKM). `prk` receives `di->output_size`
 * bytes. Returns 0.
 */
int cchkdf_extract(const struct ccdigest_info *di, size_t salt_len, const void *salt,
                   size_t ikm_len, const void *ikm, void *prk);

/*
 * RFC 5869 §2.3: T(i) = HMAC-Hash(PRK, T(i-1) | info | i), OKM = T(1) | ...
 * `prk` is `prk_len` bytes, normally `di->output_size`; `okm` receives exactly
 * `okm_len` bytes. Returns 0, or nonzero without touching `okm` when
 * `okm_len > 255 * di->output_size`.
 */
int cchkdf_expand(const struct ccdigest_info *di, size_t prk_len, const void *prk, size_t info_len,
                  const void *info, size_t okm_len, void *okm);

/* Extract then expand in one call, with the PRK cleared before returning. */
int cchkdf(const struct ccdigest_info *di, size_t ikm_len, const void *ikm, size_t salt_len,
           const void *salt, size_t info_len, const void *info, size_t okm_len, void *okm);

#endif /* _CORECRYPTO_CCHKDF_H_ */
