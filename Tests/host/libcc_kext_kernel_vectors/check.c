/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Runs the kernel build of libcc_kext with known values in xmm0 to xmm15 and looks whether they
 * are still there. A program that is in a system call has its own values in them (ADR-680).
 *
 * The lengths are long enough for every vector path to be taken if it were allowed.
 */

#include <corecrypto/ccaes.h>
#include <corecrypto/ccccm.h>
#include <corecrypto/ccchacha20poly1305_priv.h>
#include <corecrypto/ccdigest.h>
#include <corecrypto/ccgcm.h>
#include <corecrypto/cchmac.h>
#include <corecrypto/ccmd5.h>
#include <corecrypto/ccmode.h>
#include <corecrypto/ccmode_compat.h>
#include <corecrypto/ccsha2.h>
#include <corecrypto/ccsha3.h>
#include <corecrypto/ccxts.h>

#include <stdint.h>
#include <stdio.h>

/* The host's own use vector registers; the kernel's do not. */
void *memcpy(void *restrict to, const void *restrict from, size_t size)
{
    void *start = to;

    __asm__ __volatile__("rep movsb" : "+D"(to), "+S"(from), "+c"(size) : : "memory");
    return start;
}

void *memset(void *to, int value, size_t size)
{
    void *start = to;

    __asm__ __volatile__("rep stosb" : "+D"(to), "+c"(size) : "a"(value) : "memory");
    return start;
}

#define SIZE 4096

static unsigned char in[SIZE];
static unsigned char out[SIZE];
static unsigned char tag[16];
static unsigned char digest[64];
static const unsigned char key[32] = {1, 2, 3};
static const unsigned char other_key[32] = {4, 5, 6};
static const unsigned char iv[16] = {7, 8, 9};
static _Alignas(16) unsigned char context[16384]; /* of the algorithm that runs */
static int status;

static void nothing(void) {}

static void spoil(void)
{
    __asm__ __volatile__("pxor %%xmm9, %%xmm9" : : : "xmm9");
}

static void aes_ecb(void)
{
    const struct ccmode_ecb *mode = ccaes_ecb_encrypt_mode();
    ccecb_ctx *ctx = (void *)context;

    status |= mode->init(mode, ctx, 32, key);
    status |= mode->ecb(ctx, SIZE / 16, in, out);
}

static void aes_cbc(const struct ccmode_cbc *mode)
{
    cccbc_ctx *ctx = (void *)context;
    static _Alignas(16) unsigned char chain[16];

    memcpy(chain, iv, sizeof(iv));
    status |= mode->init(mode, ctx, 32, key);
    status |= mode->cbc(ctx, (void *)chain, SIZE / 16, in, out);
}

static void aes_cbc_encrypt(void)
{
    aes_cbc(cckeckext_aes_cbc_encrypt_mode());
}

static void aes_cbc_decrypt(void)
{
    aes_cbc(cckeckext_aes_cbc_decrypt_mode());
}

static void aes_ctr(void)
{
    const struct ccmode_ctr *mode = ccaes_ctr_crypt_mode();
    ccctr_ctx *ctx = (void *)context;

    status |= mode->init(mode, ctx, 32, key, iv);
    status |= mode->ctr(ctx, SIZE, in, out);
}

static void aes_ofb(void)
{
    const struct ccmode_ofb *mode = ccaes_ofb_crypt_mode();
    ccofb_ctx *ctx = (void *)context;

    status |= mode->init(mode, ctx, 32, key, iv);
    status |= mode->ofb(ctx, SIZE, in, out);
}

static void aes_xts(void)
{
    const struct ccmode_xts *mode = ccaes_xts_encrypt_mode();
    static _Alignas(16) unsigned char tweak[64];

    status |= mode->init(mode, context, 32, key, other_key);
    status |= mode->set_tweak(context, (void *)tweak, iv);
    mode->xts(context, (void *)tweak, SIZE / 16, in, out);
}

static void aes_ccm(void)
{
    const struct ccmode_ccm *mode = ccaes_ccm_encrypt_mode();
    ccccm_ctx *ctx = (void *)context;
    static ccccm_nonce nonce;

    status |= ccccm_init(mode, ctx, 32, key);
    status |= ccccm_set_iv(mode, ctx, &nonce, 12, iv, 16, 32, SIZE);
    status |= ccccm_cbcmac(mode, ctx, &nonce, 32, in);
    status |= ccccm_update(mode, ctx, &nonce, SIZE, in, out);
    status |= ccccm_finalize(mode, ctx, &nonce, tag);
}

static void aes_gcm_encrypt(void)
{
    status |=
        ccgcm_one_shot(ccaes_gcm_encrypt_mode(), 32, key, 12, iv, 64, in, SIZE, in, out, 16, tag);
}

/* What the one before it wrote, so the tag is right. */
static void aes_gcm_decrypt(void)
{
    status |=
        ccgcm_one_shot(ccaes_gcm_decrypt_mode(), 32, key, 12, iv, 64, in, SIZE, out, out, 16, tag);
}

static void chacha20_poly1305_encrypt(void)
{
    status |= ccchacha20poly1305_encrypt_oneshot(ccchacha20poly1305_info(), key, iv, 64, in, SIZE,
                                                 in, out, tag);
}

static void chacha20_poly1305_decrypt(void)
{
    status |= ccchacha20poly1305_decrypt_oneshot(ccchacha20poly1305_info(), key, iv, 64, in, SIZE,
                                                 out, out, tag);
}

static void md5(void)
{
    ccdigest(ccmd5_di(), SIZE, in, digest);
}

static void sha1(void)
{
    ccdigest(cckeckext_sha1_di(), SIZE, in, digest);
}

static void sha256(void)
{
    ccdigest(ccsha256_di(), SIZE, in, digest);
}

static void sha512(void)
{
    ccdigest(ccsha512_di(), SIZE, in, digest);
}

static void sha3_256(void)
{
    ccdigest(ccsha3_256_di(), SIZE, in, digest);
}

static void hmac_sha256(void)
{
    cchmac(ccsha256_di(), sizeof(key), key, SIZE, in, digest);
}

static const struct {
    const char *name;
    void (*run)(void);
} algorithms[] = {
    {"AES-ECB", aes_ecb},
    {"AES-CBC, encryption", aes_cbc_encrypt},
    {"AES-CBC, decryption", aes_cbc_decrypt},
    {"AES-CTR", aes_ctr},
    {"AES-OFB", aes_ofb},
    {"AES-XTS", aes_xts},
    {"AES-CCM", aes_ccm},
    {"AES-GCM, encryption", aes_gcm_encrypt},
    {"AES-GCM, decryption", aes_gcm_decrypt},
    {"ChaCha20-Poly1305, encryption", chacha20_poly1305_encrypt},
    {"ChaCha20-Poly1305, decryption", chacha20_poly1305_decrypt},
    {"MD5", md5},
    {"SHA-1", sha1},
    {"SHA-256", sha256},
    {"SHA-512", sha512},
    {"SHA3-256", sha3_256},
    {"HMAC-SHA-256", hmac_sha256},
};

#define COUNT (sizeof(algorithms) / sizeof(algorithms[0]))
#define EACH(op)                                                                                   \
    op(0) op(1) op(2) op(3) op(4) op(5) op(6) op(7) op(8) op(9) op(10) op(11) op(12) op(13) op(14) \
        op(15)
#define LOAD(n) "movdqu 16*" #n "(%%rbx), %%xmm" #n "\n\t"
#define STORE(n) "movdqu %%xmm" #n ", 256+16*" #n "(%%rbx)\n\t"

/* How many of the sixteen registers `run` changes. */
static int changed(void (*run)(void))
{
    static unsigned char values[512];
    int count = 0;

    for (size_t i = 0; i < 256; i++) {
        values[i] = (unsigned char)(i * 37 + 1);
    }
    /* This file has no red zone (-mno-red-zone), so a call from here is safe. */
    __asm__ __volatile__(EACH(LOAD) "movq %%rsp, %%r12\n\t"
                                    "andq $-16, %%rsp\n\t"
                                    "callq *%%rax\n\t"
                                    "movq %%r12, %%rsp\n\t" EACH(STORE)
                         : "+a"(run)
                         : "b"(values)
                         : "rcx", "rdx", "rsi", "rdi", "r8", "r9", "r10", "r11", "r12", "xmm0",
                           "xmm1", "xmm2", "xmm3", "xmm4", "xmm5", "xmm6", "xmm7", "xmm8", "xmm9",
                           "xmm10", "xmm11", "xmm12", "xmm13", "xmm14", "xmm15", "cc", "memory");
    for (size_t i = 0; i < 16; i++) {
        for (size_t j = 0; j < 16; j++) {
            if (values[16 * i + j] != values[256 + 16 * i + j]) {
                count++;
                break;
            }
        }
    }
    return count;
}

int main(void)
{
    unsigned bad = 0;

    if (changed(nothing) != 0 || changed(spoil) != 1) {
        printf("libcc_kext_kernel_vectors: the check itself does not work\n");
        return 1;
    }
    for (size_t i = 0; i < COUNT; i++) {
        int count;

        status = 0;
        count = changed(algorithms[i].run);
        if (status != 0) {
            printf("libcc_kext_kernel_vectors: %s failed\n", algorithms[i].name);
            return 1;
        }
        if (count != 0) {
            printf("libcc_kext_kernel_vectors: %s changed %d registers\n", algorithms[i].name,
                   count);
            bad++;
        }
    }
    printf("libcc_kext_kernel_vectors: %u of %zu algorithms use a vector register\n", bad, COUNT);
    return bad != 0;
}
