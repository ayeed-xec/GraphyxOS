/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * SHA-256's compression function on the ARMv8 SHA2 extensions: four rounds per
 * pair of `sha256h`/`sha256h2`, with the state in the register layout those
 * instructions expect ({A,B,C,D} and {E,F,G,H}).
 *
 * The message schedule is widened too: `sha256su0`/`sha256su1` advance four
 * words at a time, so the sixteen groups of four rounds read their W from
 * registers instead of from a scalar w[64] the round groups would have to
 * reload. The recurrence is unchanged (FIPS 180-4 §6.2.2) and the portable
 * compression function stays the oracle the suite compares against.
 *
 * Compiles to nothing where the target has no SHA2 extensions; the seam decides
 * when `ccsha256_compress_ce()` may be selected.
 */

#include <corecrypto/ccdigest.h>

#if defined(__aarch64__)

#include <arm_neon.h>
#include <stdint.h>

#define SHA256_CE_TARGET __attribute__((target("+crypto")))

static const uint32_t k256[64] = {
    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u,
    0xab1c5ed5u, 0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu,
    0x9bdc06a7u, 0xc19bf174u, 0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu,
    0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau, 0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u,
    0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u, 0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu,
    0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u, 0xa2bfe8a1u, 0xa81a664bu,
    0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u, 0x19a4c116u,
    0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
    0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u,
    0xc67178f2u,
};

/* Four rounds: W = w + K, then the two halves of the round pair. */
#define SHA256_R4(w, k)                                                                            \
    do {                                                                                           \
        const uint32x4_t wk = vaddq_u32((w), vld1q_u32(&k256[k]));                                 \
        uint32x4_t prev;                                                                           \
        __asm__("mov %2.16b, %0.16b\n\t"                                                           \
                "sha256h %q0, %q1, %3.4s\n\t"                                                      \
                "sha256h2 %q1, %q2, %3.4s"                                                         \
                : "+w"(abcd), "+w"(efgh), "=&w"(prev)                                              \
                : "w"(wk));                                                                        \
    } while (0)

#define SHA256_NEXT(w0, w1, w2, w3) (w0) = vsha256su1q_u32(vsha256su0q_u32((w0), (w1)), (w2), (w3))

SHA256_CE_TARGET void ccsha256_compress_ce(ccdigest_state_t vstate, size_t nblocks,
                                           const void *vdata)
{
    uint32_t *state = (uint32_t *)vstate;
    const unsigned char *data = (const unsigned char *)vdata;
    uint32x4_t abcd = vld1q_u32(&state[0]);
    uint32x4_t efgh = vld1q_u32(&state[4]);

    while (nblocks-- != 0) {
        const uint32x4_t abcd0 = abcd;
        const uint32x4_t efgh0 = efgh;
        uint32x4_t w0 = vreinterpretq_u32_u8(vrev32q_u8(vld1q_u8(data + 0)));
        uint32x4_t w1 = vreinterpretq_u32_u8(vrev32q_u8(vld1q_u8(data + 16)));
        uint32x4_t w2 = vreinterpretq_u32_u8(vrev32q_u8(vld1q_u8(data + 32)));
        uint32x4_t w3 = vreinterpretq_u32_u8(vrev32q_u8(vld1q_u8(data + 48)));

        SHA256_R4(w0, 0);
        SHA256_R4(w1, 4);
        SHA256_R4(w2, 8);
        SHA256_R4(w3, 12);

        for (int k = 16; k < 64; k += 16) {
            SHA256_NEXT(w0, w1, w2, w3);
            SHA256_R4(w0, k + 0);
            SHA256_NEXT(w1, w2, w3, w0);
            SHA256_R4(w1, k + 4);
            SHA256_NEXT(w2, w3, w0, w1);
            SHA256_R4(w2, k + 8);
            SHA256_NEXT(w3, w0, w1, w2);
            SHA256_R4(w3, k + 12);
        }

        abcd = vaddq_u32(abcd, abcd0);
        efgh = vaddq_u32(efgh, efgh0);
        data += 64;
    }

    vst1q_u32(&state[0], abcd);
    vst1q_u32(&state[4], efgh);
}

/*
 * The name XNU's arm64 hibernation restore path calls directly
 * (osfmk/arm64/hibernate_restore.c), before CPU features have been probed. The
 * kernel's arm64 targets all have the SHA2 extensions, so it needs no seam.
 */
void AccelerateCrypto_SHA256_compress(ccdigest_state_t state, size_t nblocks, const void *data);

void AccelerateCrypto_SHA256_compress(ccdigest_state_t state, size_t nblocks, const void *data)
{
    ccsha256_compress_ce(state, nblocks, data);
}

#undef SHA256_R4
#undef SHA256_NEXT

#else /* !__aarch64__ */

typedef int cc_sha2_ce_unused;

#endif /* __aarch64__ */
