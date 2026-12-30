/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * AES-GCM and AES-GMAC as xnu's IPsec sends and receives them (RFC 4106,
 * RFC 4543). xnu's own libkern/crypto/corecrypto_aes.c is compiled unmodified
 * and called in the order of bsd/netinet6/esp_rijndael.c: esp_gcm_schedule()
 * once, then esp_gcm_encrypt_aes() and its finish for each packet, where the
 * library makes the IV and the caller copies it into the packet.
 *
 * answers.h has what PyCryptodome and OpenSSL make of the same packets under
 * salt | IV, so agreeing with it means they would accept each one.
 */

#include <corecrypto/cckext.h>
#include <corecrypto/ccmode.h>
#include <corecrypto/ccsha.h>
#include <libkern/crypto/aes.h>

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <kern/debug.h>

#define PACKETS 600
#define MAX_BODY 1500
#define SALT_LEN 4
#define IV_LEN 8
#define NONCE_LEN (SALT_LEN + IV_LEN)
#define GUARD 0x5a

struct answer {
    int gmac;
    int key_len;
    unsigned char digest[32];
};

#include "answers.h"

/* xnu's register_crypto.c defines this. */
crypto_functions_t g_crypto_funcs;

static int passed;
static int failed;

static void ok(int cond, const char *what)
{
    if (cond) {
        passed++;
    }
    else {
        failed++;
        printf("FAIL: %s\n", what);
    }
}

void panic(const char *format, ...)
{
    va_list args;

    va_start(args, format);
    vfprintf(stderr, format, args);
    va_end(args);
    exit(1);
}

static const unsigned char salt[SALT_LEN] = {0xca, 0xfe, 0xba, 0xbe};
static const unsigned char start[IV_LEN] = {0x01, 0x02, 0x03, 0x04, 0xff, 0xff, 0xff, 0xf0};

/* One association: the packets that failed at each step, all expected 0. */
struct faults {
    int send;
    int guard;
    int salt;
    int repeat;
    int receive;
};

static void run(const struct answer *want, struct faults *bad)
{
    static unsigned char body[MAX_BODY], plain[MAX_BODY], back[MAX_BODY];
    static unsigned char seen[PACKETS + 1][IV_LEN];
    unsigned char key[32], digest[32], first[NONCE_LEN];
    ccgcm_ctx encrypt, decrypt;
    const struct ccdigest_info *di = ccsha256_di();
    ccdigest_di_decl(di, sum);

    for (size_t i = 0; i < sizeof(key); i++) {
        key[i] = (unsigned char)(i + 1);
    }
    memcpy(first, salt, SALT_LEN);
    memcpy(first + SALT_LEN, start, IV_LEN);
    memcpy(seen[0], start, IV_LEN);
    ccdigest_init(di, sum);

    /* esp_gcm_schedule() */
    ok(aes_decrypt_key_gcm(key, want->key_len, &decrypt) == 0 &&
           aes_encrypt_key_with_iv_gcm(key, want->key_len, first, &encrypt) == 0 &&
           aes_encrypt_reset_gcm(&encrypt) == 0,
       "schedule");

    for (unsigned n = 1; n <= PACKETS; n++) {
        const unsigned size = (n * 37) % MAX_BODY + 1;
        const unsigned char header[8] = {
            0, 0, 0x10, 0x01, 0, 0, (unsigned char)(n >> 8), (unsigned char)n};
        unsigned char nonce[NONCE_LEN + 20], tag[16];
        int rc;

        for (unsigned i = 0; i < size; i++) {
            plain[i] = (unsigned char)(n + 7 * i);
        }
        memcpy(body, plain, size);
        memset(tag, 0, sizeof(tag));
        memset(nonce, GUARD, sizeof(nonce));

        /* esp_gcm_encrypt_aes(), esp_gcm_encrypt_finalize() */
        rc = aes_encrypt_reset_gcm(&encrypt);
        rc |= aes_encrypt_inc_iv_gcm(nonce, &encrypt);
        rc |= aes_encrypt_aad_gcm(header, sizeof(header), &encrypt);
        if (want->gmac) {
            rc |= aes_encrypt_aad_gcm(nonce + SALT_LEN, IV_LEN, &encrypt);
            rc |= aes_encrypt_aad_gcm(body, size, &encrypt);
        }
        else {
            /* two mbufs */
            rc |= aes_encrypt_gcm(body, size / 3, body, &encrypt);
            rc |= aes_encrypt_gcm(body + size / 3, size - size / 3, body + size / 3, &encrypt);
        }
        rc |= aes_encrypt_finalize_gcm(tag, sizeof(tag), &encrypt);
        bad->send += rc != 0;

        for (size_t i = NONCE_LEN; i < sizeof(nonce); i++) {
            if (nonce[i] != GUARD) {
                bad->guard++;
                break;
            }
        }
        bad->salt += memcmp(nonce, salt, SALT_LEN) != 0;
        memcpy(seen[n], nonce + SALT_LEN, IV_LEN);
        for (unsigned i = 0; i < n; i++) {
            if (memcmp(seen[i], seen[n], IV_LEN) == 0) {
                bad->repeat++;
                break;
            }
        }
        ccdigest_update(di, sum, IV_LEN, seen[n]);
        ccdigest_update(di, sum, size, body);
        ccdigest_update(di, sum, sizeof(tag), tag);

        /* esp_gcm_decrypt_aes(), which has the salt from the key and the IV
         * from the packet */
        memcpy(first + SALT_LEN, seen[n], IV_LEN);
        rc = aes_decrypt_set_iv_gcm(first, NONCE_LEN, &decrypt);
        rc |= aes_decrypt_aad_gcm(header, sizeof(header), &decrypt);
        if (want->gmac) {
            rc |= aes_decrypt_aad_gcm(first + SALT_LEN, IV_LEN, &decrypt);
            rc |= aes_decrypt_aad_gcm(body, size, &decrypt);
            memcpy(back, body, size);
        }
        else {
            rc |= aes_decrypt_gcm(body, size, back, &decrypt);
        }
        rc |= aes_decrypt_finalize_gcm(tag, sizeof(tag), &decrypt);
        bad->receive += rc != 0 || memcmp(back, plain, size) != 0;
    }

    ccdigest_final(di, sum, digest);
    ok(memcmp(digest, want->digest, sizeof(digest)) == 0,
       "the packets are the ones PyCryptodome and OpenSSL make");
}

int main(void)
{
    g_crypto_funcs = cckeckext_crypto_functions();

    for (size_t i = 0; i < sizeof(answers) / sizeof(answers[0]); i++) {
        struct faults bad = {0, 0, 0, 0, 0};

        run(&answers[i], &bad);
        ok(bad.send == 0, "every packet is sent");
        ok(bad.guard == 0, "12 bytes of nonce are written and no more");
        ok(bad.salt == 0, "the salt stays");
        ok(bad.repeat == 0, "no IV is used twice");
        ok(bad.receive == 0, "every packet is received");
        if (bad.send + bad.guard + bad.salt + bad.repeat + bad.receive != 0) {
            printf("  %s-%d, of %d packets: %d not sent, %d past the nonce, %d wrong salt, "
                   "%d repeated IV, %d not received\n",
                   answers[i].gmac ? "GMAC" : "GCM", answers[i].key_len * 8, PACKETS, bad.send,
                   bad.guard, bad.salt, bad.repeat, bad.receive);
        }
    }

    printf("libcc_kext_esp_gcm: %d passed, %d failed\n", passed, failed);
    return failed == 0 ? 0 : 1;
}
