/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * AES-CCM as SP 800-38C defines it.
 *
 * CCM is CBC-MAC over B0 || A || P and counter-mode encryption under the
 * same key. B0 carries the flags (AAD present, tag size, L-1), the nonce and
 * the payload length in L bytes. A block A_i is flags | nonce | counter, with
 * A_0 reserved for the tag mask and data starting at counter 1.
 *
 * Both lengths are checked against 2^(8L)-1 before anything is written, and
 * the tag comparison uses cc_cmp_safe, so a caller learns only success or
 * failure, not how many tag bytes matched.
 */

#include <corecrypto/cc.h>
#include <corecrypto/ccaes.h>
#include <corecrypto/ccccm.h>

#include <corecrypto/ccmem.h>

#include "aes_priv.h"

#define BLOCK 16

static int tag_len_ok(size_t tag_len)
{
    return tag_len >= 4 && tag_len <= 16 && (tag_len % 2) == 0;
}

/* CBC-MAC one block into `x`. */
static void mac_block(const struct ccaes_key *key, unsigned char x[BLOCK], const unsigned char *b)
{
    for (unsigned i = 0; i < BLOCK; i++) {
        x[i] = (unsigned char)(x[i] ^ b[i]);
    }
    ccaes_encrypt_block(key, x, x);
}

/* MAC arbitrary data, zero-padded to whole blocks. */
static void mac_data(const struct ccaes_key *key, unsigned char x[BLOCK], const unsigned char *p,
                     size_t len)
{
    const size_t whole = len / BLOCK;
    unsigned char b[BLOCK];

    ccaes_cbcmac(key, x, whole, p);
    p += whole * BLOCK;
    len -= whole * BLOCK;
    if (len > 0) {
        memset(b, 0, sizeof(b));
        memcpy(b, p, len);
        mac_block(key, x, b);
    }
    cc_clear(sizeof(b), b);
}

/* The counter block for index `i` (0 is the tag mask). */
static void ctr_block(const unsigned char *nonce, size_t nonce_len, unsigned l_minus_1, uint64_t i,
                      unsigned char a[BLOCK])
{
    memset(a, 0, BLOCK);
    a[0] = (unsigned char)l_minus_1;
    memcpy(a + 1, nonce, nonce_len);
    for (size_t k = 0; k < 15 - nonce_len; k++) {
        a[BLOCK - 1 - k] = (unsigned char)(i >> (8 * k));
    }
}

static void ctr_crypt(const struct ccaes_key *key, const unsigned char *nonce, size_t nonce_len,
                      unsigned l_minus_1, const unsigned char *src, unsigned char *dst,
                      size_t nbytes)
{
    unsigned char a[BLOCK], stream[BLOCK];
    const size_t whole = nbytes / BLOCK;
    size_t off = 0;

    ctr_block(nonce, nonce_len, l_minus_1, 1, a);
    if (ccaes_impl()->ctr_blocks != 0 && whole != 0) {
        const uint64_t low =
            (uint64_t)a[12] << 24 | (uint64_t)a[13] << 16 | (uint64_t)a[14] << 8 | (uint64_t)a[15];

        if (low + (uint64_t)whole <= 0xffffffffULL) {
            ccaes_impl()->ctr_blocks(key, a, whole, src, dst);
            off = whole * BLOCK;
        }
    }
    for (; off < nbytes; off += BLOCK) {
        size_t take = nbytes - off < BLOCK ? nbytes - off : BLOCK;

        ctr_block(nonce, nonce_len, l_minus_1, (uint64_t)(off / BLOCK + 1), a);
        ccaes_encrypt_block(key, a, stream);
        for (size_t i = 0; i < take; i++) {
            dst[off + i] = (unsigned char)(src[off + i] ^ stream[i]);
        }
    }
    cc_clear(sizeof(a), a);
    cc_clear(sizeof(stream), stream);
}

static int build_b0(unsigned char b0[BLOCK], const void *nonce, size_t nonce_len, size_t aad_len,
                    size_t nbytes, size_t tag_len, unsigned l_minus_1)
{
    memset(b0, 0, BLOCK);
    b0[0] = (unsigned char)((aad_len != 0 ? 0x40 : 0x00) | (((unsigned)(tag_len - 2) / 2) << 3) |
                            l_minus_1);
    memcpy(b0 + 1, nonce, nonce_len);
    for (size_t k = 0; k < 15 - nonce_len; k++) {
        b0[BLOCK - 1 - k] = (unsigned char)(nbytes >> (8 * k));
    }
    return 0;
}

static int ccm_core(int encrypt, size_t key_len, const void *key, const void *nonce,
                    size_t nonce_len, const void *aad, size_t aad_len, const void *in,
                    size_t nbytes, void *out, size_t tag_len)
{
    struct ccaes_key sched;
    unsigned char x[BLOCK], b0[BLOCK], a[BLOCK], stream[BLOCK];
    unsigned char want[BLOCK];
    const unsigned char *src = (const unsigned char *)in;
    const unsigned char *mac_in = src;
    unsigned char *dst = (unsigned char *)out;
    size_t l = 15 - nonce_len;
    uint64_t limit;
    int rc = 0;

    if (key == NULL || nonce == NULL || !tag_len_ok(tag_len) || nonce_len < 7 || nonce_len > 13 ||
        (nbytes != 0 && (in == NULL || out == NULL)) || (aad_len != 0 && aad == NULL)) {
        return -1;
    }
    if (key_len != 16 && key_len != 24 && key_len != 32) {
        return -1;
    }
    /* The payload and AAD lengths must fit in L bytes. */
    limit = l >= 8 ? UINT64_MAX : ((1ULL << (8 * l)) - 1);
    if ((uint64_t)nbytes > limit || (uint64_t)aad_len > limit ||
        (uint64_t)aad_len > 0xffffffffULL) {
        return -1;
    }

    ccaes_expand_key(&sched, key_len, key);
    build_b0(b0, nonce, nonce_len, aad_len, nbytes, tag_len, (unsigned)(l - 1));

    memset(x, 0, sizeof(x));
    mac_block(&sched, x, b0);

    if (aad_len != 0) {
        /* Only the two shortest AAD length encodings are needed here: the
         * kernel never passes more than 2^32-1 bytes of AAD. */
        unsigned char hdr[BLOCK];

        memset(hdr, 0, sizeof(hdr));
        if (aad_len < 0xff00u) {
            hdr[0] = (unsigned char)(aad_len >> 8);
            hdr[1] = (unsigned char)aad_len;

            memcpy(hdr + 2, aad, aad_len < BLOCK - 2 ? aad_len : BLOCK - 2);
            mac_block(&sched, x, hdr);
            if (aad_len > BLOCK - 2) {
                mac_data(&sched, x, (const unsigned char *)aad + (BLOCK - 2),
                         aad_len - (BLOCK - 2));
            }
        }
        else {
            hdr[0] = 0xff;
            hdr[1] = 0xfe;
            hdr[2] = (unsigned char)(aad_len >> 24);
            hdr[3] = (unsigned char)(aad_len >> 16);
            hdr[4] = (unsigned char)(aad_len >> 8);
            hdr[5] = (unsigned char)aad_len;

            mac_block(&sched, x, hdr);
            mac_data(&sched, x, (const unsigned char *)aad, aad_len);
        }
    }

    /* The CBC-MAC covers the plaintext, so it starts after the decrypt. */
    if (!encrypt) {
        ctr_crypt(&sched, (const unsigned char *)nonce, nonce_len, (unsigned)(l - 1), src, dst,
                  nbytes);
        mac_in = dst;
    }

    mac_data(&sched, x, mac_in, nbytes);

    /* Mask the tag with E(A_0). */
    ctr_block((const unsigned char *)nonce, nonce_len, (unsigned)(l - 1), 0, a);
    ccaes_encrypt_block(&sched, a, stream);
    for (size_t i = 0; i < tag_len; i++) {
        want[i] = (unsigned char)(x[i] ^ stream[i]);
    }

    if (encrypt) {
        ctr_crypt(&sched, (const unsigned char *)nonce, nonce_len, (unsigned)(l - 1), src, dst,
                  nbytes);
        memcpy(dst + nbytes, want, tag_len);
    }
    else if (cc_cmp_safe(tag_len, (const unsigned char *)in + nbytes, want) != 0) {
        cc_clear(nbytes, dst);
        rc = -1;
    }

    cc_clear(sizeof(sched), &sched);
    cc_clear(sizeof(x), x);
    cc_clear(sizeof(stream), stream);
    cc_clear(sizeof(want), want);
    return rc;
}

int ccm_encrypt(size_t key_len, const void *key, const void *nonce, size_t nonce_len,
                const void *aad, size_t aad_len, const void *in, size_t nbytes, void *out,
                size_t tag_len)
{
    return ccm_core(1, key_len, key, nonce, nonce_len, aad, aad_len, in, nbytes, out, tag_len);
}

int ccm_decrypt(size_t key_len, const void *key, const void *nonce, size_t nonce_len,
                const void *aad, size_t aad_len, const void *in, size_t nbytes, void *out,
                size_t tag_len)
{
    return ccm_core(0, key_len, key, nonce, nonce_len, aad, aad_len, in, nbytes, out, tag_len);
}
