/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include <apfs/apfs.h>
#include <apfs/inflate.h>
#include <apfs/lzfse.h>
#include <apfs/lzvn.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef APFS_CODEC_ZLIB
#include <zlib.h>
#endif

#ifdef __APPLE__
#include <compression.h>
#endif

static int passed;
static int failed;

#define CHECK(cond, what, n, pat)                                                                  \
    do {                                                                                           \
        if (cond) {                                                                                \
            passed++;                                                                              \
        }                                                                                          \
        else {                                                                                     \
            failed++;                                                                              \
            printf("apfs_codec: FAIL %s size %zu pattern %d (line %d)\n", what, (size_t)(n), pat,  \
                   __LINE__);                                                                      \
        }                                                                                          \
    } while (0)

static uint32_t rng = 12345;

static uint32_t next(void)
{
    rng = rng * 1103515245u + 12345u;
    return rng >> 8;
}

static void fill(uint8_t *p, size_t n, int pat)
{
    static const char *words[] = {"apfs ", "GRAPHYX ", "decmpfs ", "chunk ", "lzvn ", "lzfse\n"};
    size_t i = 0;

    while (i < n) {
        switch (pat) {
        case 0:
            p[i++] = 0;
            break;
        case 1:
            p[i++] = (uint8_t)next();
            break;
        case 2: {
            const char *w = words[next() % 6];
            while (*w && i < n)
                p[i++] = (uint8_t)*w++;
            break;
        }
        default: {
            size_t run = 1 + next() % 300;
            if (next() % 2 && i > 0) {
                size_t dist = 1 + next() % (i < 70000 ? i : 70000);
                while (run-- && i < n) {
                    p[i] = p[i - dist];
                    i++;
                }
            }
            else {
                while (run-- && i < n)
                    p[i++] = (uint8_t)(next() % 7);
            }
            break;
        }
        }
    }
}

#ifdef APFS_CODEC_ZLIB
static void zlib_case(const uint8_t *in, size_t n, int pat, uint8_t *out)
{
    static const int levels[] = {0, 1, 6, 9};
    size_t li;

    for (li = 0; li < sizeof(levels) / sizeof(levels[0]); li++) {
        uLongf clen = compressBound((uLong)n);
        uint8_t *c = malloc(clen);
        size_t got = 0;
        size_t cut;
        int rc;

        if (c == NULL || compress2(c, &clen, in, (uLong)n, levels[li]) != Z_OK) {
            CHECK(0, "zlib encode", n, pat);
            free(c);
            continue;
        }
        rc = apfs_zlib_decode(c, clen, out, n, &got);
        CHECK(rc == APFS_ERR_OK && got == n && memcmp(out, in, n) == 0, "zlib decode", n, pat);
        if (n > 0) {
            rc = apfs_zlib_decode(c, clen, out, n - 1, &got);
            CHECK(rc != APFS_ERR_OK, "zlib short output rejected", n, pat);
        }
        cut = clen / 2;
        rc = apfs_zlib_decode(c, cut, out, n, &got);
        CHECK(rc != APFS_ERR_OK, "zlib truncated rejected", n, pat);
        if (clen > 6) {
            c[clen - 1] ^= 0x5a;
            rc = apfs_zlib_decode(c, clen, out, n, &got);
            CHECK(rc != APFS_ERR_OK, "zlib bad adler rejected", n, pat);
        }
        free(c);
    }
}

#endif

#ifdef __APPLE__
static void lzfse_case(const uint8_t *in, size_t n, int pat, uint8_t *out, void *scratch)
{
    size_t cap = n + n / 2 + 1024;
    uint8_t *c = malloc(cap);
    size_t clen;
    size_t got = 0;
    size_t i;
    int rc;

    if (c == NULL) {
        CHECK(0, "lzfse alloc", n, pat);
        return;
    }
    clen = compression_encode_buffer(c, cap, in, n, NULL, COMPRESSION_LZFSE);
    if (n > 0 && clen == 0) {
        CHECK(0, "lzfse encode", n, pat);
        free(c);
        return;
    }
    rc = apfs_lzfse_decode(c, clen, out, n, &got, scratch);
    CHECK(rc == APFS_ERR_OK && got == n && memcmp(out, in, n) == 0, "lzfse decode", n, pat);
    rc = apfs_lzfse_decode(c, clen / 2, out, n, &got, scratch);
    CHECK(rc != APFS_ERR_OK, "lzfse truncated rejected", n, pat);
    for (i = 0; i < 64 && clen > 0; i++) {
        size_t at = next() % clen;
        c[at] ^= (uint8_t)(1u << (next() % 8));
        apfs_lzfse_decode(c, clen, out, n, &got, scratch);
    }
    passed++;
    free(c);
}
#endif

int main(void)
{
    static const size_t sizes[] = {0,    1,    2,     3,     7,     64,     100,
                                   1000, 4096, 65535, 65536, 65537, 200000, 1048576};
    size_t si;
    int pat;
    void *scratch = malloc(apfs_lzfse_scratch_size());
    uint8_t *in = malloc(1048576);
    uint8_t *out = malloc(1048576);

    if (scratch == NULL || in == NULL || out == NULL) {
        printf("apfs_codec: out of memory\n");
        return 1;
    }
    for (si = 0; si < sizeof(sizes) / sizeof(sizes[0]); si++) {
        for (pat = 0; pat < 4; pat++) {
            fill(in, sizes[si], pat);
#ifdef APFS_CODEC_ZLIB
            zlib_case(in, sizes[si], pat, out);
#endif
#ifdef __APPLE__
            lzfse_case(in, sizes[si], pat, out, scratch);
#endif
        }
    }
    {
        static const uint8_t junk[] = {0x62, 0x76, 0x78, 0x32, 1, 2, 3};
        size_t got;
        CHECK(apfs_lzfse_decode(junk, sizeof(junk), out, 16, &got, scratch) != APFS_ERR_OK,
              "lzfse junk header rejected", sizeof(junk), -1);
        CHECK(apfs_lzfse_decode(junk, 0, out, 16, &got, scratch) != APFS_ERR_OK,
              "lzfse empty rejected", (size_t)0, -1);
    }
    printf("apfs_codec: %d passed, %d failed\n", passed, failed);
    free(scratch);
    free(in);
    free(out);
    if (failed)
        return 1;
#if defined(__APPLE__) && defined(APFS_CODEC_ZLIB)
    printf("apfs_codec: all checks passed\n");
    return 0;
#elif defined(APFS_CODEC_ZLIB)
    printf("apfs_codec: PARTIAL SKIP libcompression: zlib cases ran, LZFSE and LZVN streams need "
           "macOS\n");
    return 77;
#elif defined(__APPLE__)
    printf("apfs_codec: PARTIAL SKIP zlib: no zlib headers\n");
    return 77;
#else
    printf("apfs_codec: PARTIAL SKIP zlib,libcompression: no zlib headers, and LZFSE and LZVN "
           "streams need macOS\n");
    return 77;
#endif
}
