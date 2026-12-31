/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Signed integers that grow, over the engine beside this file.
 *
 * Every operation computes into memory of its own first, or knows that it has
 * the room before it writes, so a failure leaves the results alone.
 */

#include "ccn_priv.h"

#include <corecrypto/ccz.h>

/* The longest number whose size in bits and bytes, doubled, is a size_t. */
#define MAX_LIMBS (SIZE_MAX / 1024)

/* Working memory of n limbs, which goes back wiped. */
static cc_unit *take(struct ccz_class *isa, cc_size n)
{
    if (n == 0 || n > MAX_LIMBS) {
        return NULL;
    }
    return isa->ccz_alloc(isa->ctx, ccn_sizeof_n(n));
}

static void give_back(struct ccz_class *isa, cc_size n, cc_unit *u)
{
    if (u != NULL) {
        ccn_clear(n, u);
        isa->ccz_free(isa->ctx, ccn_sizeof_n(n), u);
    }
}

/* Room for n limbs; the number stays the same. */
static int reserve(ccz *r, cc_size n)
{
    cc_size room = r->room + r->room / 2;
    cc_unit *u;

    if (n <= r->room) {
        return CCERR_OK;
    }
    room = room > n ? room : n;
    u = take(r->isa, room);
    if (u == NULL) {
        return CCERR_MEMORY_ALLOC_FAIL;
    }
    ccn_set(r->n, u, r->u);
    ccn_clear(room - r->n, u + r->n);
    give_back(r->isa, r->room, r->u);
    r->u = u;
    r->room = room;
    return CCERR_OK;
}

/* r is the n limbs it already holds, with the sign; what was above goes. */
static void settle(ccz *r, cc_size n, int negative)
{
    const cc_size before = r->n;

    r->n = ccn_n(n, r->u);
    r->negative = negative && r->n != 0;
    if (before > n) {
        ccn_clear(before - n, r->u + n);
    }
}

/* r takes over n limbs of memory from take(). */
static void adopt(ccz *r, cc_size n, cc_unit *u, int negative)
{
    give_back(r->isa, r->room, r->u);
    r->u = u;
    r->room = n;
    r->n = ccn_n(n, u);
    r->negative = negative && r->n != 0;
}

/* r = the n limbs at s, which are not r's own. */
static int store(ccz *r, cc_size n, const cc_unit *s, int negative)
{
    int status;

    n = ccn_n(n, s);
    status = reserve(r, n);
    if (status == CCERR_OK) {
        ccn_set(n, r->u, s);
        settle(r, n, negative);
    }
    return status;
}

void ccz_init(struct ccz_class *isa, ccz *r)
{
    r->isa = isa;
    r->u = NULL;
    r->n = 0;
    r->room = 0;
    r->negative = 0;
}

void ccz_free(ccz *r)
{
    give_back(r->isa, r->room, r->u);
    ccz_init(r->isa, r);
}

void ccz_zero(ccz *r)
{
    settle(r, 0, 0);
}

int ccz_set(ccz *r, const ccz *s)
{
    return r == s ? CCERR_OK : store(r, s->n, s->u, s->negative);
}

int ccz_seti(ccz *r, uint64_t v)
{
    const cc_unit limb = v;

    return store(r, 1, &limb, 0);
}

void ccz_neg(ccz *r)
{
    r->negative = !r->negative && r->n != 0;
}

bool ccz_is_zero(const ccz *s)
{
    return s->n == 0;
}

bool ccz_is_negative(const ccz *s)
{
    return s->negative != 0;
}

static int cmp(const ccz *s, cc_size n, const cc_unit *t, int negative)
{
    if (s->negative != negative) {
        return s->negative ? -1 : 1;
    }
    return negative ? ccn_cmpn(n, t, s->n, s->u) : ccn_cmpn(s->n, s->u, n, t);
}

int ccz_cmp(const ccz *s, const ccz *t)
{
    return cmp(s, t->n, t->u, t->negative);
}

int ccz_cmpi(const ccz *s, uint32_t v)
{
    const cc_unit limb = v;

    return cmp(s, 1, &limb, 0);
}

size_t ccz_bitlen(const ccz *s)
{
    return ccn_bitlen(s->n, s->u);
}

size_t ccz_trailing_zeros(const ccz *s)
{
    return s->n == 0 ? 0 : ccn_trailing_zeros(s->n, s->u);
}

int ccz_read_uint(ccz *r, size_t data_size, const void *data)
{
    const uint8_t *bytes = data;
    cc_size n;
    int status;

    while (data_size != 0 && bytes[0] == 0) {
        bytes++;
        data_size--;
    }
    n = ccn_nof_size(data_size);
    status = reserve(r, n);
    if (status == CCERR_OK) {
        (void)ccn_read_uint(n, r->u, data_size, bytes);
        settle(r, n, 0);
    }
    return status;
}

size_t ccz_write_uint_size(const ccz *s)
{
    return ccn_write_uint_size(s->n, s->u);
}

void ccz_write_uint(const ccz *s, size_t out_size, void *out)
{
    ccn_write_uint(s->n, s->u, out_size, out);
}

size_t ccz_write_int_size(const ccz *s)
{
    const size_t bits = ccz_bitlen(s);

    /* -2^k needs no more bits than 2^k - 1. */
    if (s->negative && ccz_trailing_zeros(s) == bits - 1) {
        return (bits - 1) / 8 + 1;
    }
    return bits / 8 + 1;
}

/* The digits of `radix` that fit one limb, and radix to that power. */
static unsigned digits_per_limb(unsigned radix, cc_unit *power)
{
    cc_unit next = radix;
    unsigned digits = 0;

    *power = 1;
    while (!__builtin_mul_overflow(*power, radix, &next)) {
        *power = next;
        digits++;
    }
    return digits;
}

/* The value of a digit, or 255. */
static unsigned digit_value(char c)
{
    if (c >= '0' && c <= '9') {
        return (unsigned)(c - '0');
    }
    if (c >= 'a' && c <= 'z') {
        return (unsigned)(c - 'a') + 10;
    }
    if (c >= 'A' && c <= 'Z') {
        return (unsigned)(c - 'A') + 10;
    }
    return 255;
}

int ccz_read_radix(ccz *r, size_t data_size, const char *data, unsigned radix)
{
    int negative = 0;
    size_t width = 0; /* bits a digit adds at most */
    cc_unit power;
    unsigned step;
    cc_size room;
    cc_size n = 0;
    cc_unit *u;

    if (radix < 2 || radix > 36) {
        return CCERR_PARAMETER;
    }
    if (data_size != 0 && data[0] == '-') {
        negative = 1;
        data++;
        data_size--;
        if (data_size == 0) {
            return CCERR_PARAMETER;
        }
    }
    for (size_t i = 0; i < data_size; i++) {
        if (digit_value(data[i]) >= radix) {
            return CCERR_PARAMETER;
        }
    }
    while ((radix - 1) >> width != 0) {
        width++;
    }
    room = data_size / 64 * width + data_size % 64 * width / 64 + 1;
    u = take(r->isa, room);
    if (u == NULL) {
        return CCERR_MEMORY_ALLOC_FAIL;
    }
    ccn_seti(room, u, 0);

    /* A limb of digits at a time: u = u radix^k + limb. */
    step = digits_per_limb(radix, &power);
    for (size_t done = 0; done < data_size;) {
        const size_t left = (data_size - done) % step;
        const size_t end = done + (left != 0 ? left : step);
        cc_unit limb = 0;

        for (; done < end; done++) {
            limb = limb * radix + digit_value(data[done]);
        }
        /* The first round, which may be a short one, has nothing to move. */
        for (cc_size i = 0; i < n; i++) {
            const unsigned __int128 t = (unsigned __int128)u[i] * power + limb;

            u[i] = (cc_unit)t;
            limb = (cc_unit)(t >> 64);
        }
        if (limb != 0) {
            u[n++] = limb;
        }
    }
    adopt(r, room, u, negative);
    return CCERR_OK;
}

/* Writes the digits so that they end at `end` when that is given, and returns
   how many there are; 0 is for want of memory. */
static size_t write_digits(const ccz *s, char *end, size_t limit, unsigned radix)
{
    static const char names[] = "0123456789abcdefghijklmnopqrstuvwxyz";
    const cc_size room = s->n + 1 + CCN_DIVMOD_WS(s->n, 1); /* one limb for a 0 */
    cc_unit *u = take(s->isa, room);
    size_t count = 0;
    cc_size n = s->n;
    cc_unit power;
    unsigned step;

    if (u == NULL) {
        return 0;
    }
    ccn_set(n, u, s->u);
    u[n] = 0;
    step = digits_per_limb(radix, &power);
    do {
        cc_unit limb;

        if (n > 1) {
            ccn_divmod(n, u, u, 1, &limb, &power, u + s->n + 1);
        }
        else {
            limb = u[0] % power;
            u[0] /= power;
        }
        n = ccn_n(n, u);
        for (unsigned i = 0; i < step && (n != 0 || limb != 0 || count == 0); i++) {
            count++;
            if (end != NULL && count <= limit) {
                *--end = names[limb % radix];
            }
            limb /= radix;
        }
    } while (n != 0);
    give_back(s->isa, room, u);
    return count;
}

size_t ccz_write_radix_size(const ccz *s, unsigned radix)
{
    size_t digits;

    if (radix < 2 || radix > 36) {
        return 0;
    }
    digits = write_digits(s, NULL, 0, radix);
    return digits == 0 ? 0 : digits + (size_t)s->negative;
}

int ccz_write_radix(const ccz *s, size_t out_size, void *out, unsigned radix)
{
    const size_t sign = (size_t)s->negative;
    char *text = out;
    size_t digits;

    if (radix < 2 || radix > 36 || out_size <= sign) {
        return CCERR_PARAMETER;
    }
    digits = write_digits(s, text + out_size, out_size - sign, radix);
    if (digits == 0) {
        return CCERR_MEMORY_ALLOC_FAIL;
    }
    if (digits + sign > out_size) {
        cc_clear(out_size, out);
        return CCERR_PARAMETER;
    }
    for (size_t i = 0; i < out_size - digits; i++) {
        text[i] = i == 0 && sign != 0 ? '-' : '0';
    }
    return CCERR_OK;
}

int ccz_random_bits(ccz *r, size_t nbits, struct ccrng_state *rng)
{
    const cc_size n = ccn_nof(nbits);
    cc_unit *u;
    int status;

    if (nbits == 0) {
        ccz_zero(r);
        return CCERR_OK;
    }
    u = take(r->isa, n);
    if (u == NULL) {
        return CCERR_MEMORY_ALLOC_FAIL;
    }
    status = ccn_random_bits(nbits, u, rng);
    if (status == CCERR_OK) {
        adopt(r, n, u, 0);
    }
    else {
        give_back(r->isa, n, u);
    }
    return status;
}

/* r = s + t, where t is n limbs and a sign. */
static int add_signed(ccz *r, const ccz *s, cc_size n, const cc_unit *t, int negative)
{
    const cc_size top = s->n > n ? s->n : n;
    const int subtract = s->negative != negative;
    int swap = 0;
    cc_unit *u = take(r->isa, top + 1);
    cc_unit carry = 0;

    if (u == NULL) {
        return CCERR_MEMORY_ALLOC_FAIL;
    }
    if (subtract) {
        swap = ccn_cmpn(s->n, s->u, n, t) < 0;
    }
    for (cc_size i = 0; i < top; i++) {
        const cc_unit a = i < s->n ? s->u[i] : 0;
        const cc_unit b = i < n ? t[i] : 0;
        unsigned __int128 sum;

        if (subtract) {
            sum = swap ? (unsigned __int128)b - a - carry : (unsigned __int128)a - b - carry;
            carry = (cc_unit)(sum >> 64) & 1;
        }
        else {
            sum = (unsigned __int128)a + b + carry;
            carry = (cc_unit)(sum >> 64);
        }
        u[i] = (cc_unit)sum;
    }
    u[top] = subtract ? 0 : carry;
    adopt(r, top + 1, u, swap ? negative : s->negative);
    return CCERR_OK;
}

int ccz_add(ccz *r, const ccz *s, const ccz *t)
{
    return add_signed(r, s, t->n, t->u, t->negative);
}

int ccz_sub(ccz *r, const ccz *s, const ccz *t)
{
    return add_signed(r, s, t->n, t->u, !t->negative);
}

int ccz_addi(ccz *r, const ccz *s, uint32_t v)
{
    const cc_unit limb = v;

    return add_signed(r, s, 1, &limb, 0);
}

int ccz_subi(ccz *r, const ccz *s, uint32_t v)
{
    const cc_unit limb = v;

    return add_signed(r, s, 1, &limb, 1);
}

static int mul_signed(ccz *r, const ccz *s, cc_size n, const cc_unit *t, int negative)
{
    cc_unit *u;

    if (s->n == 0 || n == 0) {
        ccz_zero(r);
        return CCERR_OK;
    }
    u = take(r->isa, s->n + n);
    if (u == NULL) {
        return CCERR_MEMORY_ALLOC_FAIL;
    }
    if (s->u == t) {
        ccn_sqr(n, u, t);
    }
    else {
        ccn_mul(s->n, u, s->u, n, t);
    }
    adopt(r, s->n + n, u, s->negative != negative);
    return CCERR_OK;
}

int ccz_mul(ccz *r, const ccz *s, const ccz *t)
{
    return mul_signed(r, s, t->n, t->u, t->negative);
}

int ccz_muli(ccz *r, const ccz *s, uint32_t v)
{
    const cc_unit limb = v;

    return mul_signed(r, s, 1, &limb, 0);
}

int ccz_lsl(ccz *r, const ccz *s, size_t shift)
{
    const cc_size limbs = shift / 64;
    const unsigned bits = (unsigned)(shift % 64);
    const cc_size n = s->n + limbs + 1;
    const int negative = s->negative;
    int status;

    if (s->n == 0) {
        ccz_zero(r);
        return CCERR_OK;
    }
    status = reserve(r, n);
    if (status != CCERR_OK) {
        return status;
    }
    /* From the top down, since r may be s. */
    for (cc_size i = n; i-- > 0;) {
        const cc_unit high = i >= limbs && i - limbs < s->n ? s->u[i - limbs] : 0;
        const cc_unit low = i > limbs ? s->u[i - limbs - 1] : 0;

        r->u[i] = (high << bits) | ((low >> 1) >> (63 - bits));
    }
    settle(r, n, negative);
    return CCERR_OK;
}

int ccz_lsr(ccz *r, const ccz *s, size_t shift)
{
    const cc_size limbs = shift / 64;
    const unsigned bits = (unsigned)(shift % 64);
    const cc_size sn = s->n;
    const int negative = s->negative;
    int status;

    if (limbs >= sn) {
        ccz_zero(r);
        return CCERR_OK;
    }
    status = reserve(r, sn - limbs);
    if (status != CCERR_OK) {
        return status;
    }
    for (cc_size i = 0; i < sn - limbs; i++) {
        const cc_unit low = s->u[i + limbs];
        const cc_unit high = i + limbs + 1 < sn ? s->u[i + limbs + 1] : 0;

        r->u[i] = (low >> bits) | ((high << 1) << (63 - bits));
    }
    settle(r, sn - limbs, negative);
    return CCERR_OK;
}

int ccz_divmod(ccz *q, ccz *r, const ccz *s, const ccz *t)
{
    struct ccz_class *isa = s->isa;
    const cc_size nq = s->n + 1;
    const cc_size nr = t->n;
    const cc_size nws = CCN_DIVMOD_WS(s->n, t->n);
    const int q_negative = s->negative != t->negative;
    const int r_negative = s->negative;
    cc_unit *uq;
    cc_unit *ur;
    cc_unit *ws;

    if (t->n == 0) {
        return CCERR_PARAMETER;
    }
    uq = take(isa, nq);
    ur = take(isa, nr);
    ws = take(isa, nws);
    if (uq == NULL || ur == NULL || ws == NULL || (q != NULL && reserve(q, nq) != CCERR_OK) ||
        (r != NULL && reserve(r, nr) != CCERR_OK)) {
        give_back(isa, nq, uq);
        give_back(isa, nr, ur);
        give_back(isa, nws, ws);
        return CCERR_MEMORY_ALLOC_FAIL;
    }
    ccn_divmod(s->n, uq, s->u, t->n, ur, t->u, ws);
    /* There is room, so neither can fail. */
    if (q != NULL) {
        (void)store(q, s->n, uq, q_negative);
    }
    if (r != NULL) {
        (void)store(r, nr, ur, r_negative);
    }
    give_back(isa, nq, uq);
    give_back(isa, nr, ur);
    give_back(isa, nws, ws);
    return CCERR_OK;
}

int ccz_mod(ccz *r, const ccz *s, const ccz *m)
{
    ccz rest;
    int status;

    if (m->n == 0 || m->negative) {
        return CCERR_PARAMETER;
    }
    ccz_init(r->isa, &rest);
    status = ccz_divmod(NULL, &rest, s, m);
    if (status == CCERR_OK && rest.negative) {
        status = ccz_add(&rest, &rest, m);
    }
    if (status == CCERR_OK) {
        status = ccz_set(r, &rest);
    }
    ccz_free(&rest);
    return status;
}

int ccz_mulmod(ccz *r, const ccz *s, const ccz *t, const ccz *m)
{
    ccz product;
    int status;

    if (m->n == 0 || m->negative) {
        return CCERR_PARAMETER;
    }
    ccz_init(r->isa, &product);
    status = ccz_mul(&product, s, t);
    if (status == CCERR_OK) {
        status = ccz_mod(r, &product, m);
    }
    ccz_free(&product);
    return status;
}

/* r = base^e mod m for an odd m above 1 and a base below it. */
static int expmod_odd(ccz *r, const ccz *base, const ccz *e, const ccz *m)
{
    struct ccz_class *isa = r->isa;
    const cc_size n = m->n;
    const cc_size nzp = cczp_nof_n(n);
    const cc_size nws = CCZP_POW_WS(n) > CCZP_INIT_WS(n) ? CCZP_POW_WS(n) : CCZP_INIT_WS(n);
    cc_unit *memory = take(isa, nzp);
    cc_unit *x = take(isa, n);
    cc_unit *ws = take(isa, nws);
    int status = CCERR_MEMORY_ALLOC_FAIL;

    if (memory != NULL && x != NULL && ws != NULL) {
        cczp_t zp = (cczp_t)(void *)memory;

        CCZP_N(zp) = n;
        ccn_set(n, cczp_prime_writable(zp), m->u);
        status = cczp_init_ws(zp, ws);
        if (status == CCERR_OK) {
            ccn_seti(n, x, 0);
            ccn_set(base->n, x, base->u);
            cczp_to_mont(zp, x, x, ws);
            cczp_pow_ws(zp, x, x, 64 * e->n, e->u, ws);
            cczp_from_mont(zp, x, x, ws);
            status = store(r, n, x, 0);
        }
    }
    give_back(isa, nzp, memory);
    give_back(isa, n, x);
    give_back(isa, nws, ws);
    return status;
}

static int expmod_even(ccz *r, const ccz *base, const ccz *e, const ccz *m)
{
    ccz acc;
    int status;

    ccz_init(r->isa, &acc);
    status = ccz_seti(&acc, 1);
    for (size_t bit = ccz_bitlen(e); status == CCERR_OK && bit-- > 0;) {
        status = ccz_mulmod(&acc, &acc, &acc, m);
        if (status == CCERR_OK && ((e->u[bit / 64] >> (bit % 64)) & 1) != 0) {
            status = ccz_mulmod(&acc, &acc, base, m);
        }
    }
    if (status == CCERR_OK) {
        status = ccz_set(r, &acc);
    }
    ccz_free(&acc);
    return status;
}

int ccz_expmod(ccz *r, const ccz *s, const ccz *e, const ccz *m)
{
    ccz base;
    int status;

    if (m->n == 0 || m->negative || e->negative) {
        return CCERR_PARAMETER;
    }
    if (m->n == 1 && m->u[0] == 1) {
        ccz_zero(r);
        return CCERR_OK;
    }
    ccz_init(r->isa, &base);
    status = ccz_mod(&base, s, m);
    if (status == CCERR_OK) {
        status = (m->u[0] & 1) != 0 ? expmod_odd(r, &base, e, m) : expmod_even(r, &base, e, m);
    }
    ccz_free(&base);
    return status;
}

bool ccz_is_prime(const ccz *s, unsigned depth)
{
    struct ccz_class *isa = s->isa;
    const cc_size n = s->n;
    const cc_size nzp = cczp_nof_n(n);
    const cc_size nws = CCPRIME_TEST_WS(n);
    int answer = 0;
    cc_unit *memory;
    cc_unit *ws;

    if (n == 0 || s->negative || ccprime_trial_division(n, s->u) == 0 || (n == 1 && s->u[0] == 1)) {
        return false;
    }
    if (n == 1 && s->u[0] == 2) {
        return true;
    }
    memory = take(isa, nzp);
    ws = take(isa, nws);
    if (memory != NULL && ws != NULL) {
        cczp_t zp = (cczp_t)(void *)memory;

        CCZP_N(zp) = n;
        ccn_set(n, cczp_prime_writable(zp), s->u);
        if (cczp_init_ws(zp, ws) == CCERR_OK) {
            answer = ccz_bitlen(s) <= 81
                         ? ccprime_fixed_bases(zp, SIZE_MAX, ws)
                         : ccprime_miller_rabin(zp, depth == 0 ? 1 : depth, ccrng_get(), ws);
        }
    }
    give_back(isa, nzp, memory);
    give_back(isa, nws, ws);
    return answer > 0;
}
