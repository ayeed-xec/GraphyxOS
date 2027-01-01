// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors
//
// tcsign: builds and signs a GRAPHYX trust cache (TCHE v1, trustcache.h) at
// build time, and checks one against a public key. It links the same parser,
// SHA-512 and Ed25519 sources as Image4.kext, plus the host-only signer.
//
//   tcsign build --out <image> --key-header <header.h> --cdhash <40 hex>...
//                [--user-cdhash <40 hex>...]
//       Signs with a key generated for this one build (key id 2). The private
//       half lives only in this process; the public half is written as a C
//       header that Image4 is compiled with, so the kext of this build
//       accepts this build's caches and no other build's.
//   tcsign build --out <image> --seed <file> --cdhash <40 hex>...
//       Signs with the production key (key id 1): <file> holds its 32-byte
//       Ed25519 seed, raw or as 64 hex digits. The key is kept off the tree.
//       --cdhash names system code (a platform binary, TC_FLAG_PLATFORM) and
//       --user-cdhash a program that is trusted and is not part of the
//       system (no flag); both kinds may be given in either form of build.
//   tcsign verify <image> [--key-header <header.h>]
//       Validates as the kext does; exit 0 only for an image it would load.
//
// Outputs are created, never overwritten. Exit status: 0 ok, 1 refused or
// failed, 2 usage.

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#if defined(__APPLE__)
#include <sys/random.h>
#endif

#include "ed25519.h"
#include "trustcache.h"

#define TC_MAX_CDHASHES TC_MAX_ENTRIES

static int usage(void)
{
    fprintf(stderr, "usage: tcsign build --out <image> (--key-header <h> | --seed <file>) "
                    "--cdhash <40 hex>... [--user-cdhash <40 hex>...]\n"
                    "       tcsign verify <image> [--key-header <h>]\n");
    return 2;
}

static void put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

static int hexval(char c)
{
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    if (c >= 'A' && c <= 'F')
        return c - 'A' + 10;
    return -1;
}

static int parse_hex(const char *s, uint8_t *out, size_t n)
{
    if (strlen(s) != n * 2)
        return -1;
    for (size_t i = 0; i < n; i++) {
        int hi = hexval(s[2 * i]), lo = hexval(s[2 * i + 1]);
        if (hi < 0 || lo < 0)
            return -1;
        out[i] = (uint8_t)(hi << 4 | lo);
    }
    return 0;
}

static int read_file(const char *path, uint8_t **data, size_t *length, size_t limit)
{
    FILE *f = fopen(path, "rb");
    if (f == NULL) {
        fprintf(stderr, "tcsign: %s: %s\n", path, strerror(errno));
        return -1;
    }
    // One of the files read here is the seed: no second copy in a stdio
    // buffer, and none in memory that is given back as it is.
    setvbuf(f, NULL, _IONBF, 0);
    uint8_t *buf = malloc(limit + 1);
    size_t got = buf ? fread(buf, 1, limit + 1, f) : 0;
    int err = ferror(f);
    fclose(f);
    if (buf == NULL || err) {
        fprintf(stderr, "tcsign: %s: read failed\n", path);
        if (buf != NULL)
            ed25519_wipe(buf, limit + 1);
        free(buf);
        return -1;
    }
    if (got > limit) {
        fprintf(stderr, "tcsign: %s: larger than %zu bytes\n", path, limit);
        ed25519_wipe(buf, limit + 1);
        free(buf);
        return -1;
    }
    *data = buf;
    *length = got;
    return 0;
}

// Creates path, refusing one that exists.
// A new file, never one that is there: the descriptor, or -1 with a message.
static int create_new(const char *path)
{
    int fd = open(path, O_WRONLY | O_CREAT | O_EXCL, 0644);
    if (fd < 0)
        fprintf(stderr, "tcsign: %s: %s\n", path, strerror(errno));
    return fd;
}

// Writes all of it and closes the descriptor.
static int write_all(int fd, const char *path, const void *data, size_t length)
{
    const uint8_t *p = data;
    while (length > 0) {
        ssize_t n = write(fd, p, length);
        if (n <= 0) {
            fprintf(stderr, "tcsign: %s: write failed\n", path);
            close(fd);
            return -1;
        }
        p += n;
        length -= (size_t)n;
    }
    return close(fd);
}

static int read_seed(const char *path, uint8_t seed[32])
{
    uint8_t *data = NULL;
    size_t length = 0;
    int rc = -1;

    if (read_file(path, &data, &length, 130) != 0)
        return -1;
    const size_t whole = length;
    if (length == 32) {
        memcpy(seed, data, 32);
        rc = 0;
    }
    else {
        while (length > 0 && (data[length - 1] == '\n' || data[length - 1] == '\r'))
            length--;
        char text[65];
        if (length == 64) {
            memcpy(text, data, 64);
            text[64] = 0;
            rc = parse_hex(text, seed, 32);
            ed25519_wipe(text, sizeof(text));
        }
    }
    ed25519_wipe(data, whole);
    free(data);
    if (rc != 0)
        fprintf(stderr, "tcsign: %s: not a 32-byte seed (raw or 64 hex digits)\n", path);
    return rc;
}

static int write_key_header(int fd, const char *path, const uint8_t pub[32])
{
    char text[512];
    int n = snprintf(text, sizeof(text),
                     "/* Generated by Tools/tcsign for one build: the public half of the build\n"
                     " * key (key id %u). The private half was never written. */\n"
                     "#define TC_BUILD_PUBLIC_KEY {",
                     TC_BUILD_KEY_ID);
    for (unsigned i = 0; i < 32; i++)
        n += snprintf(text + n, sizeof(text) - (size_t)n, "%s0x%02x", i ? ", " : "", pub[i]);
    n += snprintf(text + n, sizeof(text) - (size_t)n, "}\n");
    return write_all(fd, path, text, (size_t)n);
}

/*
 * The image and the header of the key that signed it, both or neither: a header
 * without its image, or an image without its header, is a key the build would
 * trust for nothing, or an image nothing can verify. Both files are made
 * before either is written, so a path that is taken stops the run with nothing
 * left; a file this run made is removed again when the other cannot be written.
 */
static int write_outputs(const char *out, const uint8_t *image, size_t total,
                         const char *key_header, const uint8_t pub[32])
{
    int image_fd = create_new(out);
    if (image_fd < 0)
        return -1;
    int key_fd = -1;
    if (key_header != NULL && (key_fd = create_new(key_header)) < 0) {
        close(image_fd);
        unlink(out);
        return -1;
    }
    int rc = write_all(image_fd, out, image, total);
    if (key_header != NULL) {
        if (rc != 0)
            close(key_fd);
        else
            rc = write_key_header(key_fd, key_header, pub);
    }
    if (rc != 0) {
        unlink(out);
        if (key_header != NULL)
            unlink(key_header);
    }
    return rc;
}

static int read_key_header(const char *path, uint8_t pub[32])
{
    uint8_t *data = NULL;
    size_t length = 0;
    if (read_file(path, &data, &length, 4096) != 0)
        return -1;
    data[length] = 0;
    const char *p = strstr((const char *)data, "TC_BUILD_PUBLIC_KEY {");
    int rc = p ? 0 : -1;
    if (p)
        p += strlen("TC_BUILD_PUBLIC_KEY {");
    for (unsigned i = 0; rc == 0 && i < 32; i++) {
        unsigned v;
        int used = 0;
        if (sscanf(p, " 0x%2x%n", &v, &used) != 1 || used == 0) {
            rc = -1;
            break;
        }
        pub[i] = (uint8_t)v;
        p += used;
        if (*p == ',')
            p++;
    }
    free(data);
    if (rc != 0)
        fprintf(stderr, "tcsign: %s: no TC_BUILD_PUBLIC_KEY in it\n", path);
    return rc;
}

static int cmd_build(int argc, char **argv)
{
    const char *out = NULL, *key_header = NULL, *seed_path = NULL;
    static uint8_t hashes[TC_MAX_CDHASHES][TC_HASH_SIZE];
    static uint8_t flags[TC_MAX_CDHASHES];
    uint32_t count = 0;

    for (int i = 0; i < argc; i++) {
        if (i + 1 >= argc)
            return usage();
        if (strcmp(argv[i], "--out") == 0) {
            out = argv[++i];
        }
        else if (strcmp(argv[i], "--key-header") == 0) {
            key_header = argv[++i];
        }
        else if (strcmp(argv[i], "--seed") == 0) {
            seed_path = argv[++i];
        }
        else if (strcmp(argv[i], "--cdhash") == 0 || strcmp(argv[i], "--user-cdhash") == 0) {
            uint8_t flag = strcmp(argv[i], "--cdhash") == 0 ? TC_FLAG_PLATFORM : 0;

            if (count == TC_MAX_CDHASHES) {
                fprintf(stderr, "tcsign: more than %u cdhashes\n", TC_MAX_CDHASHES);
                return 1;
            }
            if (parse_hex(argv[++i], hashes[count], TC_HASH_SIZE) != 0) {
                fprintf(stderr, "tcsign: %s is not a 40-digit cdhash\n", argv[i]);
                return 2;
            }
            for (uint32_t j = 0; j < count; j++) {
                if (memcmp(hashes[j], hashes[count], TC_HASH_SIZE) == 0) {
                    fprintf(stderr, "tcsign: cdhash %s given twice\n", argv[i]);
                    return 2;
                }
            }
            flags[count] = flag;
            count++;
        }
        else {
            return usage();
        }
    }
    if (out == NULL || (key_header == NULL) == (seed_path == NULL))
        return usage();

    uint8_t seed[32], pub[32], sig[64];
    uint32_t key_id;
    if (seed_path != NULL) {
        if (read_seed(seed_path, seed) != 0) {
            ed25519_wipe(seed, sizeof(seed));
            return 1;
        }
        key_id = TC_KEY_ID;
    }
    else {
        if (getentropy(seed, sizeof(seed)) != 0) {
            fprintf(stderr, "tcsign: no entropy for the build key: %s\n", strerror(errno));
            return 1;
        }
        key_id = TC_BUILD_KEY_ID;
    }
    ed25519_sign(seed, (const uint8_t *)"", 0, sig, pub);
    if (seed_path != NULL && memcmp(pub, tc_production_public_key, 32) != 0) {
        ed25519_wipe(seed, sizeof(seed));
        fprintf(stderr, "tcsign: %s is not the production key's seed\n", seed_path);
        return 1;
    }

    size_t body = TC_HEADER_SIZE + (size_t)count * TC_ENTRY_SIZE;
    size_t total = body + TC_SIGNATURE_SIZE;
    uint8_t *image = calloc(1, total);
    if (image == NULL) {
        ed25519_wipe(seed, sizeof(seed));
        return 1;
    }
    memcpy(image, "TCHE", 4);
    put32(image + 4, TC_VERSION);
    put32(image + 8, TC_HEADER_SIZE);
    put32(image + 12, count);
    put32(image + 16, TC_ENTRY_SIZE);
    put32(image + 20, 0);
    put32(image + 24, key_id);
    for (uint32_t i = 0; i < count; i++) {
        uint8_t *entry = image + TC_HEADER_SIZE + (size_t)i * TC_ENTRY_SIZE;
        memcpy(entry, hashes[i], TC_HASH_SIZE);
        entry[20] = TC_HASH_SHA256;
        entry[21] = flags[i];
    }
    // The UUID names the content: the key and the entries.
    sha512_ctx_t ctx;
    uint8_t digest[64];
    sha512_init(&ctx);
    sha512_update(&ctx, pub, sizeof(pub));
    sha512_update(&ctx, image + TC_HEADER_SIZE, body - TC_HEADER_SIZE);
    sha512_final(&ctx, digest);
    memcpy(image + 28, digest, TC_UUID_SIZE);
    ed25519_sign(seed, image, body, image + body, pub);
    ed25519_wipe(seed, sizeof(seed));

    tc_validated_t tc;
    tc_result_t r = tc_validate(image, total, pub, key_id, &tc);
    if (r != TC_OK) {
        fprintf(stderr, "tcsign: internal: the image just signed is refused: %s\n",
                tc_result_name(r));
        free(image);
        return 1;
    }
    if (write_outputs(out, image, total, key_header, pub) != 0) {
        free(image);
        return 1;
    }
    printf("tcsign: %s: %u entr%s, %zu bytes, key id %u, uuid ", out, count,
           count == 1 ? "y" : "ies", total, key_id);
    for (unsigned i = 0; i < TC_UUID_SIZE; i++)
        printf("%02x", image[28 + i]);
    printf("\n");
    free(image);
    return 0;
}

static int cmd_verify(int argc, char **argv)
{
    const char *image_path = NULL, *key_header = NULL;
    for (int i = 0; i < argc; i++) {
        if (strcmp(argv[i], "--key-header") == 0 && i + 1 < argc)
            key_header = argv[++i];
        else if (argv[i][0] != '-' && image_path == NULL)
            image_path = argv[i];
        else
            return usage();
    }
    if (image_path == NULL)
        return usage();

    tc_key_t keys[2];
    size_t nkeys = 0;
    keys[nkeys].key_id = TC_KEY_ID;
    memcpy(keys[nkeys].public_key, tc_production_public_key, 32);
    nkeys++;
    if (key_header != NULL) {
        keys[nkeys].key_id = TC_BUILD_KEY_ID;
        if (read_key_header(key_header, keys[nkeys].public_key) != 0)
            return 1;
        nkeys++;
    }
    uint8_t *data = NULL;
    size_t length = 0;
    if (read_file(image_path, &data, &length, TC_MAX_BYTES) != 0)
        return 1;
    tc_validated_t tc;
    tc_result_t r = tc_validate_keys(data, length, keys, nkeys, &tc);
    free(data);
    if (r != TC_OK) {
        printf("tcsign: %s: refused: %s\n", image_path, tc_result_name(r));
        return 1;
    }
    printf("tcsign: %s: ok, %u entr%s\n", image_path, tc.entry_count,
           tc.entry_count == 1 ? "y" : "ies");
    return 0;
}

int main(int argc, char **argv)
{
    if (argc < 2)
        return usage();
    if (strcmp(argv[1], "build") == 0)
        return cmd_build(argc - 2, argv + 2);
    if (strcmp(argv[1], "verify") == 0)
        return cmd_verify(argc - 2, argv + 2);
    return usage();
}
