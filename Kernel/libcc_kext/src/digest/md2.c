/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * MD2 (RFC 1319). The message is padded with i bytes of value i to a multiple
 * of 16 (§3.1), a 16-byte checksum is appended (§3.2), and the result is run
 * through 18 rounds of the 48-byte permutation (§3.4). The checksum is kept in
 * the second half of the 32-byte chaining value, beside the 16-byte state that
 * the digest is read from.
 */

#include <corecrypto/cc.h>
#include <corecrypto/ccasn1.h>
#include <corecrypto/ccdigest.h>
#include <corecrypto/ccmd2.h>

/* The permutation of 0..255 from RFC 1319 Appendix A, A.3. */
static const unsigned char md2_s[256] = {
    41,  46,  67,  201, 162, 216, 124, 1,   61,  54,  84,  161, 236, 240, 6,   19,  98,  167, 5,
    243, 192, 199, 115, 140, 152, 147, 43,  217, 188, 76,  130, 202, 30,  155, 87,  60,  253, 212,
    224, 22,  103, 66,  111, 24,  138, 23,  229, 18,  190, 78,  196, 214, 218, 158, 222, 73,  160,
    251, 245, 142, 187, 47,  238, 122, 169, 104, 121, 145, 21,  178, 7,   63,  148, 194, 16,  137,
    11,  34,  95,  33,  128, 127, 93,  154, 90,  144, 50,  39,  53,  62,  204, 231, 191, 247, 151,
    3,   255, 25,  48,  179, 72,  165, 181, 209, 215, 94,  146, 42,  172, 86,  170, 198, 79,  184,
    56,  210, 150, 164, 125, 182, 118, 252, 107, 226, 156, 116, 4,   241, 69,  157, 112, 89,  100,
    113, 135, 32,  134, 91,  207, 101, 230, 45,  168, 2,   27,  96,  37,  173, 174, 176, 185, 246,
    28,  70,  97,  105, 52,  64,  126, 15,  85,  71,  163, 35,  221, 81,  175, 58,  195, 92,  249,
    206, 186, 197, 234, 38,  44,  83,  13,  110, 133, 40,  132, 9,   211, 223, 205, 244, 65,  129,
    77,  82,  106, 220, 55,  200, 108, 193, 171, 250, 36,  225, 123, 8,   12,  189, 177, 74,  120,
    136, 149, 139, 227, 99,  232, 109, 233, 203, 213, 254, 59,  0,   29,  57,  242, 239, 183, 14,
    102, 88,  208, 228, 166, 119, 114, 248, 235, 117, 75,  10,  49,  68,  80,  180, 143, 237, 31,
    26,  219, 153, 141, 51,  159, 17,  131, 20,
};

/* CommonDigest.c saves a context by hand: 16 bytes at the start of the state
   and 16 at offset 48. So the state is the 48 bytes of RFC 1319, of which only
   the first 16 last from block to block, and the checksum after them. */
#define MD2_CHECKSUM 48
#define MD2_STATE_SIZE 64

static void md2_compress(ccdigest_state_t state, size_t nblocks, const void *data)
{
    const unsigned char *p = data;
    unsigned char *chain = (unsigned char *)state;
    unsigned char *checksum = chain + MD2_CHECKSUM;

    while (nblocks-- > 0) {
        unsigned char x[48];
        unsigned int t;

        for (int i = 0; i < 16; i++) {
            x[i] = chain[i];
            x[16 + i] = p[i];
            x[32 + i] = (unsigned char)(chain[i] ^ p[i]);
        }

        t = 0;
        for (int i = 0; i < 18; i++) {
            for (int j = 0; j < 48; j++) {
                x[j] = (unsigned char)(x[j] ^ md2_s[t]);
                t = x[j];
            }
            t = (t + (unsigned int)i) & 0xff;
        }

        for (int i = 0; i < 16; i++) {
            chain[i] = x[i];
        }

        /* L carries across blocks: at the start of a block it is the value
         * the previous block's last checksum byte left, which is exactly
         * checksum[15] (zero for the first block). */
        t = checksum[15];
        for (int i = 0; i < 16; i++) {
            checksum[i] = (unsigned char)(checksum[i] ^ md2_s[p[i] ^ t]);
            t = checksum[i];
        }

        p += 16;
    }
}

/* The initial state and checksum are both zero. */
static const unsigned char md2_iv[MD2_STATE_SIZE] = {0};

static void md2_final(const struct ccdigest_info *di, ccdigest_ctx_t ctx, unsigned char *out)
{
    unsigned char pad[16];
    unsigned char checksum[16];
    const unsigned char *state = (const unsigned char *)ccdigest_state(di, ctx);
    size_t used = ccdigest_num(di, ctx);
    size_t padlen = 16 - used;

    for (size_t i = 0; i < padlen; i++) {
        pad[i] = (unsigned char)padlen;
    }
    /* The checksum covers the padded message, not the message alone: the
     * padding block is processed first, then the checksum it produced is
     * appended as a final block (RFC 1319 steps 1-3). */
    ccdigest_update(di, ctx, padlen, pad);
    cc_memcpy(checksum, state + MD2_CHECKSUM, sizeof(checksum));
    ccdigest_update(di, ctx, sizeof(checksum), checksum);
    cc_memcpy(out, state, 16);
}

const struct ccdigest_info ccmd2_di = {
    .output_size = 16,
    .state_size = MD2_STATE_SIZE,
    .block_size = 16,
    .oid_size = CCASN1_OID_MD2_LEN,
    .oid = (const unsigned char *)CCASN1_OID_MD2,
    .compress = md2_compress,
    .final = md2_final,
    .initial_state = md2_iv,
};
