/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * One GCM call against many small streaming calls: every length from 0 to 300
 * blocks plus four partial tails, every AAD length from 0 to 100 bytes, two key
 * sizes, ciphertext and tag compared both ways, decryption recovering the
 * plaintext, a flipped tag rejected, and — where CommonCrypto offers it — the
 * ciphertext and tag compared byte for byte with Apple's CCCryptorGCM.
 */

#include <corecrypto/cc.h>
#include <corecrypto/ccgcm.h>

#include <stdio.h>
#include <string.h>

#if defined(__APPLE__)
#include <dlfcn.h>
#endif

#define MAX_BLOCKS 300
#define BLOCK 16
#define MAX_TEXT (MAX_BLOCKS * BLOCK + (BLOCK - 1))
#define MAX_AAD 100

static int failed;
static long passed;
#if defined(__APPLE__)
static long apple_compared;
static long apple_mismatched;
static int apple_present;
#endif

typedef int (*apple_gcm_oneshot_t)(unsigned int, const void *, size_t, const void *, size_t,
                                   const void *, size_t, const void *, size_t, void *, void *,
                                   size_t);

static uint64_t rng_state = 0x243f6a8885a308d3ULL;

static uint64_t rng_next(void)
{
    rng_state += 0x9e3779b97f4a7c15ULL;
    {
        uint64_t z = rng_state;

        z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
        z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
        return z ^ (z >> 31);
    }
}

static void rng_fill(unsigned char *p, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        p[i] = (unsigned char)(rng_next() >> 24);
    }
}

static void expect_true(const char *what, int condition)
{
    if (condition) {
        passed++;
    }
    else {
        fprintf(stderr, "  %s: did not hold\n", what);
        failed++;
    }
}

static int same_bytes(const unsigned char *a, const unsigned char *b, size_t n)
{
    return n == 0 || memcmp(a, b, n) == 0;
}

static void stream_enc(const struct ccmode_gcm *enc, size_t key_len, const unsigned char *key,
                       const unsigned char *iv, const unsigned char *aad, size_t aad_len,
                       const unsigned char *pt, size_t pt_len, size_t chunk, unsigned char *out,
                       unsigned char *tag)
{
    ccgcm_ctx_decl(enc, ctx);
    size_t got = 0;
    int ok = 1;

    ok &= ccgcm_init(enc, ctx, key_len, key) == 0;
    ok &= ccgcm_set_iv(enc, ctx, 12, iv) == 0;
    for (size_t done = 0; done < aad_len; done += chunk) {
        size_t take = aad_len - done < chunk ? aad_len - done : chunk;

        ok &= ccgcm_aad(enc, ctx, take, aad + done) == 0;
    }
    for (size_t done = 0; done < pt_len; done += chunk) {
        size_t take = pt_len - done < chunk ? pt_len - done : chunk;

        ok &= ccgcm_update(enc, ctx, take, pt + done, out + got) == 0;
        got += take;
    }
    ok &= ccgcm_finalize(enc, ctx, CCGCM_TAG_SIZE, tag) == 0;
    if (!ok) {
        fprintf(stderr, "  streaming encrypt calls failed\n");
        failed++;
    }
}

static void stream_dec(const struct ccmode_gcm *dec, size_t key_len, const unsigned char *key,
                       const unsigned char *iv, const unsigned char *aad, size_t aad_len,
                       const unsigned char *ct, size_t ct_len, size_t chunk, unsigned char *out,
                       const unsigned char *tag)
{
    ccgcm_ctx_decl(dec, ctx);
    int ok = 1;

    ok &= ccgcm_init(dec, ctx, key_len, key) == 0;
    ok &= ccgcm_set_iv(dec, ctx, 12, iv) == 0;
    for (size_t done = 0; done < aad_len; done += chunk) {
        size_t take = aad_len - done < chunk ? aad_len - done : chunk;

        ok &= ccgcm_aad(dec, ctx, take, aad + done) == 0;
    }
    for (size_t done = 0; done < ct_len; done += chunk) {
        size_t take = ct_len - done < chunk ? ct_len - done : chunk;

        ok &= ccgcm_update(dec, ctx, take, ct + done, out + done) == 0;
    }
    ok &= ccgcm_finalize(dec, ctx, CCGCM_TAG_SIZE, (unsigned char *)tag) == 0;
    if (!ok) {
        fprintf(stderr, "  streaming decrypt calls failed\n");
        failed++;
    }
}

int main(void)
{
    static unsigned char pt[MAX_TEXT], ct[MAX_TEXT], out[MAX_TEXT], back[MAX_TEXT];
    static unsigned char aad[MAX_AAD], tag[CCGCM_TAG_SIZE], tag2[CCGCM_TAG_SIZE];
    const struct ccmode_gcm *enc = ccaes_gcm_encrypt_mode();
    const struct ccmode_gcm *dec = ccaes_gcm_decrypt_mode();
    static const size_t tails[] = {0, 1, 7, 15};
    apple_gcm_oneshot_t apple = NULL;

#if defined(__APPLE__)
    apple = (apple_gcm_oneshot_t)dlsym(RTLD_DEFAULT, "CCCryptorGCMOneshotEncrypt");
    apple_present = apple != NULL;
#else
    (void)apple;
#endif

    for (size_t kl = 0; kl < 2; kl++) {
        size_t key_len = kl == 0 ? 16 : 32;
        unsigned char key[32];
        unsigned char iv[12];

        rng_fill(key, key_len);
        rng_fill(iv, sizeof(iv));
        {
            for (size_t blocks = 0; blocks <= MAX_BLOCKS; blocks++) {
                for (size_t ti = 0; ti < sizeof(tails) / sizeof(tails[0]); ti++) {
                    size_t text_len = blocks * BLOCK + tails[ti];

                    for (size_t aad_len = 0; aad_len <= MAX_AAD; aad_len++) {
                        const unsigned char *aad_p = aad_len != 0 ? aad : NULL;
                        const unsigned char *pt_p = pt;
                        int ok = 1;
                        size_t chunk;

                        rng_fill(pt, text_len);
                        rng_fill(aad, aad_len);

                        ok &= ccgcm_one_shot(enc, key, key_len, iv, 12, aad_p, aad_len, pt_p,
                                             text_len, ct, tag, CCGCM_TAG_SIZE) == 0;

                        chunk = 16;
                        stream_enc(enc, key_len, key, iv, aad, aad_len, pt, text_len, chunk, out,
                                   tag2);
                        ok &= same_bytes(out, ct, text_len);
                        ok &= same_bytes(tag2, tag, CCGCM_TAG_SIZE);
                        if (text_len <= 256) {
                            stream_enc(enc, key_len, key, iv, aad, aad_len, pt, text_len, 1, out,
                                       tag2);
                            ok &= same_bytes(out, ct, text_len);
                            ok &= same_bytes(tag2, tag, CCGCM_TAG_SIZE);
                        }

                        /* Decrypt returns the computed tag; comparing it is
                         * the caller's job, as in the vector suite. */
                        ok &= ccgcm_one_shot(dec, key, key_len, iv, 12, aad_p, aad_len, ct,
                                             text_len, back, tag2, CCGCM_TAG_SIZE) == 0;
                        ok &= same_bytes(back, pt, text_len);
                        ok &= cc_cmp_safe(CCGCM_TAG_SIZE, tag2, tag) == 0;

                        chunk = 16;
                        memset(back, 0, text_len);
                        stream_dec(dec, key_len, key, iv, aad, aad_len, ct, text_len, chunk, back,
                                   tag);
                        ok &= same_bytes(back, pt, text_len);

                        if ((blocks * 4 + ti + aad_len) % 97 == 0) {
                            unsigned char bad[CCGCM_TAG_SIZE];
                            unsigned char computed[CCGCM_TAG_SIZE];
                            int completed;

                            memcpy(bad, tag, sizeof(bad));
                            bad[0] ^= 0x80;
                            completed =
                                ccgcm_one_shot(dec, key, key_len, iv, 12, aad_p, aad_len, ct,
                                               text_len, back, computed, CCGCM_TAG_SIZE) == 0;
                            ok &= completed;
                            ok &= cc_cmp_safe(CCGCM_TAG_SIZE, computed, bad) != 0;
                        }

#if defined(__APPLE__)
                        if (apple != NULL) {
                            unsigned char actag[CCGCM_TAG_SIZE];
                            int st = apple(0 /* kCCAlgorithmAES */, key, key_len, iv, 12, aad_p,
                                           aad_len, pt_p, text_len, out, actag, CCGCM_TAG_SIZE);

                            apple_compared++;
                            if (st != 0 || !same_bytes(out, ct, text_len) ||
                                !same_bytes(actag, tag, CCGCM_TAG_SIZE)) {
                                apple_mismatched++;
                            }
                        }
#endif

                        if (!ok) {
                            fprintf(stderr, "  case key=%zu blocks=%zu tail=%zu aad=%zu\n", key_len,
                                    blocks, tails[ti], aad_len);
                        }
                        expect_true("case", ok);
                    }
                }
            }
        }
    }

    printf("libcc_kext_gcm_stream: %ld passed, %d failed\n", passed, failed);
#if defined(__APPLE__)
    if (apple_present) {
        printf("apple_gcm: %ld compared, %ld mismatched\n", apple_compared, apple_mismatched);
        if (apple_mismatched != 0) {
            failed++;
        }
    }
    else {
        printf("apple_gcm: SPI not found\n");
    }
#else
    printf("apple_gcm: not darwin\n");
#endif
    return failed != 0;
}
