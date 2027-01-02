/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include <corecrypto/ccchacha20poly1305.h>
#include <corecrypto/ccpoly1305.h>

#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define MAXLEN 65553
#define SLACK 8

static uint64_t rng = 0x9e3779b97f4a7c15ULL;

static uint32_t rnd32(void)
{
    rng ^= rng << 13;
    rng ^= rng >> 7;
    rng ^= rng << 17;
    return (uint32_t)(rng >> 16);
}

static void rnd_bytes(unsigned char *p, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        p[i] = (unsigned char)rnd32();
    }
}

static int chunked(const struct ccmode_chacha20poly1305 *mode, const unsigned char *key,
                   const unsigned char *nonce, const unsigned char *aad, size_t aad_len,
                   const unsigned char *in, size_t len, unsigned char *out, unsigned char *tag)
{
    struct ccchacha20poly1305_ctx ctx;
    size_t done = 0;
    int rc;

    rc = mode->setkey(mode, &ctx, CCCHACHA20POLY1305_KEY_SIZE, key);
    rc |= mode->set_iv(mode, &ctx, nonce);
    rc |= mode->aad(mode, &ctx, aad_len / 2, aad);
    rc |= mode->aad(mode, &ctx, aad_len - aad_len / 2, aad + aad_len / 2);
    while (done < len) {
        const size_t left = len - done;
        size_t take = (rnd32() & 3) == 0 ? rnd32() % 17 : rnd32() % 700;

        if (take > left || (rnd32() & 7) == 0) {
            take = left;
        }
        rc |= mode->crypt(mode, &ctx, take, in + done, out + done);
        done += take;
    }
    rc |= mode->finalize(mode, &ctx, CCCHACHA20POLY1305_TAG_SIZE, tag);
    return rc;
}

static int one_length(size_t len)
{
    static unsigned char plain[MAXLEN + SLACK], cipher[MAXLEN + SLACK], again[MAXLEN + SLACK];
    static unsigned char back[MAXLEN + SLACK];
    const struct ccmode_chacha20poly1305 *enc = ccchacha20poly1305_encrypt_mode();
    const struct ccmode_chacha20poly1305 *dec = ccchacha20poly1305_decrypt_mode();
    unsigned char key[CCCHACHA20POLY1305_KEY_SIZE], nonce[CCCHACHA20POLY1305_NONCE_SIZE];
    unsigned char aad[48], tag[16], tag2[16], tag3[16];
    const size_t aad_len = len % 34;
    const size_t in_off = len % 5;
    const size_t out_off = (len / 5) % 7;
    int bad = 0;

    rnd_bytes(key, sizeof(key));
    rnd_bytes(nonce, sizeof(nonce));
    rnd_bytes(aad, sizeof(aad));
    rnd_bytes(plain + in_off, len);

    bad |= ccchacha20poly1305_one_shot(enc, key, sizeof(key), nonce, aad, aad_len, plain + in_off,
                                       len, cipher + out_off, tag, sizeof(tag)) != 0;
    bad |= chunked(enc, key, nonce, aad, aad_len, plain + in_off, len, again + 1, tag2) != 0;
    bad |= memcmp(cipher + out_off, again + 1, len) != 0;
    bad |= memcmp(tag, tag2, sizeof(tag)) != 0;

    memcpy(back + 3, cipher + out_off, len);
    memcpy(tag3, tag, sizeof(tag3)); /* decryption compares the tag it is given */
    bad |= chunked(dec, key, nonce, aad, aad_len, back + 3, len, back + 3, tag3) != 0;
    bad |= memcmp(back + 3, plain + in_off, len) != 0;
    bad |= memcmp(tag, tag3, sizeof(tag)) != 0;

    memcpy(again + 2, cipher + out_off, len);
    memcpy(tag2, tag, sizeof(tag2));
    bad |= ccchacha20poly1305_one_shot(dec, key, sizeof(key), nonce, aad, aad_len, again + 2, len,
                                       again + 2, tag2, sizeof(tag2)) != 0;
    bad |= memcmp(again + 2, plain + in_off, len) != 0;
    bad |= memcmp(tag, tag2, sizeof(tag)) != 0;

    fwrite(cipher + out_off, 1, len, stdout);
    fwrite(tag, 1, sizeof(tag), stdout);
    if (bad) {
        fprintf(stderr, "libcc_kext_chapoly_diff: self-check failed at %zu bytes\n", len);
    }
    return bad;
}

static int mac_alone(size_t len, int edge)
{
    static unsigned char msg[MAXLEN + SLACK];
    struct ccpoly1305_ctx ctx;
    unsigned char key[32], tag[16], tag2[16];
    const size_t off = len % 7;
    size_t done = 0;
    int bad;

    rnd_bytes(key, sizeof(key));
    rnd_bytes(msg + off, len);
    if (edge) {
        memset(key, 0xff, sizeof(key));
        memset(msg + off, 0xff, len);
    }
    ccpoly1305_init(&ctx, key);
    ccpoly1305_update(&ctx, len, msg + off);
    ccpoly1305_finalize(&ctx, tag);

    ccpoly1305_init(&ctx, key);
    while (done < len) {
        const size_t left = len - done;
        size_t take = (rnd32() & 3) == 0 ? rnd32() % 17 : rnd32() % 700;

        if (take > left || (rnd32() & 7) == 0) {
            take = left;
        }
        ccpoly1305_update(&ctx, take, msg + off + done);
        done += take;
    }
    ccpoly1305_finalize(&ctx, tag2);
    bad = memcmp(tag, tag2, sizeof(tag)) != 0;
    fwrite(tag, 1, sizeof(tag), stdout);
    if (bad) {
        fprintf(stderr, "libcc_kext_chapoly_diff: mac in pieces differs at %zu bytes\n", len);
    }
    return bad;
}

#define SHARED_ROUNDS 200000

struct shared_job {
    unsigned char key[32];
    unsigned char msg[256];
    unsigned char want[16];
    unsigned long wrong;
};

static void shared_tag(const struct shared_job *job, unsigned char tag[16])
{
    struct ccpoly1305_ctx ctx;

    ccpoly1305_init(&ctx, job->key);
    ccpoly1305_update(&ctx, sizeof(job->msg), job->msg);
    ccpoly1305_finalize(&ctx, tag);
}

static void *shared_worker(void *arg)
{
    struct shared_job *job = arg;

    for (unsigned round = 0; round < SHARED_ROUNDS; round++) {
        unsigned char tag[16];

        shared_tag(job, tag);
        if (memcmp(tag, job->want, sizeof(tag)) != 0) {
            job->wrong++;
        }
    }
    return NULL;
}

static int two_keys_at_once(void)
{
    static struct shared_job jobs[2];
    pthread_t threads[2];

    for (unsigned j = 0; j < 2; j++) {
        for (size_t i = 0; i < sizeof(jobs[j].key); i++) {
            jobs[j].key[i] = (unsigned char)(17 * i + 101 * j + 3);
        }
        for (size_t i = 0; i < sizeof(jobs[j].msg); i++) {
            jobs[j].msg[i] = (unsigned char)(29 * i + 7 * j);
        }
        jobs[j].wrong = 0;
        shared_tag(&jobs[j], jobs[j].want);
    }
    for (unsigned j = 0; j < 2; j++) {
        if (pthread_create(&threads[j], NULL, shared_worker, &jobs[j]) != 0) {
            fprintf(stderr, "libcc_kext_chapoly_diff: no thread\n");
            return 1;
        }
    }
    for (unsigned j = 0; j < 2; j++) {
        pthread_join(threads[j], NULL);
    }
    if (jobs[0].wrong != 0 || jobs[1].wrong != 0) {
        fprintf(stderr, "libcc_kext_chapoly_diff: %lu and %lu wrong tags with two keys at once\n",
                jobs[0].wrong, jobs[1].wrong);
        return 1;
    }
    return 0;
}

int main(void)
{
    static const size_t extra[] = {1025, 1087, 1088, 1089, 1151, 1536,  2047,  2048,  2049,
                                   3071, 4096, 4097, 8191, 8192, 16385, 32767, MAXLEN};
    int bad = 0;

    for (size_t len = 0; len <= 1024; len++) {
        bad |= one_length(len);
    }
    for (size_t i = 0; i < sizeof(extra) / sizeof(extra[0]); i++) {
        bad |= one_length(extra[i]);
    }
    for (size_t len = 0; len <= 1024; len++) {
        bad |= mac_alone(len, 0);
        bad |= mac_alone(len, 1);
    }
    for (size_t i = 0; i < sizeof(extra) / sizeof(extra[0]); i++) {
        bad |= mac_alone(extra[i], 0);
        bad |= mac_alone(extra[i], 1);
    }
    bad |= two_keys_at_once();
    return bad;
}
