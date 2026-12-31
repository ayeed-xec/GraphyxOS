/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The number engine of Kernel/libcc_kext against the cases on standard input,
 * which cases.py writes. Every array is allocated at its exact size, so the
 * sanitizers see a limb read or written beyond what a function may use.
 */

#include "../../../Kernel/libcc_kext/src/ccn/ccn_priv.h"
#include "numbers.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_NUMBERS 6
#define LINE_BYTES 65536

static char text[MAX_NUMBERS][NUMBER_BYTES];
static unsigned long passed;
static unsigned long failed;

static cc_unit *limbs(cc_size n)
{
    cc_unit *p = malloc(n * sizeof(cc_unit) + (n == 0));

    if (p == NULL) {
        abort();
    }
    return p;
}

/* Number `i` of the line, in n limbs. */
static cc_unit *number(int i, cc_size n)
{
    const size_t len = strlen(text[i]);
    cc_unit *p = calloc(n + 1, sizeof(cc_unit));
    cc_unit *exact = limbs(n);

    for (size_t k = 0; k < len; k++) {
        const char c = text[i][len - 1 - k];
        const cc_unit digit = (cc_unit)(c <= '9' ? c - '0' : c - 'a' + 10);

        if (k / 16 >= n && digit != 0) {
            fprintf(stderr, "number %d does not fit %zu limbs\n", i, n);
            abort();
        }
        if (k / 16 < n) {
            p[k / 16] |= digit << (k % 16 * 4);
        }
    }
    memcpy(exact, p, n * sizeof(cc_unit));
    free(p);
    return exact;
}

static cc_size significant(int i)
{
    cc_size n = (strlen(text[i]) + 15) / 16;

    return n;
}

static void expect(const char *name, cc_size n, const cc_unit *got, int answer)
{
    cc_unit *want = number(answer, n);

    if (memcmp(got, want, n * sizeof(cc_unit)) == 0) {
        passed++;
    }
    else {
        failed++;
        fprintf(stderr, "FAIL %s", name);
        for (int i = 0; i < answer; i++) {
            fprintf(stderr, " %s", text[i]);
        }
        fprintf(stderr, "\n");
    }
    free(want);
}

static cczp_t modulus(cc_size n)
{
    cczp_t zp = malloc(ccn_sizeof_n(cczp_nof_n(n)));
    cc_unit *p = number(0, n);
    cc_unit *ws = limbs(CCZP_INIT_WS(n));

    CCZP_N(zp) = n;
    memcpy(cczp_prime_writable(zp), p, n * sizeof(cc_unit));
    if (cczp_init_ws(zp, ws) != CCERR_OK) {
        abort();
    }
    free(ws);
    free(p);
    return zp;
}

static void plain(const char *name, cc_size n)
{
    if (strcmp(name, "mul") == 0) {
        const cc_size na = significant(0);
        const cc_size nb = significant(1);
        cc_unit *a = number(0, na);
        cc_unit *b = number(1, nb);
        cc_unit *r = limbs(na + nb);

        ccn_mul(na, r, a, nb, b);
        expect(name, na + nb, r, 2);
        ccn_mul(nb, r, b, na, a);
        expect(name, na + nb, r, 2);
        free(a);
        free(b);
        free(r);
    }
    else if (strcmp(name, "sqr") == 0) {
        cc_unit *a = number(0, n);
        cc_unit *r = limbs(2 * n);

        ccn_sqr(n, r, a);
        expect(name, 2 * n, r, 1);
        free(a);
        free(r);
    }
    else if (strcmp(name, "div") == 0) {
        const cc_size nd = significant(1);
        cc_unit *a = number(0, n);
        cc_unit *d = number(1, nd);
        cc_unit *wide_d = number(1, n);
        cc_unit *q = limbs(n);
        cc_unit *r = limbs(nd);
        cc_unit *ws = limbs(CCN_DIVMOD_WS(n, nd));

        ccn_divmod(n, q, a, nd, r, d, ws);
        expect(name, n, q, 2);
        expect(name, nd, r, 3);
        free(ws);
        if (n < 12) {
            ws = limbs(CCN_DIV_SLOW_WS(n));
            ccn_div_slow(n, q, a, n, wide_d, ws);
            expect("div_slow", n, q, 2);
            free(ws);
        }
        free(a);
        free(d);
        free(wide_d);
        free(q);
        free(r);
    }
    else if (strcmp(name, "gcd") == 0) {
        cc_unit *a = number(0, n);
        cc_unit *b = number(1, n);
        cc_unit *r = limbs(n);
        cc_unit *ws = limbs(CCN_GCD_WS(n));

        ccn_gcd(n, r, a, b, ws);
        expect(name, n, r, 2);
        free(a);
        free(b);
        free(r);
        free(ws);
    }
    else if (strcmp(name, "inv") == 0) {
        cc_unit *m = number(0, n);
        cc_unit *a = number(1, n);
        cc_unit *r = limbs(n);
        cc_unit *ws = limbs(CCN_INVMOD_WS(n));

        if (ccn_invmod(n, r, a, m, ws) != CCERR_OK) {
            ccn_seti(n, r, 0);
        }
        expect(name, n, r, 2);
        free(m);
        free(a);
        free(r);
        free(ws);
    }
    else {
        fprintf(stderr, "no operation %s\n", name);
        abort();
    }
}

static int modular(const char *name, cc_size n)
{
    static const char *const names[] = {
        "addmod", "submod", "mulmod", "sqrmod", "modn", "crt", "power", "prime",
    };
    size_t which = 0;
    cczp_t zp;
    cc_unit *a;
    cc_unit *b = NULL;
    cc_unit *r = limbs(n);
    cc_unit *ws;

    while (which < 8 && strcmp(name, names[which]) != 0) {
        which++;
    }
    if (which == 8) {
        free(r);
        return 0;
    }
    zp = modulus(n);
    if (which < 4) {
        a = number(1, n);
        b = number(which < 3 ? 2 : 1, n);
        (which == 0 ? cczp_add : which == 1 ? cczp_sub : cczp_mul)(zp, r, a, b);
        expect(name, n, r, which < 3 ? 3 : 2);
        if (which == 3) {
            cczp_sqr(zp, a, a);
            expect(name, n, a, 2);
        }
    }
    else if (which == 4) {
        a = number(1, 2 * n);
        if (cczp_modn(zp, r, 2 * n, a) != CCERR_OK) {
            abort();
        }
        expect(name, n, r, 2);
    }
    else if (which == 5) {
        a = number(1, 2 * n);
        ws = limbs(CCZP_MUL_WS(n));
        cczp_reduce_to_mont(zp, r, 2 * n, a, ws);
        cczp_from_mont(zp, r, r, ws);
        expect(name, n, r, 2);
        free(ws);
    }
    else if (which == 6) {
        const cc_size ne = significant(2);

        a = number(1, n);
        b = number(2, ne);
        cczp_power(zp, r, a, ccn_bitlen(ne, b), b);
        expect(name, n, r, 3);
        ws = limbs(CCZP_POW_VARTIME_WS(n));
        cczp_to_mont(zp, a, a, ws);
        cczp_pow_vartime(zp, r, a, 64 * ne, b, ws);
        cczp_from_mont(zp, r, r, ws);
        expect(name, n, r, 3);
        free(ws);
    }
    else {
        const int want = text[1][0] == '1';
        const int small = ccprime_trial_division(n, cczp_prime(zp));
        int fixed;
        int random;

        a = NULL;
        ws = limbs(CCPRIME_TEST_WS(n));
        fixed = ccprime_fixed_bases(zp, 14, ws);
        /* 3 has no base but 1 and 2. */
        random = strcmp(text[0], "3") == 0 ? 1 : ccprime_miller_rabin(zp, 20, ccrng_get(), ws);
        free(ws);
        if ((small && fixed) == want && random == want && (small || !want)) {
            passed++;
        }
        else {
            failed++;
            fprintf(stderr, "FAIL prime %s: %d %d %d\n", text[0], small, fixed, random);
        }
    }
    free(a);
    free(b);
    free(r);
    free(zp);
    return 1;
}

int main(void)
{
    static char line[LINE_BYTES];
    unsigned refused;
    static const uint8_t seed[48] = "a fixed seed, so that a failure can be repeated";

    if (ccrng_seed(sizeof(seed), seed, 0, NULL, 0, NULL) != 0) {
        return 1;
    }

    while (fgets(line, sizeof(line), stdin) != NULL) {
        char name[16];
        size_t n;
        int used = 0;
        char *rest = line;

        if (line[0] == '#') {
            continue;
        }
        if (sscanf(rest, "%15s %zu%n", name, &n, &used) != 2) {
            fprintf(stderr, "bad line %s\n", line);
            return 1;
        }
        rest += used;
        for (int i = 0; i < MAX_NUMBERS; i++) {
            text[i][0] = '\0';
            if (sscanf(rest, "%16383s%n", text[i], &used) == 1) {
                rest += used;
            }
        }
        if (name[0] == 'z') {
            if (integer_case(name, text)) {
                passed++;
            }
            else {
                failed++;
                fprintf(stderr, "FAIL %s", line);
            }
        }
        else if (!modular(name, n)) {
            plain(name, n);
        }
    }
    refused = integer_refusals(ccrng_get());
    if (refused == 0) {
        passed++;
    }
    else {
        failed++;
        fprintf(stderr, "FAIL %u of the refusals\n", refused);
    }
    printf("numbers: %lu passed, %lu failed\n", passed, failed);
    return failed != 0 || passed == 0;
}
