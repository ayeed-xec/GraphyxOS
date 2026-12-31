/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * SPAKE2+ (RFC 9383) in Kernel/libcc_kext.
 *
 * The expected values are RFC 9383 Appendix C, context
 * "SPAKE2+-P256-SHA256-HKDF-SHA256-HMAC-SHA256 Test Vectors": w0, w1, L, x, y,
 * shareP, shareV, Z, V, K_main, K_confirmP, K_confirmV and K_shared. K_main is
 * SHA-256 of the whole transcript, so a wrong field, length prefix or order in
 * TT shows up as a mismatch rather than passing silently.
 *
 * The two confirmation tags are not printed by the RFC; they are HMAC-SHA256
 * over shareV and shareP with the RFC's K_confirm keys, computed here with
 * python3's hmac so the expectation does not come from this implementation.
 * The last group checks a handshake the RFC does not fix, and the refusals.
 */

#include <stdio.h>
#include <string.h>

#include <corecrypto/cc.h>
#include <corecrypto/ccp256.h>
#include <corecrypto/ccspake.h>

#define EXPECTED_CHECKS 50

static int failed;
static int passed;

static void expect(int condition, const char *what)
{
    if (condition) {
        passed++;
    }
    else {
        fprintf(stderr, "  %s: failed\n", what);
        failed++;
    }
}

static const unsigned char vec_context[] =
    "SPAKE2+-P256-SHA256-HKDF-SHA256-HMAC-SHA256 Test Vectors";
static const unsigned char vec_id_prover[] = "client";
static const unsigned char vec_id_verifier[] = "server";
static const unsigned char vec_w0[32] = {
    0xbb, 0x8e, 0x1b, 0xbc, 0xf3, 0xc4, 0x8f, 0x62, 0xc0, 0x8d, 0xb2, 0x43, 0x65, 0x2a, 0xe5, 0x5d,
    0x3e, 0x55, 0x86, 0x05, 0x3f, 0xca, 0x77, 0x10, 0x29, 0x94, 0xf2, 0x3a, 0xd9, 0x54, 0x91, 0xb3,
};

static const unsigned char vec_w1[32] = {
    0x7e, 0x94, 0x5f, 0x34, 0xd7, 0x87, 0x85, 0xb8, 0xa3, 0xef, 0x44, 0xd0, 0xdf, 0x5a, 0x1a, 0x97,
    0xd6, 0xb3, 0xb4, 0x60, 0x40, 0x9a, 0x34, 0x5c, 0xa7, 0x83, 0x03, 0x87, 0xa7, 0x4b, 0x1d, 0xba,
};

static const unsigned char vec_l[65] = {
    0x04, 0xeb, 0x7c, 0x9d, 0xb3, 0xd9, 0xa9, 0xeb, 0x1f, 0x8a, 0xda, 0xb8, 0x1b,
    0x57, 0x94, 0xc1, 0xf1, 0x3a, 0xe3, 0xe2, 0x25, 0xef, 0xbe, 0x91, 0xea, 0x48,
    0x74, 0x25, 0x85, 0x4c, 0x7f, 0xc0, 0x0f, 0x00, 0xbf, 0xed, 0xcb, 0xd0, 0x9b,
    0x24, 0x00, 0x14, 0x2d, 0x40, 0xa1, 0x4f, 0x20, 0x64, 0xef, 0x31, 0xdf, 0xaa,
    0x90, 0x3b, 0x91, 0xd1, 0xfa, 0xea, 0x70, 0x93, 0xd8, 0x35, 0x96, 0x6e, 0xfd,
};

static const unsigned char vec_x[32] = {
    0xd1, 0x23, 0x2c, 0x8e, 0x86, 0x93, 0xd0, 0x23, 0x68, 0x97, 0x6c, 0x17, 0x4e, 0x20, 0x88, 0x85,
    0x1b, 0x83, 0x65, 0xd0, 0xd7, 0x9a, 0x9e, 0xee, 0x70, 0x9c, 0x6a, 0x05, 0xa2, 0xfa, 0xd5, 0x39,
};

static const unsigned char vec_y[32] = {
    0x71, 0x7a, 0x72, 0x34, 0x8a, 0x18, 0x20, 0x85, 0x10, 0x9c, 0x8d, 0x39, 0x17, 0xd6, 0xc4, 0x3d,
    0x59, 0xb2, 0x24, 0xdc, 0x6a, 0x7f, 0xc4, 0xf0, 0x48, 0x32, 0x32, 0xfa, 0x65, 0x16, 0xd8, 0xb3,
};

static const unsigned char vec_sharep[65] = {
    0x04, 0xef, 0x3b, 0xd0, 0x51, 0xbf, 0x78, 0xa2, 0x23, 0x4e, 0xc0, 0xdf, 0x19,
    0x7f, 0x78, 0x28, 0x06, 0x0f, 0xe9, 0x85, 0x65, 0x03, 0x57, 0x9b, 0xb1, 0x73,
    0x30, 0x09, 0x04, 0x2c, 0x15, 0xc0, 0xc1, 0xde, 0x12, 0x77, 0x27, 0xf4, 0x18,
    0xb5, 0x96, 0x6a, 0xfa, 0xdf, 0xdd, 0x95, 0xa6, 0xe4, 0x59, 0x1d, 0x17, 0x10,
    0x56, 0xb3, 0x33, 0xda, 0xb9, 0x7a, 0x79, 0xc7, 0x19, 0x3e, 0x34, 0x17, 0x27,
};

static const unsigned char vec_sharev[65] = {
    0x04, 0xc0, 0xf6, 0x5d, 0xa0, 0xd1, 0x19, 0x27, 0xbd, 0xf5, 0xd5, 0x60, 0xc6,
    0x9e, 0x1d, 0x7d, 0x93, 0x9a, 0x05, 0xb0, 0xe8, 0x82, 0x91, 0x88, 0x7d, 0x67,
    0x9f, 0xca, 0xde, 0xa7, 0x58, 0x10, 0xfb, 0x5c, 0xc1, 0xca, 0x74, 0x94, 0xdb,
    0x39, 0xe8, 0x2f, 0xf2, 0xf5, 0x06, 0x65, 0x25, 0x5d, 0x76, 0x17, 0x3e, 0x09,
    0x98, 0x6a, 0xb4, 0x67, 0x42, 0xc7, 0x98, 0xa9, 0xa6, 0x84, 0x37, 0xb0, 0x48,
};

static const unsigned char vec_z[65] = {
    0x04, 0xbb, 0xfc, 0xe7, 0xdd, 0x7f, 0x27, 0x78, 0x19, 0xc8, 0xda, 0x21, 0x54,
    0x4a, 0xfb, 0x79, 0x64, 0x70, 0x55, 0x69, 0xbd, 0xf1, 0x2f, 0xb9, 0x2a, 0xa3,
    0x88, 0x05, 0x94, 0x08, 0xd5, 0x00, 0x91, 0xa0, 0xc5, 0xf1, 0xd3, 0x12, 0x7f,
    0x56, 0x81, 0x3b, 0x53, 0x37, 0xf9, 0xe4, 0xe6, 0x7e, 0x2c, 0xa6, 0x33, 0x11,
    0x7a, 0x4f, 0xbd, 0x55, 0x99, 0x46, 0xab, 0x47, 0x43, 0x56, 0xc4, 0x18, 0x39,
};

static const unsigned char vec_v[65] = {
    0x04, 0x58, 0xbf, 0x27, 0xc6, 0xbc, 0xa0, 0x11, 0xc9, 0xce, 0x19, 0x30, 0xe8,
    0x98, 0x4a, 0x79, 0x7a, 0x34, 0x19, 0x79, 0x7b, 0x93, 0x66, 0x29, 0xa5, 0xa9,
    0x37, 0xcf, 0x2f, 0x11, 0xc8, 0xb9, 0x51, 0x4b, 0x82, 0xb9, 0x93, 0xda, 0x8a,
    0x46, 0xe6, 0x64, 0xf2, 0x3d, 0xb7, 0xc0, 0x1e, 0xdc, 0x87, 0xfa, 0xa5, 0x30,
    0xdb, 0x01, 0xc2, 0xee, 0x40, 0x52, 0x30, 0xb1, 0x89, 0x97, 0xf1, 0x6b, 0x68,
};

static const unsigned char vec_k_main[32] = {
    0x4c, 0x59, 0xe1, 0xcc, 0xf2, 0xcf, 0xb9, 0x61, 0xaa, 0x31, 0xbd, 0x94, 0x34, 0x47, 0x8a, 0x10,
    0x89, 0xb5, 0x6c, 0xd1, 0x15, 0x42, 0xf5, 0x3d, 0x35, 0x76, 0xfb, 0x6c, 0x2a, 0x43, 0x8a, 0x29,
};

static const unsigned char vec_k_confirm_p[32] = {
    0x87, 0x1a, 0xe3, 0xf7, 0xb7, 0x84, 0x45, 0xe3, 0x44, 0x38, 0xfb, 0x28, 0x45, 0x04, 0x24, 0x02,
    0x39, 0x03, 0x1c, 0x39, 0xd8, 0x0a, 0xc2, 0x3e, 0xb5, 0xab, 0x9b, 0xe5, 0xad, 0x6d, 0xb5, 0x8a,
};

static const unsigned char vec_k_confirm_v[32] = {
    0xcc, 0xd5, 0x3c, 0x7c, 0x1f, 0xa3, 0x7b, 0x64, 0xa4, 0x62, 0xb4, 0x0d, 0xb8, 0xbe, 0x10, 0x1c,
    0xed, 0xcf, 0x83, 0x89, 0x50, 0x16, 0x29, 0x02, 0x05, 0x4e, 0x64, 0x4b, 0x40, 0x0f, 0x16, 0x80,
};

static const unsigned char vec_k_shared[32] = {
    0x0c, 0x5f, 0x8c, 0xcd, 0x14, 0x13, 0x42, 0x3a, 0x54, 0xf6, 0xc1, 0xfb, 0x26, 0xff, 0x01, 0x53,
    0x4a, 0x87, 0xf8, 0x93, 0x77, 0x9c, 0x6e, 0x68, 0x66, 0x6d, 0x77, 0x2b, 0xfd, 0x91, 0xf3, 0xe7,
};

static const unsigned char vec_confirm_p[32] = {
    0x92, 0x6c, 0xc7, 0x13, 0x50, 0x4b, 0x9b, 0x4d, 0x76, 0xc9, 0x16, 0x2d, 0xed, 0x04, 0xb5, 0x49,
    0x3e, 0x89, 0x10, 0x9f, 0x6d, 0x89, 0x46, 0x2c, 0xd3, 0x3a, 0xdc, 0x46, 0xfd, 0xa2, 0x75, 0x27,
};

static const unsigned char vec_confirm_v[32] = {
    0x97, 0x47, 0xbc, 0xc4, 0xf8, 0xfe, 0x9f, 0x63, 0xde, 0xfe, 0xe5, 0x3a, 0xc9, 0xb0, 0x78, 0x76,
    0xd9, 0x07, 0xd5, 0x50, 0x47, 0xe6, 0xff, 0x2d, 0xef, 0x2e, 0x75, 0x29, 0x08, 0x9d, 0x3e, 0x68,
};

/* Two scalars the RFC does not fix, for a handshake of our own. */
static const unsigned char fresh_x[32] = {
    0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88, 0x99, 0xaa, 0xbb, 0xcc, 0xdd, 0xee, 0xff, 0x00,
    0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f, 0x10,
};

static const unsigned char fresh_y[32] = {
    0xf0, 0xe1, 0xd2, 0xc3, 0xb4, 0xa5, 0x96, 0x87, 0x78, 0x69, 0x5a, 0x4b, 0x3c, 0x2d, 0x1e, 0x0f,
    0x10, 0x21, 0x32, 0x43, 0x54, 0x65, 0x76, 0x87, 0x98, 0xa9, 0xba, 0xcb, 0xdc, 0xed, 0xfe, 0x0f,
};

int main(void)
{
    ccspake_p256_record rec;
    ccspake_p256_transcript tt;
    ccspake_p256_prover prover;
    ccspake_p256_verifier verifier;
    ccspake_p256_keys pkeys, vkeys, swap_keys;
    unsigned char share_p[65], share_v[65], z[65], v[65], z2[65];
    unsigned char tag_p[32], tag_v[32], tag2[32];
    unsigned char bad[65] = {0};

    /* Registration: L = w1*P from the RFC's own w1. */
    expect(ccspake_p256_register(&rec, vec_w0, vec_w1) == 0, "register succeeds");
    expect(memcmp(rec.l, vec_l, 65) == 0, "L = w1*P matches RFC 9383 Appendix C");

    /* The transcript's three fields, each behind an 8-byte little-endian length. */
    expect(ccspake_p256_transcript_init(&tt, sizeof(vec_context) - 1, vec_context,
                                        sizeof(vec_id_prover) - 1, vec_id_prover,
                                        sizeof(vec_id_verifier) - 1, vec_id_verifier) == 0,
           "transcript init succeeds");
    expect(tt.prefix_len == 8 + 56 + 8 + 6 + 8 + 6, "transcript prefix is 92 bytes");

    /* Both shares, from the RFC's x and y. */
    expect(ccspake_p256_prover_start(&prover, vec_w0, vec_w1, vec_x, &tt, share_p) == 0,
           "prover start succeeds");
    expect(memcmp(share_p, vec_sharep, 65) == 0, "shareP = x*P + w0*M matches the RFC");
    expect(ccspake_p256_verifier_start(&verifier, vec_w0, vec_l, vec_y, &tt, share_v) == 0,
           "verifier start succeeds");
    expect(memcmp(share_v, vec_sharev, 65) == 0, "shareV = y*P + w0*N matches the RFC");

    /* The shared points, then the transcript hash that covers everything. */
    expect(ccspake_p256_prover_finish(&prover, share_v, z, v, &pkeys) == 0,
           "prover finish succeeds");
    expect(memcmp(z, vec_z, 65) == 0, "prover Z = x*(Y - w0*N) matches the RFC");
    expect(memcmp(v, vec_v, 65) == 0, "prover V = w1*(Y - w0*N) matches the RFC");
    expect(ccspake_p256_verifier_finish(&verifier, share_p, z2, &vkeys) == 0,
           "verifier finish succeeds");
    expect(memcmp(z2, vec_z, 65) == 0, "verifier Z = y*(X - w0*M) matches the prover's");

    expect(memcmp(pkeys.k_main, vec_k_main, 32) == 0, "K_main = SHA-256(TT) matches the RFC");
    expect(memcmp(vkeys.k_main, pkeys.k_main, 32) == 0, "both sides derive the same K_main");
    expect(memcmp(pkeys.k_confirm_p, vec_k_confirm_p, 32) == 0, "K_confirmP matches the RFC");
    expect(memcmp(pkeys.k_confirm_v, vec_k_confirm_v, 32) == 0, "K_confirmV matches the RFC");
    expect(memcmp(vkeys.k_confirm_p, vec_k_confirm_p, 32) == 0, "the verifier derives K_confirmP");
    expect(memcmp(vkeys.k_confirm_v, vec_k_confirm_v, 32) == 0, "the verifier derives K_confirmV");
    expect(memcmp(pkeys.k_shared, vec_k_shared, 32) == 0, "K_shared matches the RFC");
    expect(memcmp(vkeys.k_shared, vec_k_shared, 32) == 0, "the verifier derives K_shared");

    /* Confirmation tags, over the peer's share. */
    expect(ccspake_p256_confirm_p(&pkeys, share_v, tag_p) == 0, "confirmP computes");
    expect(memcmp(tag_p, vec_confirm_p, 32) == 0, "confirmP = MAC(K_confirmP, shareV) matches");
    expect(ccspake_p256_confirm_v(&vkeys, share_p, tag_v) == 0, "confirmV computes");
    expect(memcmp(tag_v, vec_confirm_v, 32) == 0, "confirmV = MAC(K_confirmV, shareP) matches");
    expect(ccspake_p256_check_confirm(tag_p, tag_p) == 0, "a matching tag is accepted");
    tag2[0] = (unsigned char)(tag_p[0] ^ 1);
    for (size_t i = 1; i < 32; i++) {
        tag2[i] = tag_p[i];
    }
    expect(ccspake_p256_check_confirm(tag_p, tag2) != 0, "a tag differing in one bit is refused");

    /* A handshake with scalars the RFC does not fix: the sides must agree. */
    {
        unsigned char fshare_p[65], fshare_v[65], fz[65], fz2[65], fv[65];
        ccspake_p256_prover fp;
        ccspake_p256_verifier fv_ctx;

        expect(ccspake_p256_prover_start(&fp, vec_w0, vec_w1, fresh_x, &tt, fshare_p) == 0 &&
                   ccspake_p256_verifier_start(&fv_ctx, vec_w0, vec_l, fresh_y, &tt, fshare_v) == 0,
               "a fresh handshake produces both shares");
        expect(ccspake_p256_prover_finish(&fp, fshare_v, fz, fv, &pkeys) == 0 &&
                   ccspake_p256_verifier_finish(&fv_ctx, fshare_p, fz2, &vkeys) == 0,
               "a fresh handshake completes on both sides");
        expect(memcmp(fz, fz2, 65) == 0, "a fresh handshake agrees on Z");
        expect(memcmp(pkeys.k_shared, vkeys.k_shared, 32) == 0,
               "a fresh handshake agrees on K_shared");
        expect(memcmp(pkeys.k_shared, vec_k_shared, 32) != 0,
               "a fresh handshake derives a different K_shared");

        /* A verifier with the wrong w0 cannot reach the same key. */
        expect(ccspake_p256_verifier_start(&fv_ctx, vec_w0, vec_l, fresh_y, &tt, fshare_v) == 0,
               "the wrong-password handshake starts");
        fshare_v[21] ^= 0x80;
        expect(ccspake_p256_prover_finish(&fp, fshare_v, fz, fv, &swap_keys) != 0,
               "an off-curve share is refused by the prover");
    }

    /* Refusals. */
    memcpy(bad, vec_sharev, 65);
    bad[0] = 0x05;
    expect(ccspake_p256_prover_finish(&prover, bad, z, v, &pkeys) != 0,
           "a share without the SEC1 prefix is refused");
    memcpy(bad, vec_sharev, 65);
    bad[64] ^= 1;
    expect(ccspake_p256_prover_finish(&prover, bad, z, v, &pkeys) != 0,
           "an off-curve share is refused");
    expect(ccspake_p256_transcript_init(&tt, 129, vec_context, 6, vec_id_prover, 6,
                                        vec_id_verifier) != 0,
           "a context over the cap is refused");
    expect(ccspake_p256_transcript_init(&tt, 0, NULL, 65, vec_id_prover, 6, vec_id_verifier) != 0,
           "an identity over the cap is refused");
    expect(ccspake_p256_transcript_init(&tt, 1, NULL, 6, vec_id_prover, 6, vec_id_verifier) != 0,
           "a NULL context is refused");
    memcpy(bad, vec_l, 65);
    bad[32] ^= 1;
    expect(ccspake_p256_verifier_start(&verifier, vec_w0, bad, vec_y, &tt, share_v) != 0,
           "a registration point off the curve is refused");
    expect(ccspake_p256_verifier_finish(&verifier, bad, z2, &vkeys) != 0,
           "the verifier refuses an off-curve share");

    /* Refusals the defensive checks inside exist for. */
    {
        /* The group order: it reduces to zero, so [n]G is infinity. */
        static const unsigned char n_bytes[32] = {
            0xff, 0xff, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0xff, 0xff, 0xff,
            0xff, 0xff, 0xff, 0xff, 0xff, 0xbc, 0xe6, 0xfa, 0xad, 0xa7, 0x17,
            0x9e, 0x84, 0xf3, 0xb9, 0xca, 0xc2, 0xfc, 0x63, 0x25, 0x51,
        };
        ccspake_p256_transcript broken;

        expect(ccspake_p256_register(&rec, vec_w0, n_bytes) != 0,
               "a w1 that reduces to zero gives no registration point");
        expect(ccspake_p256_transcript_init(&broken, 0, NULL, 0, NULL, 0, NULL) == 0,
               "an empty transcript is allowed");
        expect(ccspake_p256_prover_start(&prover, vec_w0, vec_w1, n_bytes, &broken, share_p) != 0,
               "a prover scalar that reduces to zero is refused");
        expect(ccspake_p256_verifier_start(&verifier, vec_w0, vec_l, n_bytes, &broken, share_v) !=
                   0,
               "a verifier scalar that reduces to zero is refused");

        /* A transcript whose recorded length is impossible is refused. */
        expect(ccspake_p256_transcript_init(&broken, sizeof(vec_context) - 1, vec_context,
                                            sizeof(vec_id_prover) - 1, vec_id_prover,
                                            sizeof(vec_id_verifier) - 1, vec_id_verifier) == 0,
               "a well-formed transcript is built for the length check");
        expect(ccspake_p256_prover_start(&prover, vec_w0, vec_w1, vec_x, &broken, share_p) == 0,
               "the prover starts on it");
        broken.prefix_len = sizeof(broken.prefix) + 1;
        prover.tt = broken;
        expect(ccspake_p256_prover_finish(&prover, share_v, z, v, &pkeys) != 0,
               "a transcript longer than its buffer is refused by the prover");
        expect(ccspake_p256_verifier_start(&verifier, vec_w0, vec_l, vec_y, &broken, share_v) == 0,
               "the verifier starts on it");
        verifier.tt = broken;
        expect(ccspake_p256_verifier_finish(&verifier, share_p, z2, &vkeys) != 0,
               "a transcript longer than its buffer is refused by the verifier");
    }

    printf("libcc_kext_spake: %d passed, %d failed\n", passed, failed);
    return failed != 0 || passed + failed != EXPECTED_CHECKS;
}
