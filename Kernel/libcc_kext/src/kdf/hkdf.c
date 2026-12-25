/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * HKDF (RFC 5869) built on `cchmac`. The RFC's own Appendix A vectors are the
 * test cases: A.1 to A.3 are SHA-256 and A.4 to A.7 are SHA-1, the last of
 * which exercises the default salt of HashLen zero bytes.
 *
 * The signatures are the contract's (`cchkdf.h`): `cchkdf` takes the input
 * keying material before the salt, and `cchkdf_expand` takes the PRK's own
 * length. `HKDF_MAX_STATE` is this file's bound on a chaining value, so the
 * file needs neither a VLA nor a macro from libcc_kext's own digest header.
 */

#include <corecrypto/cchkdf.h>
#include <corecrypto/cchmac.h>
#include <corecrypto/ccmem.h>
#include <corecrypto/ccsha.h>

#define HKDF_MAX_STATE 64

int cchkdf_extract(const struct ccdigest_info *di, size_t salt_len, const void *salt,
                   size_t ikm_len, const void *ikm, void *prk)
{
    unsigned char zero_salt[HKDF_MAX_STATE];

    if (salt_len == 0) {
        /* RFC 5869 §2.2: no salt is HashLen zero bytes, not an absent key. */
        memset(zero_salt, 0, di->output_size);
        cchmac(di, di->output_size, zero_salt, ikm_len, ikm, prk);
        cc_clear(sizeof(zero_salt), zero_salt);
    }
    else {
        cchmac(di, salt_len, salt, ikm_len, ikm, prk);
    }
    return 0;
}

int cchkdf_expand(const struct ccdigest_info *di, size_t prk_len, const void *prk, size_t info_len,
                  const void *info, size_t okm_len, void *okm)
{
    cchmac_di_decl(di, ctx);
    unsigned char t[HKDF_MAX_STATE];
    unsigned char *out = (unsigned char *)okm;
    size_t t_len = 0;
    size_t done = 0;
    unsigned n = 1;

    if (okm_len > (size_t)255 * di->output_size || prk_len != di->output_size) {
        return -1;
    }

    while (done < okm_len) {
        unsigned char counter = (unsigned char)n;
        size_t take = okm_len - done;

        cchmac_init(di, ctx, prk_len, prk);
        if (t_len != 0) {
            cchmac_update(di, ctx, t_len, t);
        }
        if (info_len != 0) {
            cchmac_update(di, ctx, info_len, info);
        }
        cchmac_update(di, ctx, 1, &counter);
        cchmac_final(di, ctx, t);
        t_len = di->output_size;

        if (take > t_len) {
            take = t_len;
        }
        memcpy(out + done, t, take);
        done += take;
        n++;
    }

    cc_clear(sizeof(t), t);
    return 0;
}

int cchkdf(const struct ccdigest_info *di, size_t ikm_len, const void *ikm, size_t salt_len,
           const void *salt, size_t info_len, const void *info, size_t okm_len, void *okm)
{
    unsigned char prk[HKDF_MAX_STATE];
    int status;

    cchkdf_extract(di, salt_len, salt, ikm_len, ikm, prk);
    status = cchkdf_expand(di, di->output_size, prk, info_len, info, okm_len, okm);
    cc_clear(sizeof(prk), prk);
    return status;
}
