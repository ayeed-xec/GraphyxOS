/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * ccz against the cases of cases.py: every operation with its result apart from
 * the operands and with its result in each of them, and then again with memory
 * running out at the first allocation, the second and so on, where it has to
 * report that and leave its result alone. The class below hands out arrays of
 * the exact size, and checks that they come back wiped and with their size.
 */

#include "numbers.h"

#include <corecrypto/cc_priv.h>
#include <corecrypto/ccz.h>

#include <stdlib.h>
#include <string.h>

static long outstanding;
static long allocations_left = -1; /* below 0: no limit */

struct block {
    size_t size;
    size_t unused; /* keeps the limbs aligned as malloc() does */
};

static void *test_alloc(void *ctx, size_t size)
{
    struct block *b;

    if (ctx != &outstanding || size == 0) {
        abort();
    }
    if (allocations_left == 0) {
        return NULL;
    }
    if (allocations_left > 0) {
        allocations_left--;
    }
    b = malloc(sizeof(*b) + size);
    if (b == NULL) {
        abort();
    }
    b->size = size;
    outstanding++;
    return b + 1;
}

static void *test_realloc(void *ctx, size_t oldsize, void *p, size_t newsize)
{
    (void)ctx;
    (void)oldsize;
    (void)p;
    (void)newsize;
    abort();
}

static void test_free(void *ctx, size_t oldsize, void *p)
{
    struct block *b = (struct block *)p - 1;
    const uint8_t *bytes = p;

    if (ctx != &outstanding || b->size != oldsize) {
        abort();
    }
    for (size_t i = 0; i < oldsize; i++) {
        if (bytes[i] != 0) {
            abort();
        }
    }
    outstanding--;
    free(b);
}

static struct ccz_class test_class = {
    .ctx = &outstanding,
    .ccz_alloc = test_alloc,
    .ccz_realloc = test_realloc,
    .ccz_free = test_free,
};

static void parse(ccz *r, const char *text)
{
    ccz_init(&test_class, r);
    if (ccz_read_radix(r, strlen(text), text, 16) != CCERR_OK) {
        abort();
    }
}

/* The operations: r = f(a, b, c), `word` being c as a small number. */
static int apply(const char *name, ccz *r, const ccz *a, const ccz *b, const ccz *c, uint32_t word)
{
    static const struct {
        const char *name;
        int (*two)(ccz *r, const ccz *a, const ccz *b);
        int (*small)(ccz *r, const ccz *a, uint32_t v);
        int (*shift)(ccz *r, const ccz *a, size_t v);
        int (*three)(ccz *r, const ccz *a, const ccz *b, const ccz *c);
    } operations[] = {
        {.name = "zadd", .two = ccz_add},         {.name = "zsub", .two = ccz_sub},
        {.name = "zmul", .two = ccz_mul},         {.name = "zmod", .two = ccz_mod},
        {.name = "zaddi", .small = ccz_addi},     {.name = "zsubi", .small = ccz_subi},
        {.name = "zmuli", .small = ccz_muli},     {.name = "zlsl", .shift = ccz_lsl},
        {.name = "zlsr", .shift = ccz_lsr},       {.name = "zmulmod", .three = ccz_mulmod},
        {.name = "zexpmod", .three = ccz_expmod},
    };

    if (strcmp(name, "zquo") == 0) {
        return ccz_divmod(r, NULL, a, b);
    }
    if (strcmp(name, "zrem") == 0) {
        return ccz_divmod(NULL, r, a, b);
    }
    for (size_t i = 0; i < sizeof(operations) / sizeof(operations[0]); i++) {
        if (strcmp(name, operations[i].name) == 0) {
            return operations[i].two != NULL     ? operations[i].two(r, a, b)
                   : operations[i].small != NULL ? operations[i].small(r, a, word)
                   : operations[i].shift != NULL ? operations[i].shift(r, a, word)
                                                 : operations[i].three(r, a, b, c);
        }
    }
    abort();
}

/* `aliased`: 0 for a result of its own, or which operand it is. */
static int computes(const char *name, int aliased, char text[][NUMBER_BYTES])
{
    const uint32_t word = (uint32_t)strtoul(text[2], NULL, 16);
    ccz n[4];
    ccz want;
    int good;

    parse(&n[0], "deadbeefdeadbeefdeadbeefdeadbeef");
    for (int i = 0; i < 3; i++) {
        parse(&n[i + 1], text[i]);
    }
    parse(&want, text[3]);
    good = apply(name, &n[aliased], &n[1], &n[2], &n[3], word) == CCERR_OK &&
           ccz_cmp(&n[aliased], &want) == 0;
    for (int i = 0; i < 4; i++) {
        ccz_free(&n[i]);
    }
    ccz_free(&want);
    return good && outstanding == 0;
}

static int survives_no_memory(const char *name, char text[][NUMBER_BYTES])
{
    const uint32_t word = (uint32_t)strtoul(text[2], NULL, 16);
    int status = CCERR_MEMORY_ALLOC_FAIL;
    int good = 1;

    for (long limit = 0; good && status == CCERR_MEMORY_ALLOC_FAIL; limit++) {
        ccz n[4];
        ccz before;

        parse(&n[0], "-5");
        parse(&before, "-5");
        for (int i = 0; i < 3; i++) {
            parse(&n[i + 1], text[i]);
        }
        allocations_left = limit;
        status = apply(name, &n[0], &n[1], &n[2], &n[3], word);
        allocations_left = -1;
        good = status == CCERR_OK ||
               (status == CCERR_MEMORY_ALLOC_FAIL && ccz_cmp(&n[0], &before) == 0);
        for (int i = 0; i < 4; i++) {
            ccz_free(&n[i]);
        }
        ccz_free(&before);
        good = good && outstanding == 0;
    }
    return good;
}

static int sizes(char text[][NUMBER_BYTES])
{
    ccz n;
    ccz m;
    ccz want;
    ccz got;
    uint8_t bytes[128];
    int good;

    parse(&n, text[0]);
    parse(&want, text[3]);
    ccz_init(&test_class, &got);
    ccz_init(&test_class, &m);
    good = ccz_seti(&got, ccz_bitlen(&n)) == CCERR_OK && ccz_lsl(&got, &got, 32) == CCERR_OK &&
           ccz_addi(&got, &got, (uint32_t)ccz_trailing_zeros(&n)) == CCERR_OK &&
           ccz_lsl(&got, &got, 32) == CCERR_OK &&
           ccz_addi(&got, &got, (uint32_t)ccz_write_int_size(&n)) == CCERR_OK &&
           ccz_cmp(&got, &want) == 0 && ccz_write_uint_size(&n) == (ccz_bitlen(&n) + 7) / 8;

    /* Out as bytes and in again, exact and with zeros in front. */
    for (size_t pad = 0; good && pad < 10; pad += 9) {
        const size_t size = ccz_write_uint_size(&n) + pad;

        ccz_write_uint(&n, size, bytes);
        good = ccz_read_uint(&m, size, bytes) == CCERR_OK;
        if (ccz_is_negative(&n)) {
            ccz_neg(&m);
        }
        good = good && ccz_cmp(&m, &n) == 0;
    }
    good = good && ccz_set(&got, &n) == CCERR_OK && ccz_cmp(&got, &n) == 0;
    ccz_neg(&got);
    good = good && ccz_is_zero(&n) == ccz_is_zero(&got) &&
           ccz_is_negative(&got) == (!ccz_is_negative(&n) && !ccz_is_zero(&n));
    ccz_zero(&got);
    good = good && ccz_is_zero(&got) && !ccz_is_negative(&got) && ccz_bitlen(&got) == 0;
    ccz_free(&n);
    ccz_free(&m);
    ccz_free(&want);
    ccz_free(&got);
    return good && outstanding == 0;
}

static int radix(char text[][NUMBER_BYTES])
{
    const unsigned base = (unsigned)strtoul(text[2], NULL, 16);
    const size_t size = strlen(text[3]);
    char *out = malloc(size + 3);
    ccz n;
    ccz m;
    int good;

    if (out == NULL) {
        abort();
    }
    parse(&n, text[0]);
    ccz_init(&test_class, &m);
    memset(out, 'x', size + 3);
    good = ccz_write_radix_size(&n, base) == size &&
           ccz_write_radix(&n, size, out, base) == CCERR_OK && memcmp(out, text[3], size) == 0 &&
           out[size] == 'x' && ccz_read_radix(&m, size, out, base) == CCERR_OK &&
           ccz_cmp(&m, &n) == 0;
    /* Room for more is filled with zeros, room for less refused. */
    good = good && ccz_write_radix(&n, size + 2, out, base) == CCERR_OK && out[size + 2] == 'x' &&
           ccz_read_radix(&m, size + 2, out, base) == CCERR_OK && ccz_cmp(&m, &n) == 0 &&
           ccz_write_radix(&n, size - 1, out, base) == CCERR_PARAMETER;
    /* No memory, and a character that is no digit in this radix. */
    allocations_left = 0;
    good = good && ccz_write_radix_size(&n, base) == 0 &&
           ccz_write_radix(&n, size, out, base) == CCERR_MEMORY_ALLOC_FAIL &&
           ccz_read_radix(&m, size, text[3], base) == CCERR_MEMORY_ALLOC_FAIL &&
           ccz_cmp(&m, &n) == 0;
    allocations_left = -1;
    memcpy(out, text[3], size);
    out[size] = "0123456789abcdefghijklmnopqrstuvwxyz{"[base];
    good =
        good && ccz_read_radix(&m, size + 1, out, base) == CCERR_PARAMETER && ccz_cmp(&m, &n) == 0;
    ccz_free(&n);
    ccz_free(&m);
    free(out);
    return good && outstanding == 0;
}

int integer_case(const char *name, char text[][NUMBER_BYTES])
{
    static unsigned count;
    int good;

    if (strcmp(name, "zsize") == 0) {
        return sizes(text);
    }
    if (strcmp(name, "zradix") == 0) {
        return radix(text);
    }
    if (strcmp(name, "zcmp") == 0 || strcmp(name, "zcmpi") == 0) {
        const uint32_t word = (uint32_t)strtoul(text[2], NULL, 16);
        const int want = (int)strtol(text[3], NULL, 16);
        ccz a;
        ccz b;

        parse(&a, text[0]);
        parse(&b, text[1]);
        good = name[4] == '\0' ? ccz_cmp(&a, &b) == want && ccz_cmp(&b, &a) == -want
                               : ccz_cmpi(&a, word) == want;
        ccz_free(&a);
        ccz_free(&b);
        return good && outstanding == 0;
    }
    good = 1;
    for (int aliased = 0; aliased < 4; aliased++) {
        good = good && computes(name, aliased, text);
    }
    return good && (++count % 4 != 0 || survives_no_memory(name, text));
}

/* What has no answer, or comes from the generator: the number of failures. */
unsigned integer_refusals(struct ccrng_state *rng)
{
    struct ccrng_state broken = {NULL};
    unsigned bad = 0;
    ccz zero;
    ccz one;
    ccz minus;
    ccz two;
    ccz prime;
    ccz r;

    parse(&zero, "0");
    parse(&one, "1");
    parse(&minus, "-7");
    parse(&two, "2");
    parse(&prime, "ffffffffffffffc5");
    parse(&r, "9");
    bad += ccz_divmod(&r, NULL, &one, &zero) != CCERR_PARAMETER;
    bad += ccz_mod(&r, &one, &zero) != CCERR_PARAMETER;
    bad += ccz_mod(&r, &one, &minus) != CCERR_PARAMETER;
    bad += ccz_mulmod(&r, &one, &one, &zero) != CCERR_PARAMETER;
    bad += ccz_expmod(&r, &one, &one, &zero) != CCERR_PARAMETER;
    bad += ccz_expmod(&r, &one, &minus, &prime) != CCERR_PARAMETER;
    bad += ccz_expmod(&r, &one, &one, &two) != CCERR_PARAMETER;
    bad += ccz_expmod(&r, &one, &one, &one) != CCERR_PARAMETER;
    bad += ccz_random_bits(&r, 200, &broken) == CCERR_OK;
    bad += ccz_read_radix(&r, 1, "1", 1) != CCERR_PARAMETER;
    bad += ccz_read_radix(&r, 1, "1", 37) != CCERR_PARAMETER;
    bad += ccz_read_radix(&r, 1, "-", 10) != CCERR_PARAMETER;
    bad += ccz_read_radix(&r, 1, "+", 10) != CCERR_PARAMETER;
    bad += ccz_read_radix(&r, 0, "", 10) != CCERR_PARAMETER;
    bad += ccz_read_radix(&r, 2, "+-1", 10) != CCERR_PARAMETER;
    bad += ccz_read_radix(&r, 3, "1 2", 10) != CCERR_PARAMETER;
    bad += ccz_write_radix_size(&r, 1) != 0;
    bad += ccz_cmpi(&r, 9) != 0;
    bad += ccz_read_radix(&r, 2, "+9", 10) != CCERR_OK || ccz_cmpi(&r, 9) != 0;
    bad += ccz_read_radix(&r, 2, "-0", 10) != CCERR_OK || !ccz_is_zero(&r) || ccz_is_negative(&r);
    bad += ccz_seti(&r, 9) != CCERR_OK;

    /* 2^64 - 59 is the largest prime below 2^64. */
    bad += !ccz_is_prime(&prime, 16) || !ccz_is_prime(&two, 16);
    bad += ccz_is_prime(&zero, 16) || ccz_is_prime(&one, 16) || ccz_is_prime(&minus, 16);
    allocations_left = 1;
    bad += ccz_is_prime(&prime, 16);
    allocations_left = -1;

    for (size_t bits = 0; bits < 200; bits++) {
        bad += ccz_random_bits(&r, bits, rng) != CCERR_OK || ccz_bitlen(&r) > bits;
    }
    ccz_free(&zero);
    ccz_free(&one);
    ccz_free(&minus);
    ccz_free(&two);
    ccz_free(&prime);
    ccz_free(&r);
    return bad + (outstanding != 0);
}
