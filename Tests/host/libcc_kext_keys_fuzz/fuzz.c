/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Every reader of keys, signatures and padded blocks in Kernel/libcc_kext on
 * bytes that nobody checked. The first byte of an input chooses the reader. The
 * rest has a block of its own, so that ASan sees a step past either end, and
 * what a reader takes has to be the one encoding of what it gives: written again
 * it is the same.
 *
 *   fuzz <rounds> <seed> seeds.txt     inputs of seeds.txt, then changed ones
 *   fuzz -w <directory> seeds.txt      the inputs as files, for libFuzzer
 *
 * seeds.txt has an input on each line in hexadecimal; # starts a comment.
 */

#include <corecrypto/ccder_decode_eckey.h>
#include <corecrypto/ccrng.h>
#include <corecrypto/ccrsa_priv.h>
#include <corecrypto/ccsha.h>

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

#define ROOM 4096

static unsigned long taken[16]; /* by each reader */

#define MUST(_c_)                                                                                  \
    do {                                                                                           \
        if (!(_c_)) {                                                                              \
            fprintf(stderr, "fuzz.c:%d: %s\n", __LINE__, #_c_);                                    \
            abort();                                                                               \
        }                                                                                          \
    } while (0)

static ccec_const_cp_t curve(unsigned i)
{
    static ccec_const_cp_t (*const curves[])(void) = {ccec_cp_256, ccec_cp_384, ccec_cp_521,
                                                      ccec_cp_224, ccec_cp_192};

    return curves[i % 5]();
}

/* Elements one behind the other, and those inside the constructed ones. */
static void read_elements(const uint8_t *der, const uint8_t *end, int depth)
{
    static const ccder_tag tags[] = {
        CCDER_CONSTRUCTED_SEQUENCE,
        CCDER_CONSTRUCTED_SET,
        CCDER_CONTEXT_SPECIFIC | CCDER_CONSTRUCTED,
        CCDER_CONTEXT_SPECIFIC | CCDER_CONSTRUCTED | 1,
        CCDER_APPLICATION | CCDER_CONSTRUCTED | 1,
        CCDER_INTEGER,
        CCDER_BIT_STRING,
        CCDER_OCTET_STRING,
        CCDER_OBJECT_IDENTIFIER,
        CCDER_NULL,
        CCDER_BOOLEAN,
        CCDER_CONTEXT_SPECIFIC | 201,
        CCDER_PRIVATE | 31,
    };

    while (der != end && depth < 20) {
        const uint8_t *body = NULL;
        ccder_tag tag = 0;
        size_t len = 0;
        uint8_t header[16];
        uint8_t *start;

        for (size_t i = 0; i < sizeof(tags) / sizeof(tags[0]) && body == NULL; i++) {
            tag = tags[i];
            body = ccder_decode_tl(tag, &len, der, end);
        }
        if (body == NULL) {
            return;
        }
        MUST(body > der && len <= (size_t)(end - body));
        start = ccder_encode_tl(tag, len, header, header + sizeof(header));
        MUST(start != NULL && header + sizeof(header) - start == body - der &&
             memcmp(start, der, (size_t)(body - der)) == 0);
        MUST(ccder_sizeof(tag, len) == (size_t)(body - der) + len);
        if ((tag & CCDER_CONSTRUCTED) != 0) {
            read_elements(body, body + len, depth + 1);
        }
        der = body + len;
        taken[0]++;
    }
}

static void read_signature(const uint8_t *der, size_t size)
{
    cc_unit r[9], s[9];
    uint8_t out[200];
    uint8_t *const out_end = out + sizeof(out);

    for (cc_size n = 1; n <= 9; n++) {
        const uint8_t *end = ccder_decode_seqii(n, r, s, der, der + size);
        uint8_t *start;

        if (end == NULL) {
            MUST(ccn_zero(n, r) != 0 && ccn_zero(n, s) != 0);
            continue;
        }
        start = ccder_encode_integer(n, s, out, out_end);
        start = ccder_encode_integer(n, r, out, start);
        start = ccder_encode_constructed_tl(CCDER_CONSTRUCTED_SEQUENCE, out_end, out, start);
        MUST(start != NULL && out_end - start == end - der &&
             memcmp(start, der, (size_t)(end - der)) == 0);
        taken[1]++;
    }
}

static void read_ec_file(const uint8_t *der, size_t size)
{
    ccoid_t oid = NULL;
    size_t n = 0;
    const int known = ccec_der_import_priv_keytype(size, der, &oid, &n) == CCERR_OK;

    if (known) {
        MUST(n != 0 && n < size);
        MUST(oid == NULL || (oid > der && oid + ccoid_size(oid) <= der + size));
        taken[2]++;
    }
    for (unsigned i = 0; i < 5; i++) {
        ccec_const_cp_t cp = curve(i);
        uint8_t x963[1 + 3 * 66];
        ccec_full_ctx_decl_cp(cp, key);
        ccec_full_ctx_decl_cp(cp, again);

        if (ccec_der_import_priv(cp, size, der, key) != CCERR_OK) {
            continue;
        }
        MUST(known && n == ccec_cp_prime_size(cp));
        ccec_x963_export(1, x963, key);
        /* The number stands behind two headers and the version. */
        MUST(memcmp(x963 + 1 + 2 * n, der + (der[1] == 0x81 ? 8 : 7), n) == 0);
        MUST(ccec_x963_import_priv(cp, 1 + 3 * n, x963, again) == CCERR_OK);
        taken[3]++;
    }
}

static void read_point(const uint8_t *in, size_t size)
{
    for (unsigned i = 0; i < 5; i++) {
        ccec_const_cp_t cp = curve(i);
        uint8_t out[1 + 3 * 66];
        ccec_full_ctx_decl_cp(cp, key);

        if (ccec_import_pub(cp, size, in, ccec_ctx_pub(key)) == CCERR_OK) {
            MUST(ccec_export_pub_size(ccec_ctx_pub(key)) == size &&
                 ccec_export_pub(ccec_ctx_pub(key), out) == CCERR_OK && memcmp(out, in, size) == 0);
            taken[4]++;
        }
        if (ccec_x963_import_priv(cp, size, in, key) == CCERR_OK) {
            ccec_x963_export(1, out, key);
            MUST(memcmp(out, in, size) == 0);
            taken[5]++;
        }
        if (ccec_compact_import_pub(cp, size, in, ccec_ctx_pub(key)) == CCERR_OK) {
            ccec_compact_export_pub(out, ccec_ctx_pub(key));
            MUST(memcmp(out, in, size) == 0);
            taken[6]++;
        }
    }
}

/* With the private number 1 or 2 anybody can make a wrapped key that is good. */
static void read_session_key(const uint8_t *in, size_t size)
{
    static const uint8_t fingerprint[20] = "a fingerprint";

    for (int p521 = 0; p521 < 2; p521++) {
        ccec_const_cp_t cp = p521 ? ccec_cp_521() : ccec_cp_256();
        const size_t bytes = ccec_cp_prime_size(cp);
        uint8_t file[80] = {0x30, 0, 2, 1, 1, 4, 0};
        uint8_t out[240], algorithm = 0;
        size_t len = sizeof(out);
        ccec_full_ctx_decl_cp(cp, key);

        file[1] = (uint8_t)(bytes + 5);
        file[6] = (uint8_t)bytes;
        file[6 + bytes] = 2;
        MUST(ccec_der_import_priv(cp, 7 + bytes, file, key) == CCERR_OK);
        if (ccec_rfc6637_unwrap_key(key, &len, out, 0, &algorithm,
                                    p521 ? &ccec_rfc6637_dh_curve_p521
                                         : &ccec_rfc6637_dh_curve_p256,
                                    p521 ? &ccec_rfc6637_unwrap_sha512_kek_aes256
                                         : &ccec_rfc6637_unwrap_sha256_kek_aes128,
                                    fingerprint, size, in) == CCERR_OK) {
            MUST(len != 0 && len + 2 + 1 + 2 * bytes + 1 + 8 < size);
            taken[7]++;
        }
        else {
            MUST(len == sizeof(out) && algorithm == 0);
        }
    }
}

/* The encoding is the only block that is taken. */
static void read_signature_block(const uint8_t *em, size_t size)
{
    static const uint8_t digest[32] = "a digest";
    const struct ccdigest_info *di = ccsha256_di();
    uint8_t want[ROOM];

    if (ccrsa_emsa_pkcs1v15_verify(size, em, 32, digest, CC_DIGEST_OID_SHA256) == CCERR_OK) {
        MUST(ccrsa_emsa_pkcs1v15_encode(size, want, 32, digest, CC_DIGEST_OID_SHA256) == CCERR_OK &&
             memcmp(want, em, size) == 0);
        taken[8]++;
    }
    for (size_t bits = size == 0 ? 0 : 8 * size - 8; bits < 8 * size; bits++) {
        for (size_t salt = 0; salt <= 32; salt += 32) {
            if (ccrsa_emsa_pss_decode(di, di, salt, 32, digest, bits, em) == CCERR_OK) {
                taken[9]++;
            }
        }
    }
}

static void read_message_block(const uint8_t *in, size_t size)
{
    cc_unit block[ROOM / sizeof(cc_unit)];
    uint8_t em[ROOM];

    if (size == 0 || ccn_read_uint(ccn_nof_size(size), block, size, in) != 0) {
        return;
    }
    for (int oaep = 0; oaep < 2; oaep++) {
        uint8_t *out = malloc(size);
        size_t len = size;

        MUST(out != NULL);
        if ((oaep ? ccrsa_oaep_decode(ccsha1_di(), &len, out, size, block)
                  : ccrsa_eme_pkcs1v15_decode(&len, out, size, block)) == CCERR_OK) {
            MUST(len <= size - (oaep ? 42 : 11));
            MUST(oaep || (in[0] == 0 && memcmp(in + size - len, out, len) == 0));
            MUST(oaep || (in[1] == 2 && in[size - len - 1] == 0 &&
                          memchr(in + 2, 0, size - len - 3) == NULL));
            /* No message without room for it. */
            if (len != 0) {
                len--;
                MUST((oaep
                          ? ccrsa_oaep_decode(ccsha1_di(), &len, em, size, block)
                          : ccrsa_eme_pkcs1v15_decode(&len, em, size, block)) == CCERR_RSA_PADDING);
            }
            taken[10 + oaep]++;
        }
        else {
            MUST(len == size);
        }
        free(out);
    }
}

static void read_rsa_file(const uint8_t *der, size_t size)
{
    cc_size n = ccrsa_import_pub_n(size, der);

    if (n != 0 && n <= ccn_nof(1088)) {
        ccrsa_pub_ctx_t pub = malloc(ccrsa_pub_ctx_size(ccn_sizeof_n(n)));

        MUST(pub != NULL);
        ccrsa_ctx_n(pub) = n;
        if (ccrsa_import_pub(pub, size, der) == CCERR_OK) {
            uint8_t out[ROOM];
            const size_t len = ccrsa_export_pub_size(pub);

            /* RSAPublicKey, or the same inside a SubjectPublicKeyInfo. */
            MUST(len <= size && ccrsa_export_pub(pub, len, out) == CCERR_OK);
            MUST(memmem(der, size, out, len) != NULL);
            taken[12]++;
        }
        free(pub);
    }
    n = ccrsa_import_priv_n(size, der);
    if (n != 0 && n <= ccn_nof(1088)) {
        ccrsa_full_ctx_t fk = malloc(ccrsa_full_ctx_size(ccn_sizeof_n(n)));

        MUST(fk != NULL);
        ccrsa_ctx_n(fk) = n;
        if (ccrsa_import_priv(fk, size, der) == CCERR_OK) {
            cc_unit x[ccn_nof(1088)];

            ccn_seti(n, x, 3);
            MUST(ccrsa_priv_crypt(fk, x, x) == CCERR_OK &&
                 ccrsa_pub_crypt(ccrsa_ctx_public(fk), x, x) == CCERR_OK && x[0] == 3);
            taken[13]++;
        }
        free(fk);
    }
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    uint8_t *in;

    if (size == 0 || size > ROOM) {
        return 0;
    }
    size--;
    in = malloc(size == 0 ? 1 : size);
    MUST(in != NULL);
    memcpy(in, data + 1, size);
    switch (data[0] % 8) {
    case 0:
        read_elements(in, in + size, 0);
        break;
    case 1:
        read_signature(in, size);
        break;
    case 2:
        read_ec_file(in, size);
        break;
    case 3:
        read_point(in, size);
        break;
    case 4:
        read_session_key(in, size);
        break;
    case 5:
        read_signature_block(in, size);
        break;
    case 6:
        read_message_block(in, size);
        break;
    default:
        read_rsa_file(in, size);
        break;
    }
    free(in);
    return 0;
}

#if !defined(FUZZ_NO_MAIN)

static uint64_t state;

/* splitmix64 */
static uint64_t draw(void)
{
    uint64_t z = (state += 0x9e3779b97f4a7c15);

    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9;
    z = (z ^ (z >> 27)) * 0x94d049bb133111eb;
    return z ^ (z >> 31);
}

static size_t below(size_t bound)
{
    return bound == 0 ? 0 : (size_t)(draw() % bound);
}

struct input {
    size_t size;
    uint8_t bytes[ROOM];
};
static struct input seeds[64];
static size_t count;

static void read_seeds(const char *path)
{
    static char line[2 * ROOM + 4];
    FILE *file = fopen(path, "r");

    MUST(file != NULL);
    while (fgets(line, sizeof(line), file) != NULL) {
        unsigned byte;

        if (line[0] == '#' || line[0] == '\n') {
            continue;
        }
        MUST(count < sizeof(seeds) / sizeof(seeds[0]));
        for (const char *p = line; sscanf(p, "%2x", &byte) == 1; p += 2) {
            seeds[count].bytes[seeds[count].size++] = (uint8_t)byte;
        }
        count++;
    }
    fclose(file);
    MUST(count != 0);
}

static void change(struct input *in)
{
    const size_t at = below(in->size);
    const size_t len = 1 + below(8);

    switch (below(8)) {
    case 0:
    case 1:
        in->bytes[at] ^= (uint8_t)(1 << below(8));
        break;
    case 2:
        in->bytes[at] = (uint8_t)draw();
        break;
    case 3: /* the front, where the lengths are */
        in->bytes[below(in->size < 12 ? in->size : 12)] += (uint8_t)(1 + below(3));
        break;
    case 4:
        in->size = 1 + at;
        break;
    case 5:
        if (in->size + len <= ROOM) {
            memmove(in->bytes + at + len, in->bytes + at, in->size - at);
            in->size += len;
        }
        break;
    case 6:
        if (at + len < in->size) {
            memmove(in->bytes + at, in->bytes + at + len, in->size - at - len);
            in->size -= len;
        }
        break;
    default: { /* a piece of another seed */
        const struct input *other = &seeds[below(count)];
        const size_t from = below(other->size);

        for (size_t i = 0; i < 2 * len && at + i < in->size && from + i < other->size; i++) {
            in->bytes[at + i] = other->bytes[from + i];
        }
        break;
    }
    }
}

int main(int argc, char **argv)
{
    unsigned long rounds;
    unsigned long sum = 0;

    MUST(argc == 4);
    read_seeds(argv[3]);
    if (strcmp(argv[1], "-w") == 0) {
        for (size_t i = 0; i < count; i++) {
            char path[1024];
            FILE *file;

            snprintf(path, sizeof(path), "%s/%zu", argv[2], i);
            file = fopen(path, "wbx");
            MUST(file != NULL && fwrite(seeds[i].bytes, 1, seeds[i].size, file) == seeds[i].size);
            fclose(file);
        }
        return 0;
    }
    rounds = strtoul(argv[1], NULL, 0);
    state = strtoull(argv[2], NULL, 0);
    for (size_t i = 0; i < count; i++) {
        LLVMFuzzerTestOneInput(seeds[i].bytes, seeds[i].size);
    }
    /* seeds.txt has something good for every reader. */
    for (int i = 0; i < 14; i++) {
        MUST(taken[i] != 0);
    }
    for (unsigned long i = 0; i < rounds; i++) {
        struct input in = seeds[below(count)];

        for (size_t changes = 1 + below(4); changes != 0; changes--) {
            change(&in);
        }
        LLVMFuzzerTestOneInput(in.bytes, in.size);
    }
    for (int i = 0; i < 14; i++) {
        sum += taken[i];
    }
    printf("fuzz: %zu seeds and %lu changed ones, %lu readings taken\n", count, rounds, sum);
    return 0;
}

#endif
