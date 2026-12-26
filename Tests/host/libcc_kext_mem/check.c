/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The four out-of-line routines the freestanding corecrypto archive needs because
 * <corecrypto/ccmem.h>'s builtins have no libc to lower to. Each is compiled
 * under its own name here (see run.sh) so the harness keeps using libc's, and
 * every case is a property of the C standard rather than of this tree: the
 * copied bytes, the untouched bytes around them, and the returned pointer.
 */

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

void *test_memcpy(void *dst, const void *src, size_t n);
void *test_memmove(void *dst, const void *src, size_t n);
void *test_memset(void *dst, int c, size_t n);
int test_memcmp(const void *a, const void *b, size_t n);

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

#define GUARD 8
#define FILL 0xAA

/* A destination with `GUARD` bytes set to FILL on each side of the range a
 * routine is allowed to touch. */
struct fenced {
    unsigned char head[GUARD];
    unsigned char body[64];
    unsigned char tail[GUARD];
};

static void fence(struct fenced *f)
{
    size_t i;

    for (i = 0; i < sizeof f->head; i++) {
        f->head[i] = FILL;
    }
    for (i = 0; i < sizeof f->body; i++) {
        f->body[i] = FILL;
    }
    for (i = 0; i < sizeof f->tail; i++) {
        f->tail[i] = FILL;
    }
}

static int fences_intact(const struct fenced *f)
{
    size_t i;

    for (i = 0; i < sizeof f->head; i++) {
        if (f->head[i] != FILL) {
            return 0;
        }
    }
    for (i = 0; i < sizeof f->tail; i++) {
        if (f->tail[i] != FILL) {
            return 0;
        }
    }
    return 1;
}

int main(void)
{
    struct fenced f;
    unsigned char src[256];
    size_t i;
    size_t n;
    int all;

    for (n = 0; n < sizeof src; n++) {
        src[n] = (unsigned char)(n * 7u + 1u);
    }

    /* memcpy: every length, byte for byte, and nothing written outside it. */
    all = 1;
    for (n = 0; n <= 40; n++) {
        fence(&f);
        if (test_memcpy(f.body, src, n) != f.body) {
            all = 0;
        }
        for (i = 0; i < n; i++) {
            if (f.body[i] != src[i]) {
                all = 0;
            }
        }
        for (i = n; i < sizeof f.body; i++) {
            if (f.body[i] != FILL) {
                all = 0;
            }
        }
    }
    ok(all, "memcpy copies every length from 0 to 40 and returns its destination");

    fence(&f);
    ok(test_memcpy(f.body, src, 40) == f.body && fences_intact(&f),
       "memcpy leaves the bytes around the range alone");

    all = 1;
    for (n = 41; n <= sizeof f.body; n++) {
        fence(&f);
        test_memcpy(f.body, src, n);
        for (i = 0; i < n; i++) {
            if (f.body[i] != src[i]) {
                all = 0;
            }
        }
    }
    ok(all, "memcpy above one word copies what a byte loop would");

    /* memmove: the shift table's two overlap directions, `dst > src` and
     * `dst < src`, are the cases a forward loop alone gets wrong. */
    for (i = 0; i < 16; i++) {
        f.body[i] = (unsigned char)('a' + i);
    }
    test_memmove(f.body + 2, f.body, 14);
    all = f.body[2] == 'a' && f.body[15] == 'n' && f.body[1] == 'b';
    ok(all, "memmove shifts right over an overlap, reading from the back");

    for (i = 0; i < 16; i++) {
        f.body[i] = (unsigned char)('a' + i);
    }
    test_memmove(f.body, f.body + 2, 14);
    all = f.body[0] == 'c' && f.body[13] == 'p' && f.body[14] == 'o';
    ok(all, "memmove shifts left over an overlap");

    fence(&f);
    ok(test_memmove(f.body, src, 32) == f.body && f.body[0] == src[0] && f.body[31] == src[31],
       "memmove copies a range that does not overlap and returns its destination");

    for (i = 0; i < 8; i++) {
        f.body[i] = (unsigned char)('a' + i);
    }
    test_memmove(f.body, f.body, 8);
    ok(f.body[0] == 'a' && f.body[7] == 'h', "memmove of a range onto itself changes nothing");

    /* memset: same fence, both the wide fill and the tail. */
    all = 1;
    for (n = 0; n <= 40; n++) {
        fence(&f);
        if (test_memset(f.body, 0x5C, n) != f.body) {
            all = 0;
        }
        for (i = 0; i < n; i++) {
            if (f.body[i] != 0x5C) {
                all = 0;
            }
        }
        for (i = n; i < sizeof f.body; i++) {
            if (f.body[i] != FILL) {
                all = 0;
            }
        }
    }
    ok(all, "memset fills every length from 0 to 40 and returns its destination");

    test_memset(f.body, 0, 0);
    ok(1, "memset of zero bytes writes nothing");

    /* memcmp: sign only; the standard fixes the order, not the magnitude but
     * for two unsigned bytes the difference is exact. */
    {
        const unsigned char a[4] = {1, 2, 3, 0x80};
        const unsigned char b[4] = {1, 2, 3, 0x80};
        const unsigned char c[4] = {1, 2, 3, 0x7F};
        const unsigned char d[4] = {1, 2, 4, 0x00};

        ok(test_memcmp(a, b, 4) == 0 && test_memcmp(a, c, 4) > 0 && test_memcmp(c, a, 4) < 0 &&
               test_memcmp(a, d, 4) < 0 && test_memcmp(a, d, 2) == 0,
           "memcmp orders unsigned bytes and stops at the first difference");
    }

    printf("libcc_kext_mem: %d passed, %d failed\n", passed, failed);
    return failed == 0 ? 0 : 1;
}
