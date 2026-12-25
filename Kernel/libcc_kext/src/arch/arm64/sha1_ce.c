/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * SHA-1's compression function on the ARMv8 SHA1 extensions: four rounds per
 * `sha1c`/`sha1p`/`sha1m` instruction (rounds 0-19 use C, 20-39 P, 40-59 M,
 * 60-79 P again), with E carried from one group to the next by `sha1h`, which
 * rotates the entering A left by thirty — exactly the E that group leaves.
 *
 * The message schedule runs on `sha1su0`/`sha1su1`. `sha1su0` returns, per lane,
 * the three of the four terms of W[i] that come from sixteen words back
 * ({Vd0^Vd2^Vm0, Vd1^Vd3^Vm1, Vd2^Vn0^Vm2, Vd3^Vn1^Vm3}); `sha1su1` rotates
 * each lane left one and adds lane 0's rotated value into lane 3 at distance
 * two, which is the term the group supplies itself. Four words therefore cost
 * two instructions from the previous four quadwords:
 *
 *   W[i..i+3] = sha1su1(sha1su0(W[i-16..i-13], W[i-12..i-9], W[i-8..i-5]),
 *                       W[i-4..i-1])
 *
 * Compiles to nothing where the target has no SHA1 extensions; the seam decides
 * when `ccsha1_compress_ce()` may be selected.
 */

#include <corecrypto/ccdigest.h>

#if defined(__aarch64__)

#include <arm_neon.h>
#include <stdint.h>

#define SHA1_CE_TARGET __attribute__((target("+crypto")))

/* FIPS 180-4 §4.2.1: one constant per twenty rounds. */
static const uint32_t sha1_k[4] = {0x5a827999u, 0x6ed9eba1u, 0x8f1bbcdcu, 0xca62c1d6u};

static uint32x4_t sha1_load_be(const unsigned char *p)
{
    return vreinterpretq_u32_u8(vrev32q_u8(vld1q_u8(p)));
}

#define SHA1_ROUND(op, wk)                                                                         \
    do {                                                                                           \
        const uint32x4_t wkv = (wk);                                                               \
        uint32x4_t prev, next;                                                                     \
        __asm__("mov %1.16b, %0.16b\n\t" op " %q0, %s3, %4.4s\n\t"                                 \
                "sha1h %s2, %s1"                                                                   \
                : "+w"(abcd), "=&w"(prev), "=&w"(next)                                             \
                : "w"(e), "w"(wkv));                                                               \
        e = next;                                                                                  \
    } while (0)

/*
 * `a` is the oldest of the four quadwords in the window; replacing it with the
 * group it produces keeps the window rotating through the same four registers,
 * so nothing is spilled and every index is a constant.
 */
#define SHA1_GROUP(op, a, b, c, d, kconst)                                                         \
    do {                                                                                           \
        a = vsha1su1q_u32(vsha1su0q_u32(a, b, c), d);                                              \
        SHA1_ROUND(op, vaddq_u32(a, vdupq_n_u32(kconst)));                                         \
    } while (0)

SHA1_CE_TARGET void ccsha1_compress_ce(ccdigest_state_t vstate, size_t nblocks, const void *vdata)
{
    uint32_t *state = (uint32_t *)vstate;
    const unsigned char *data = (const unsigned char *)vdata;
    uint32x4_t abcd = vld1q_u32(&state[0]);
    uint32x4_t e = vdupq_n_u32(state[4]);

    while (nblocks-- != 0) {
        const uint32x4_t abcd0 = abcd;
        const uint32x4_t e0 = e;
        uint32x4_t w0, w1, w2, w3;

        w0 = sha1_load_be(data);
        w1 = sha1_load_be(data + 16);
        w2 = sha1_load_be(data + 32);
        w3 = sha1_load_be(data + 48);

        /* groups 0-3: rounds 0-15, straight from the message */
        SHA1_ROUND("sha1c", vaddq_u32(w0, vdupq_n_u32(sha1_k[0])));
        SHA1_ROUND("sha1c", vaddq_u32(w1, vdupq_n_u32(sha1_k[0])));
        SHA1_ROUND("sha1c", vaddq_u32(w2, vdupq_n_u32(sha1_k[0])));
        SHA1_ROUND("sha1c", vaddq_u32(w3, vdupq_n_u32(sha1_k[0])));

        /*
         * groups 4-19: one group per four rounds, each replacing the oldest of
         * the four window registers, so the rotation is a cycle of four.
         */
        SHA1_GROUP("sha1c", w0, w1, w2, w3, sha1_k[0]);
        SHA1_GROUP("sha1p", w1, w2, w3, w0, sha1_k[1]);
        SHA1_GROUP("sha1p", w2, w3, w0, w1, sha1_k[1]);
        SHA1_GROUP("sha1p", w3, w0, w1, w2, sha1_k[1]);
        SHA1_GROUP("sha1p", w0, w1, w2, w3, sha1_k[1]);
        SHA1_GROUP("sha1p", w1, w2, w3, w0, sha1_k[1]);
        SHA1_GROUP("sha1m", w2, w3, w0, w1, sha1_k[2]);
        SHA1_GROUP("sha1m", w3, w0, w1, w2, sha1_k[2]);
        SHA1_GROUP("sha1m", w0, w1, w2, w3, sha1_k[2]);
        SHA1_GROUP("sha1m", w1, w2, w3, w0, sha1_k[2]);
        SHA1_GROUP("sha1m", w2, w3, w0, w1, sha1_k[2]);
        SHA1_GROUP("sha1p", w3, w0, w1, w2, sha1_k[3]);
        SHA1_GROUP("sha1p", w0, w1, w2, w3, sha1_k[3]);
        SHA1_GROUP("sha1p", w1, w2, w3, w0, sha1_k[3]);
        SHA1_GROUP("sha1p", w2, w3, w0, w1, sha1_k[3]);
        SHA1_GROUP("sha1p", w3, w0, w1, w2, sha1_k[3]);

        abcd = vaddq_u32(abcd, abcd0);
        e = vaddq_u32(e, e0);
        data += 64;
    }

    vst1q_u32(&state[0], abcd);
    state[4] = vgetq_lane_u32(e, 0);
}

#else /* !__aarch64__ */

typedef int cc_sha1_ce_unused;

#endif /* __aarch64__ */
