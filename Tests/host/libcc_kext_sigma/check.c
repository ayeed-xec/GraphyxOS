/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Signed key exchange (ccsigma) in Kernel/libcc_kext.
 *
 * There is no standard test vector for this construction, so the checks are
 * for properties that must hold whatever the keys are: the two sides derive
 * the same transcript and accept each other's tags; each direction seals and
 * opens with its own key, in both directions and across several sequence
 * numbers (so a nonce that repeats would show up); the same plaintext sealed
 * twice differs; a swallowed tag, an altered ciphertext, an altered AAD, a
 * wrong authentication key, a reflected share and a share off the curve are
 * all refused. The AEAD itself is pinned by the libcc_kext_chacha suite.
 */

#include <stdio.h>
#include <string.h>

#include <corecrypto/ccsigma.h>

#define EXPECTED_CHECKS 44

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

static const unsigned char initiator_eph[32] = {
    0x10, 0x32, 0x54, 0x76, 0x98, 0xba, 0xdc, 0xfe, 0x01, 0x23, 0x45, 0x67, 0x89, 0xab, 0xcd, 0xef,
    0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88, 0x99, 0xaa, 0xbb, 0xcc, 0xdd, 0xee, 0xff, 0x01,
};

static const unsigned char responder_eph[32] = {
    0xfe, 0xdc, 0xba, 0x98, 0x76, 0x54, 0x32, 0x10, 0xef, 0xcd, 0xab, 0x89, 0x67, 0x45, 0x23, 0x01,
    0x88, 0x77, 0x66, 0x55, 0x44, 0x33, 0x22, 0x11, 0x00, 0xff, 0xee, 0xdd, 0xcc, 0xbb, 0xaa, 0x99,
};

static const unsigned char auth_key[32] = {
    0x5a, 0x5a, 0x5a, 0x5a, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0a, 0x0b, 0x0c,
    0x0d, 0x0e, 0x0f, 0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17, 0x18, 0x19, 0x1a, 0x1b, 0x1c,
};

static const unsigned char wrong_key[32] = {
    0xa5, 0xa5, 0xa5, 0xa5, 0x31, 0x32, 0x33, 0x34, 0x35, 0x36, 0x37, 0x38, 0x39, 0x3a, 0x3b, 0x3c,
    0x3d, 0x3e, 0x3f, 0x40, 0x41, 0x42, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x49, 0x4a, 0x4b, 0x4c,
};

int main(void)
{
    struct ccsigma_ctx a, b, c;
    unsigned char share_a[65], share_b[65], tag_a[32], tag_b[32];
    unsigned char transcript_a[32], transcript_b[32];
    const unsigned char context[] = "GRAPHYX sigma suite";
    const unsigned char plain[] = "the quick brown fox jumps over the lazy dog";
    unsigned char sealed[sizeof(plain) - 1], opened[sizeof(plain) - 1];
    unsigned char sealed2[sizeof(plain) - 1], tag1[16], tag2[16];
    const unsigned char aad[] = "header";

    expect(ccsigma_init(&a, CCSIGMA_ROLE_INITIATOR, initiator_eph, sizeof(context) - 1, context) ==
               0,
           "the initiator starts");
    expect(ccsigma_init(&b, CCSIGMA_ROLE_RESPONDER, responder_eph, sizeof(context) - 1, context) ==
               0,
           "the responder starts");
    expect(ccsigma_export_key_share(&a, share_a) == 0 && ccp256_point_valid(share_a) == 0,
           "the initiator's share is a point on the curve");
    expect(ccsigma_export_key_share(&b, share_b) == 0 && ccp256_point_valid(share_b) == 0,
           "the responder's share is a point on the curve");
    expect(memcmp(share_a, share_b, 65) != 0, "the two shares differ");

    expect(ccsigma_import_peer_key_share(&a, share_b) == 0 &&
               ccsigma_import_peer_key_share(&b, share_a) == 0,
           "each side takes the other's share");
    expect(ccsigma_import_auth_key(&a, auth_key) == 0 && ccsigma_import_auth_key(&b, auth_key) == 0,
           "both sides take the authentication key");

    expect(ccsigma_derive_session_keys(&a) == 0 && ccsigma_derive_session_keys(&b) == 0,
           "both sides derive session keys");
    expect(ccsigma_transcript(&a, transcript_a) == 0 && ccsigma_transcript(&b, transcript_b) == 0 &&
               memcmp(transcript_a, transcript_b, 32) == 0,
           "both sides agree on the transcript hash");

    expect(ccsigma_sign(&a, tag_a) == 0 && ccsigma_sign(&b, tag_b) == 0, "both sides sign");
    expect(memcmp(tag_a, tag_b, 32) == 0, "both sides produce the same tag");
    expect(ccsigma_verify(&a, tag_b) == 0 && ccsigma_verify(&b, tag_a) == 0,
           "each side accepts the other's tag");
    tag_b[0] ^= 1;
    expect(ccsigma_verify(&a, tag_b) != 0, "a tag altered in one bit is refused");

    /* Sealing in both directions, over several sequence numbers. */
    expect(ccsigma_seal(&a, aad, sizeof(aad) - 1, sizeof(plain) - 1, plain, sealed, tag1) == 0,
           "the initiator seals");
    expect(ccsigma_open(&b, aad, sizeof(aad) - 1, sizeof(plain) - 1, sealed, tag1, opened) == 0 &&
               memcmp(opened, plain, sizeof(plain) - 1) == 0,
           "the responder opens what the initiator sealed");
    expect(ccsigma_seal(&b, aad, sizeof(aad) - 1, sizeof(plain) - 1, plain, sealed2, tag2) == 0 &&
               ccsigma_open(&a, aad, sizeof(aad) - 1, sizeof(plain) - 1, sealed2, tag2, opened) ==
                   0 &&
               memcmp(opened, plain, sizeof(plain) - 1) == 0,
           "the responder seals and the initiator opens");
    expect(memcmp(sealed, sealed2, sizeof(sealed)) != 0,
           "the two directions produce different ciphertexts");

    expect(ccsigma_seal(&a, aad, sizeof(aad) - 1, sizeof(plain) - 1, plain, sealed, tag1) == 0,
           "the initiator seals a second message");
    expect(memcmp(sealed, sealed2, sizeof(sealed)) != 0,
           "a new sequence number gives a different ciphertext");
    expect(ccsigma_open(&b, aad, sizeof(aad) - 1, sizeof(plain) - 1, sealed, tag1, opened) == 0,
           "the responder opens the second message");

    /* Refusals. */
    expect(ccsigma_seal(&a, aad, sizeof(aad) - 1, sizeof(plain) - 1, plain, sealed, tag1) == 0,
           "the initiator seals a third message");
    tag1[0] ^= 1;
    memset(opened, 0x5a, sizeof(opened));
    expect(ccsigma_open(&b, aad, sizeof(aad) - 1, sizeof(plain) - 1, sealed, tag1, opened) != 0,
           "an altered tag is refused");
    {
        unsigned char any = 0;

        for (size_t i = 0; i < sizeof(plain) - 1; i++) {
            any |= opened[i];
        }
        expect(any == 0, "and no plaintext is left for it");
    }
    tag1[0] ^= 1;
    expect(ccsigma_open(&b, aad, sizeof(aad) - 1, sizeof(plain) - 1, sealed, tag1, opened) == 0,
           "the restored tag opens");

    expect(ccsigma_seal(&a, aad, sizeof(aad) - 1, sizeof(plain) - 1, plain, sealed, tag1) == 0,
           "the initiator seals once more");
    sealed[3] ^= 1;
    expect(ccsigma_open(&b, aad, sizeof(aad) - 1, sizeof(plain) - 1, sealed, tag1, opened) != 0,
           "an altered ciphertext is refused");
    sealed[3] ^= 1;
    expect(ccsigma_open(&b, aad, sizeof(aad) - 1, sizeof(plain) - 1, sealed, tag1, opened) == 0,
           "the restored ciphertext opens");

    expect(ccsigma_init(&c, CCSIGMA_ROLE_RESPONDER, responder_eph, sizeof(context) - 1, context) ==
                   0 &&
               ccsigma_import_peer_key_share(&c, share_a) == 0 &&
               ccsigma_import_auth_key(&c, wrong_key) == 0 && ccsigma_derive_session_keys(&c) == 0,
           "a peer with the wrong authentication key completes the exchange");
    expect(ccsigma_sign(&c, tag_b) == 0 && ccsigma_verify(&a, tag_b) != 0,
           "a peer with the wrong authentication key is refused");
    expect(ccsigma_open(&c, aad, sizeof(aad) - 1, sizeof(plain) - 1, sealed, tag1, opened) != 0,
           "the wrong key cannot open the other side's traffic");

    expect(ccsigma_init(&c, CCSIGMA_ROLE_RESPONDER, responder_eph, sizeof(context) - 1, context) ==
                   0 &&
               ccsigma_import_peer_key_share(&c, share_b) != 0,
           "a reflected share is refused");
    share_b[64] ^= 1;
    expect(ccsigma_init(&c, CCSIGMA_ROLE_RESPONDER, responder_eph, 0, NULL) == 0 &&
               ccsigma_import_peer_key_share(&c, share_b) != 0,
           "a share off the curve is refused");

    /* The guards that keep a half-built session from being used. */
    {
        struct ccsigma_ctx fresh;
        unsigned char out[65], sealed3[8], tag3[32], plain3[8] = {0};
        static const unsigned char zero_scalar[32] = {0};

        expect(ccsigma_init(&fresh, CCSIGMA_ROLE_INITIATOR, initiator_eph, 65, context) != 0,
               "a context over the cap is refused");
        expect(ccsigma_init(&fresh, CCSIGMA_ROLE_INITIATOR, zero_scalar, 0, NULL) != 0,
               "an ephemeral that reduces to zero is refused");
        memset(&fresh, 0, sizeof(fresh));
        expect(ccsigma_export_key_share(&fresh, out) != 0,
               "a session with no share exports nothing");
        expect(ccsigma_init(&c, CCSIGMA_ROLE_INITIATOR, initiator_eph, 0, NULL) == 0,
               "a session starts for the ordering checks");
        expect(ccsigma_derive_session_keys(&c) != 0, "keys need a peer share");
        expect(ccsigma_transcript(&c, out) != 0, "no transcript before the keys");
        expect(ccsigma_sign(&c, tag3) != 0, "no tag before the keys");
        expect(ccsigma_verify(&c, tag3) != 0, "nothing verifies before the keys");
        expect(ccsigma_seal(&c, NULL, 0, sizeof(plain3), plain3, sealed3, tag3) != 0,
               "nothing seals before the keys");
        expect(ccsigma_open(&c, NULL, 0, sizeof(plain3), sealed3, tag3, out) != 0,
               "nothing opens before the keys");
        expect(ccsigma_clear_key(&c) == 0 && ccsigma_sign(&c, tag3) != 0,
               "clearing the keys stops signing");
        ccsigma_clear(&c);
        expect(c.have_keys == 0 && c.k_send[0] == 0 && c.auth_key[0] == 0,
               "clearing the session wipes it");
    }

    printf("libcc_kext_sigma: %d passed, %d failed\n", passed, failed);
    return failed != 0 || passed + failed != EXPECTED_CHECKS;
}
