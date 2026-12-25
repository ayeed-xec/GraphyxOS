/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The cross-architecture differential corpus. For each primitive, a fixed-seed
 * stream of inputs -- every length 0..64, then 128, 256, 1024, 4096 and 65536,
 * at every input alignment 0..15, and for the hashes split at every offset --
 * is run through the public API and the outputs are folded into one SHA-256.
 * The digest printed for a primitive must not depend on which backend computed
 * it: the portable C, the arm64 kernels and an x86_64 build under Rosetta all
 * have to print the committed values in expected.txt.
 *
 * The inputs come from splitmix64 so they are the same on every architecture,
 * and the fold uses this tree's SHA-256, whose own KATs pin it.
 *
 * usage: check [--record]
 */

#include <corecrypto/ccaes.h>
#include <corecrypto/ccccm.h>
#include <corecrypto/ccchacha20poly1305.h>
#include <corecrypto/cccmac.h>
#include <corecrypto/ccdigest.h>
#include <corecrypto/cchmac.h>
#include <corecrypto/ccmode.h>
#include <corecrypto/ccsha.h>

#include <stdio.h>
#include <string.h>

#define MAXLEN (65536 + 32)

static unsigned char g_in[MAXLEN];
static unsigned char g_zero[MAXLEN];
static unsigned char g_out[MAXLEN + 64];
static unsigned char g_key[32];
static unsigned char g_iv[16];
static unsigned char g_acc[32];
static const struct ccdigest_info *g_di;
static ccdigest_di_decl(g_di, g_ctx);

static uint64_t g_seed;

static uint64_t splitmix(void)
{
    uint64_t z;

    g_seed += 0x9e3779b97f4a7c15ull;
    z = g_seed;
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
    return z ^ (z >> 31);
}

static void fill(unsigned char *p, size_t n)
{
    for (size_t i = 0; i < n; i += 8) {
        uint64_t v = splitmix();

        memcpy(p + i, &v, n - i < 8 ? n - i : 8);
    }
}

static void feed(const void *p, size_t n)
{
    ccdigest_update(g_di, g_ctx, n, p);
}

static void begin(const char *name)
{
    g_seed = 0x72617679full;
    fill(g_key, sizeof(g_key));
    fill(g_iv, sizeof(g_iv));
    fill(g_in, sizeof(g_in));
    ccdigest_init(g_di, g_ctx);
    printf("%s ", name);
    (void)fflush(stdout);
}

static void end(void)
{
    ccdigest_final(g_di, g_ctx, g_acc);
    for (size_t i = 0; i < sizeof(g_acc); i++) {
        printf("%02x", g_acc[i]);
    }
    printf("\n");
}

static size_t sizes[] = {0,  1,  2,  3,  4,  5,  6,  7,  8,  9,   10,  11,   12,   13,
                         14, 15, 16, 17, 18, 19, 20, 21, 22, 23,  24,  25,   26,   27,
                         28, 29, 30, 31, 32, 33, 34, 35, 36, 37,  38,  39,   40,   41,
                         42, 43, 44, 45, 46, 47, 48, 49, 50, 51,  52,  53,   54,   55,
                         56, 57, 58, 59, 60, 61, 62, 63, 64, 128, 256, 1024, 4096, 65536};
#define NSIZES (sizeof(sizes) / sizeof(sizes[0]))

static void hash_all(const struct ccdigest_info *di)
{
    for (size_t s = 0; s < NSIZES; s++) {
        size_t n = sizes[s];

        for (size_t a = 0; a < 16; a++) {
            unsigned char scratch[64];

            ccdigest(di, n, g_in + a, scratch);
            feed(scratch, di->output_size);
            if (n <= 64) {
                for (size_t split = 0; split <= n; split++) {
                    ccdigest_di_decl(di, ctx);

                    ccdigest_init(di, ctx);
                    ccdigest_update(di, ctx, split, g_in + a);
                    ccdigest_update(di, ctx, n - split, g_in + a + split);
                    ccdigest_final(di, ctx, scratch);
                    feed(scratch, di->output_size);
                }
            }
            else {
                size_t halves[4] = {n / 4, n / 2, (3 * n) / 4, n - 1};

                for (size_t h = 0; h < 4; h++) {
                    ccdigest_di_decl(di, ctx);

                    ccdigest_init(di, ctx);
                    ccdigest_update(di, ctx, halves[h], g_in + a);
                    ccdigest_update(di, ctx, n - halves[h], g_in + a + halves[h]);
                    ccdigest_final(di, ctx, scratch);
                    feed(scratch, di->output_size);
                }
            }
        }
    }
}

int main(int argc, char **argv)
{
    int record = argc > 1 && strcmp(argv[1], "--record") == 0;
    g_di = ccsha256_di();
    (void)record;

    begin("SHA-1");
    hash_all(ccsha1_di());
    end();

    begin("SHA-256");
    hash_all(ccsha256_di());
    end();

    begin("SHA-384");
    hash_all(ccsha384_di());
    end();

    begin("SHA-512");
    hash_all(ccsha512_di());
    end();

    begin("HMAC-SHA256");
    for (size_t s = 0; s < NSIZES; s++) {
        for (size_t a = 0; a < 16; a++) {
            cchmac(ccsha256_di(), sizeof(g_key), g_key, sizes[s], g_in + a, g_out);
            feed(g_out, ccsha256_di()->output_size);
        }
    }
    end();

    begin("AES-128-ECB");
    {
        const struct ccmode_ecb *mode = ccaes_ecb_encrypt_mode();

        for (size_t s = 0; s < NSIZES; s++) {
            for (size_t a = 0; a < 16; a++) {
                ccecb_ctx_decl(ccecb_context_size(mode), ctx);

                if (ccecb_init(mode, ctx, 16, g_key) != 0) {
                    return 1;
                }
                if (mode->ecb(ctx, sizes[s] / 16, g_in + a, g_out) != 0) {
                    return 1;
                }
                feed(g_out, sizes[s] & ~(size_t)15);
            }
        }
    }
    end();

    begin("AES-256-CBC");
    {
        const struct ccmode_cbc *mode = ccaes_cbc_encrypt_mode();

        for (size_t s = 0; s < NSIZES; s++) {
            for (size_t a = 0; a < 16; a++) {
                cccbc_ctx_decl(cccbc_context_size(mode), ctx);
                cccbc_iv_decl(cccbc_iv_n(mode), iv);

                if (cccbc_init(mode, ctx, 32, g_key) != 0) {
                    return 1;
                }
                cccbc_set_iv(mode, iv, g_iv);
                if (mode->crypt(mode, ctx, iv, sizes[s] / 16, g_in + a, g_out) != 0) {
                    return 1;
                }
                feed(g_out, sizes[s] & ~(size_t)15);
            }
        }
    }
    end();

    begin("AES-256-CTR");
    {
        const struct ccmode_ctr *mode = ccaes_ctr_crypt_mode();

        for (size_t s = 0; s < NSIZES; s++) {
            for (size_t a = 0; a < 16; a++) {
                ccctr_ctx_decl(ccctr_context_size(mode), ctx);
                ccctr_iv_decl(ccctr_iv_n(mode), iv);

                if (ccctr_init(mode, ctx, 32, g_key) != 0) {
                    return 1;
                }
                ccctr_set_ctr(mode, iv, g_iv);
                if (mode->crypt(mode, ctx, iv, sizes[s], g_in + a, g_out) != 0) {
                    return 1;
                }
                feed(g_out, sizes[s]);
            }
        }
    }
    end();

    begin("AES-256-GCM");
    for (size_t s = 0; s < NSIZES; s++) {
        for (size_t a = 0; a < 16; a++) {
            unsigned char tag[16];

            if (ccgcm_one_shot(ccaes_gcm_encrypt_mode(), g_key, 32, g_iv, 12, NULL, 0, g_in + a,
                               sizes[s], g_out, tag, sizeof(tag)) != 0) {
                return 1;
            }
            feed(g_out, sizes[s]);
            feed(tag, sizeof(tag));
        }
    }
    end();

    begin("AES-256-CMAC");
    for (size_t s = 0; s < NSIZES; s++) {
        for (size_t a = 0; a < 16; a++) {
            if (cccmac_one_shot(32, g_key, sizes[s], g_in + a, g_out) != 0) {
                return 1;
            }
            feed(g_out, 16);
        }
    }
    end();

    begin("AES-128-XTS");
    {
        const struct ccmode_xts *mode = ccaes_xts_encrypt_mode();

        for (size_t s = 0; s < NSIZES; s++) {
            if (sizes[s] < 16) {
                continue;
            }
            for (size_t a = 0; a < 16; a++) {
                ccxts_ctx_decl(ccxts_ctx_size(mode), ctx);
                ccxts_tweak_decl(ccxts_tweak_size(mode), tweak);

                if (ccxts_init(mode, ctx, 16, g_key, g_key + 16) != 0) {
                    return 1;
                }
                ccxts_set_tweak(mode, tweak, g_iv);
                ccxts_update(mode, ctx, tweak, sizes[s], g_in + a, g_out);
                feed(g_out, sizes[s]);
            }
        }
    }
    end();

    begin("ChaCha20-keystream");
    for (size_t s = 0; s < NSIZES; s++) {
        for (size_t a = 0; a < 16; a++) {
            struct ccchacha20_ctx ctx;

            if (ccchacha20_init(&ctx, 32, g_key) != 0 || ccchacha20_set_nonce(&ctx, g_iv) != 0 ||
                ccchacha20_set_counter(&ctx, 1) != 0 ||
                ccchacha20_crypt(&ctx, sizes[s], g_zero + a, g_out) != 0) {
                return 1;
            }
            feed(g_out, sizes[s]);
            memset(g_out, 0, sizes[s]);
            if (ccchacha20_init(&ctx, 32, g_key) != 0 || ccchacha20_set_nonce(&ctx, g_iv) != 0 ||
                ccchacha20_set_counter(&ctx, 1) != 0 ||
                ccchacha20_crypt(&ctx, sizes[s], g_out, g_out) != 0) {
                return 1;
            }
            feed(g_out, sizes[s]);
        }
    }
    end();

    begin("ChaCha20-Poly1305");
    for (size_t s = 0; s < NSIZES; s++) {
        for (size_t a = 0; a < 16; a++) {
            unsigned char tag[16];

            if (ccchacha20poly1305_one_shot(ccchacha20poly1305_encrypt_mode(), g_key, 32, g_iv,
                                            NULL, 0, g_in + a, sizes[s], g_out, tag,
                                            sizeof(tag)) != 0) {
                return 1;
            }
            feed(g_out, sizes[s]);
            feed(tag, sizeof(tag));
        }
    }
    end();

    return 0;
}
