/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The keys of ccec.h over the engines of curve.h: what goes in and out, and in
 * which form.
 */

#include "curve.h"

#include <corecrypto/ccec_priv.h>
#include <corecrypto/cck_der.h>
#include <corecrypto/ccmem.h>

/* SEQUENCE and its length, then two INTEGERs with a sign byte. */
#define SIG_MAX_BYTES (3 + 2 * (2 + 1 + CURVE_MAX_BYTES))

static int engine_mul(ccec_const_cp_t cp, uint8_t *out, const uint8_t *k, const uint8_t *point)
{
    return cp->fast != NULL ? cp->fast->mul(out, k, point) : curve_mul(cp, out, k, point);
}

bool ccec_keysize_is_supported(size_t nbits)
{
    return ccec_get_cp(nbits) != NULL;
}

cc_size ccec_cp_n(ccec_const_cp_t cp)
{
    return curve_n(cp);
}

size_t ccec_cp_prime_bitlen(ccec_const_cp_t cp)
{
    return cp->bits;
}

size_t ccec_cp_order_bitlen(ccec_const_cp_t cp)
{
    return cp->bits;
}

size_t ccec_cp_prime_size(ccec_const_cp_t cp)
{
    return curve_bytes(cp);
}

/* The curve whose coordinates take so many bytes. */
static size_t bits_of_size(size_t bytes)
{
    const size_t bits = bytes == CURVE_MAX_BYTES ? 521 : bytes <= 48 ? 8 * bytes : 0;

    return ccec_keysize_is_supported(bits) ? bits : 0;
}

/*
 * The start of a function with "..." stores the vector registers on x86_64, also with
 * -mno-implicit-float, and the kernel may call this one with the vector unit off. No
 * argument of it is in one of them.
 */
#if defined(__x86_64__)
__attribute__((target("general-regs-only")))
#endif
ccec_const_cp_t
ccec_curve_for_length_lookup(size_t nbits, ...)
{
    ccec_const_cp_t cp;
    __builtin_va_list curves;

    __builtin_va_start(curves, nbits);
    do {
        cp = __builtin_va_arg(curves, ccec_const_cp_t);
    } while (cp != NULL && curve_bytes(cp) != CC_BITLEN_TO_BYTELEN(nbits));
    __builtin_va_end(curves);
    return cp;
}

/* The two coordinates of a key as bytes, and back. */
static void write_xy(ccec_pub_ctx_t key, uint8_t *out)
{
    const cc_size n = ccec_ctx_n(key);
    const size_t bytes = curve_bytes(ccec_ctx_cp(key));

    ccn_write_uint_padded(n, ccec_ctx_x(key), bytes, out);
    ccn_write_uint_padded(n, ccec_ctx_y(key), bytes, out + bytes);
}

static void read_xy(ccec_const_cp_t cp, ccec_pub_ctx_t key, const uint8_t *in)
{
    const size_t bytes = curve_bytes(cp);

    ccec_ctx_init(cp, key);
    (void)ccn_read_uint(curve_n(cp), ccec_ctx_x(key), bytes, in);
    (void)ccn_read_uint(curve_n(cp), ccec_ctx_y(key), bytes, in + bytes);
}

/* The same for bytes from outside: nothing but a point of the curve becomes a key. */
static int import_xy(ccec_const_cp_t cp, ccec_pub_ctx_t key, const uint8_t *in)
{
    struct curve_scratch scratch;
    struct curve_point point;

    if (curve_read_point(cp, &point, in, &scratch) != 0) {
        return CCERR_PARAMETER;
    }
    read_xy(cp, key, in);
    return CCERR_OK;
}

/* Gives a full key the public point of its private number. */
static int derive(ccec_full_ctx_t key)
{
    ccec_const_cp_t cp = ccec_ctx_cp(key);
    uint8_t k[CURVE_MAX_BYTES];
    uint8_t xy[2 * CURVE_MAX_BYTES];
    int status;

    ccn_write_uint_padded(curve_n(cp), ccec_ctx_k(key), curve_bytes(cp), k);
    status = engine_mul(cp, xy, k, NULL);
    if (status == 0) {
        read_xy(cp, ccec_ctx_public(key), xy);
    }
    cc_clear(sizeof(k), k);
    return status == 0 ? CCERR_OK : CCERR_PARAMETER;
}

int ccec_generate_key(ccec_const_cp_t cp, struct ccrng_state *rng, ccec_full_ctx_t key)
{
    int status;

    if (cp == NULL || key == NULL) {
        return CCERR_PARAMETER;
    }
    ccec_ctx_init(cp, ccec_ctx_public(key));
    status = ccn_random_below(curve_n(cp), ccec_ctx_k(key), cczp_prime(cp->q), rng);
    if (status == CCERR_OK) {
        status = derive(key);
    }
    if (status != CCERR_OK) {
        ccn_clear(3 * curve_n(cp), ccec_ctx_x(key));
    }
    return status;
}

int ccec_generate_key_fips(ccec_const_cp_t cp, struct ccrng_state *rng, ccec_full_ctx_t key)
{
    static const uint8_t digest[32] = {
        0xba, 0x78, 0x16, 0xbf, 0x8f, 0x01, 0xcf, 0xea, 0x41, 0x41, 0x40,
        0xde, 0x5d, 0xae, 0x22, 0x23, 0xb0, 0x03, 0x61, 0xa3, 0x96, 0x17,
        0x7a, 0x9c, 0xb4, 0x10, 0xff, 0x61, 0xf2, 0x00, 0x15, 0xad,
    }; /* of "abc" */
    uint8_t sig[SIG_MAX_BYTES];
    size_t sig_len = sizeof(sig);
    bool valid = false;
    int status = ccec_generate_key(cp, rng, key);

    if (status != CCERR_OK) {
        return status;
    }
    status = ccec_sign(key, sizeof(digest), digest, &sig_len, sig, rng);
    if (status == CCERR_OK) {
        status = ccec_verify(ccec_ctx_public(key), sizeof(digest), digest, sig_len, sig, &valid);
    }
    if (status != CCERR_OK || !valid) {
        ccn_clear(3 * curve_n(cp), ccec_ctx_x(key));
        return CCERR_INTERNAL;
    }
    return CCERR_OK;
}

static int read_long(cc_size n, cc_unit *r, size_t len, const uint8_t *in)
{
    while (len > ccn_sizeof_n(n) && in[0] == 0) {
        in++;
        len--;
    }
    return ccn_read_uint(n, r, len, in);
}

int ccec_make_pub(size_t nbits, size_t x_len, const uint8_t *x, size_t y_len, const uint8_t *y,
                  ccec_pub_ctx_t key)
{
    ccec_const_cp_t cp = ccec_get_cp(nbits);
    uint8_t xy[2 * CURVE_MAX_BYTES];

    if (cp == NULL || x == NULL || y == NULL || key == NULL) {
        return CCERR_PARAMETER;
    }
    ccec_ctx_init(cp, key);
    if (read_long(curve_n(cp), ccec_ctx_x(key), x_len, x) != 0 ||
        read_long(curve_n(cp), ccec_ctx_y(key), y_len, y) != 0 ||
        ccn_bitlen(curve_n(cp), ccec_ctx_x(key)) > cp->bits ||
        ccn_bitlen(curve_n(cp), ccec_ctx_y(key)) > cp->bits) {
        return CCERR_PARAMETER;
    }
    write_xy(key, xy);
    return import_xy(cp, key, xy);
}

/* One number of a key without leading zero bytes, as macOS gives it: so its length is
   shown, of the private one too. */
static int write_component(ccec_const_cp_t cp, const cc_unit *number, uint8_t *out, size_t *out_len)
{
    size_t bytes = ccn_write_uint_size(curve_n(cp), number);
    const int fits = bytes <= *out_len;

    cc_declassify(sizeof(bytes), &bytes);
    *out_len = bytes;
    if (!fits) {
        return CCERR_BUFFER_TOO_SMALL;
    }
    ccn_write_uint(curve_n(cp), number, bytes, out);
    return CCERR_OK;
}

int ccec_get_pubkey_components(ccec_pub_ctx_t key, size_t *nbits, uint8_t *x, size_t *x_len,
                               uint8_t *y, size_t *y_len)
{
    int x_status, y_status;

    if (key == NULL || nbits == NULL || x == NULL || x_len == NULL || y == NULL || y_len == NULL) {
        return CCERR_PARAMETER;
    }
    *nbits = ccec_ctx_cp(key)->bits;
    x_status = write_component(ccec_ctx_cp(key), ccec_ctx_x(key), x, x_len);
    y_status = write_component(ccec_ctx_cp(key), ccec_ctx_y(key), y, y_len);
    return x_status != CCERR_OK ? x_status : y_status;
}

int ccec_get_fullkey_components(ccec_full_ctx_t key, size_t *nbits, uint8_t *x, size_t *x_len,
                                uint8_t *y, size_t *y_len, uint8_t *k, size_t *k_len)
{
    int xy_status, k_status;

    if (key == NULL || k == NULL || k_len == NULL) {
        return CCERR_PARAMETER;
    }
    xy_status = ccec_get_pubkey_components(ccec_ctx_public(key), nbits, x, x_len, y, y_len);
    if (xy_status == CCERR_PARAMETER) {
        return xy_status;
    }
    k_status = write_component(ccec_ctx_cp(key), ccec_ctx_k(key), k, k_len);
    return xy_status != CCERR_OK ? xy_status : k_status;
}

/* ---- X9.63 and compact ---- */

size_t ccec_x963_import_pub_size(size_t in_len)
{
    return in_len % 2 == 1 ? bits_of_size(in_len / 2) : 0;
}

size_t ccec_x963_import_priv_size(size_t in_len)
{
    return in_len % 3 == 1 ? bits_of_size(in_len / 3) : 0;
}

int ccec_x963_import_pub(ccec_const_cp_t cp, size_t in_len, const uint8_t *in, ccec_pub_ctx_t key)
{
    if (cp == NULL || in == NULL || key == NULL || in_len != 1 + 2 * curve_bytes(cp) ||
        in[0] != 4) {
        return CCERR_PARAMETER;
    }
    return import_xy(cp, key, in + 1);
}

int ccec_set_priv(ccec_const_cp_t cp, const uint8_t *number, ccec_full_ctx_t key)
{
    int status;

    ccec_ctx_init(cp, ccec_ctx_public(key));
    (void)ccn_read_uint(curve_n(cp), ccec_ctx_k(key), curve_bytes(cp), number);
    status = derive(key);
    if (status != CCERR_OK) {
        ccn_clear(3 * curve_n(cp), ccec_ctx_x(key));
    }
    return status;
}

int ccec_x963_import_priv(ccec_const_cp_t cp, size_t in_len, const uint8_t *in, ccec_full_ctx_t key)
{
    uint8_t xy[2 * CURVE_MAX_BYTES];
    size_t bytes;
    int bad;

    if (cp == NULL || in == NULL || key == NULL || in_len != 1 + 3 * curve_bytes(cp) ||
        in[0] != 4) {
        return CCERR_PARAMETER;
    }
    bytes = curve_bytes(cp);
    ccec_ctx_init(cp, ccec_ctx_public(key));
    if (engine_mul(cp, xy, in + 1 + 2 * bytes, NULL) != 0) {
        return CCERR_PARAMETER;
    }
    bad = cc_cmp_safe(2 * bytes, xy, in + 1) != 0;
    cc_declassify(sizeof(bad), &bad);
    if (bad) {
        return CCERR_PARAMETER;
    }
    read_xy(cp, ccec_ctx_public(key), xy);
    return ccn_read_uint(curve_n(cp), ccec_ctx_k(key), bytes, in + 1 + 2 * bytes) == 0
               ? CCERR_OK
               : CCERR_PARAMETER;
}

size_t ccec_x963_export_size(int full, ccec_pub_ctx_t key)
{
    return 1 + (full ? 3 : 2) * curve_bytes(ccec_ctx_cp(key));
}

void ccec_x963_export(int full, void *out, ccec_full_ctx_t key)
{
    const size_t bytes = curve_bytes(ccec_ctx_cp(key));
    uint8_t *to = out;

    to[0] = 4;
    write_xy(ccec_ctx_public(key), to + 1);
    if (full) {
        ccn_write_uint_padded(ccec_ctx_n(key), ccec_ctx_k(key), bytes, to + 1 + 2 * bytes);
    }
}

int ccec_import_pub(ccec_const_cp_t cp, size_t in_len, const uint8_t *in, ccec_pub_ctx_t key)
{
    return ccec_x963_import_pub(cp, in_len, in, key);
}

size_t ccec_export_pub_size(ccec_pub_ctx_t key)
{
    return ccec_x963_export_size(0, key);
}

int ccec_export_pub(ccec_pub_ctx_t key, void *out)
{
    if (key == NULL || out == NULL) {
        return CCERR_PARAMETER;
    }
    ccec_x963_export(0, out, (ccec_full_ctx_t)(void *)key);
    return CCERR_OK;
}

size_t ccec_compact_import_pub_size(size_t in_len)
{
    return bits_of_size(in_len);
}

int ccec_compact_import_pub(ccec_const_cp_t cp, size_t in_len, const uint8_t *in,
                            ccec_pub_ctx_t key)
{
    struct curve_scratch scratch;
    struct curve_point point;
    uint8_t xy[2 * CURVE_MAX_BYTES];

    if (cp == NULL || in == NULL || key == NULL || in_len != curve_bytes(cp) ||
        curve_lift_x_vartime(cp, &point, in, &scratch) != 0 ||
        curve_write_point(cp, xy, &point, &scratch) != 0) {
        return CCERR_PARAMETER;
    }
    read_xy(cp, key, xy);
    return CCERR_OK;
}

size_t ccec_compact_export_size(int full, ccec_pub_ctx_t key)
{
    return (full ? 2 : 1) * curve_bytes(ccec_ctx_cp(key));
}

void ccec_compact_export_pub(void *out, ccec_pub_ctx_t key)
{
    ccn_write_uint_padded(ccec_ctx_n(key), ccec_ctx_x(key), curve_bytes(ccec_ctx_cp(key)), out);
}

/* ---- ECDSA ---- */

/* The leftmost bits of a digest as a number of the curve's size (FIPS 186-5 6.4.1). */
static void digest_number(ccec_const_cp_t cp, size_t len, const uint8_t *digest, uint8_t *e)
{
    const size_t bytes = curve_bytes(cp);
    const unsigned extra = (unsigned)(8 * bytes - cp->bits);

    memset(e, 0, bytes);
    if (len < bytes) {
        if (len != 0) {
            memcpy(e + bytes - len, digest, len);
        }
        return;
    }
    memcpy(e, digest, bytes);
    if (extra != 0) {
        for (size_t i = bytes; i-- > 0;) {
            e[i] = (uint8_t)(e[i] >> extra | (i > 0 ? e[i - 1] << (8 - extra) : 0));
        }
    }
}

/* A number as an INTEGER in front of `end`; its first byte comes back. */
static uint8_t *write_integer(uint8_t *end, size_t bytes, const uint8_t *number)
{
    size_t len = bytes;

    while (len > 1 && number[bytes - len] == 0) {
        len--;
    }
    end -= len;
    memcpy(end, number + bytes - len, len);
    if ((end[0] & 0x80) != 0) {
        *--end = 0;
        len++;
    }
    *--end = (uint8_t)len;
    *--end = CCK_DER_TAG_INTEGER;
    return end;
}

size_t ccec_sign_max_size(ccec_const_cp_t cp)
{
    const size_t content = 2 * (2 + CC_BITLEN_TO_BYTELEN(cp->bits + 1));

    return (content < 0x80 ? 2 : 3) + content;
}

int ccec_sign(ccec_full_ctx_t key, size_t digest_len, const uint8_t *digest, size_t *sig_len,
              uint8_t *sig, struct ccrng_state *rng)
{
    uint8_t k[CURVE_MAX_BYTES], e[CURVE_MAX_BYTES], r[CURVE_MAX_BYTES], s[CURVE_MAX_BYTES];
    uint8_t hedge[CURVE_HEDGE_BYTES];
    uint8_t der[SIG_MAX_BYTES];
    uint8_t *const end = der + sizeof(der);
    uint8_t *start = end;
    ccec_const_cp_t cp;
    size_t bytes, len;
    int status;

    if (key == NULL || (digest == NULL && digest_len != 0) || sig_len == NULL || sig == NULL) {
        return CCERR_PARAMETER;
    }
    if (ccrng_generate(rng, sizeof(hedge), hedge) != 0) {
        return CCERR_INTERNAL;
    }
    cp = ccec_ctx_cp(key);
    bytes = curve_bytes(cp);
    digest_number(cp, digest_len, digest, e);
    ccn_write_uint_padded(curve_n(cp), ccec_ctx_k(key), bytes, k);
    status =
        cp->fast != NULL ? cp->fast->sign(r, s, e, k, hedge) : curve_sign(cp, r, s, e, k, hedge);
    cc_clear(sizeof(k), k);
    cc_clear(sizeof(hedge), hedge);
    if (status != 0) {
        return CCERR_PARAMETER;
    }

    /* The signature is public. */
    cc_declassify(bytes, r);
    cc_declassify(bytes, s);
    start = write_integer(start, bytes, s);
    start = write_integer(start, bytes, r);
    len = (size_t)(end - start);
    *--start = (uint8_t)len;
    if (len >= 0x80) {
        *--start = 0x81;
    }
    *--start = 0x20 | CCK_DER_TAG_SEQUENCE;
    len = (size_t)(end - start);
    if (*sig_len < len) {
        /* Not this one's length: the next may be longer. */
        *sig_len = ccec_sign_max_size(cp);
        return CCERR_BUFFER_TOO_SMALL;
    }
    memcpy(sig, start, len);
    *sig_len = len;
    return CCERR_OK;
}

/*
 * An INTEGER that is not negative, as a number of `bytes` bytes. One that does
 * not fit is no error but no part of a good signature either: *fits is cleared.
 */
static int read_integer(const uint8_t **der, const uint8_t *end, size_t bytes, uint8_t *number,
                        bool *fits)
{
    struct cck_der_tag tag;
    const uint8_t *p = *der;
    size_t len;

    if (cck_der_decode_tl(&tag, &len, &p, end) != 0 || tag.cls != CCK_DER_CLASS_UNIVERSAL ||
        tag.constructed != 0 || tag.number != CCK_DER_TAG_INTEGER || len == 0 ||
        len > (size_t)(end - p) || (p[0] & 0x80) != 0 ||
        (len > 1 && p[0] == 0 && (p[1] & 0x80) == 0)) {
        return -1;
    }
    *der = p + len;
    if (p[0] == 0) {
        p++;
        len--;
    }
    if (len > bytes) {
        *fits = false;
        return 0;
    }
    memset(number, 0, bytes - len);
    memcpy(number + bytes - len, p, len);
    return 0;
}

int ccec_verify(ccec_pub_ctx_t key, size_t digest_len, const uint8_t *digest, size_t sig_len,
                const uint8_t *sig, bool *valid)
{
    uint8_t e[CURVE_MAX_BYTES], r[CURVE_MAX_BYTES], s[CURVE_MAX_BYTES];
    uint8_t xy[2 * CURVE_MAX_BYTES];
    ccec_const_cp_t cp;
    const uint8_t *p, *end, *sig_end;
    size_t bytes;
    bool fits = true;

    if (valid == NULL) {
        return CCERR_PARAMETER;
    }
    *valid = false;
    if (key == NULL || (digest == NULL && digest_len != 0) || sig == NULL) {
        return CCERR_PARAMETER;
    }
    cp = ccec_ctx_cp(key);
    bytes = curve_bytes(cp);
    sig_end = sig + sig_len;
    if (cck_der_decode_sequence(&sig, sig_end, &p, &end) != 0 || sig != sig_end ||
        read_integer(&p, end, bytes, r, &fits) != 0 ||
        read_integer(&p, end, bytes, s, &fits) != 0 || p != end) {
        return CCERR_PARAMETER;
    }
    if (fits) {
        digest_number(cp, digest_len, digest, e);
        write_xy(key, xy);
        *valid =
            (cp->fast != NULL ? cp->fast->verify(r, s, e, xy) : curve_verify(cp, r, s, e, xy)) == 0;
    }
    return CCERR_OK;
}

/* ---- ECDH and blinding ---- */

/* xy = [k of a] b */
static int multiply_keys(ccec_full_ctx_t a, ccec_pub_ctx_t b, uint8_t *xy)
{
    ccec_const_cp_t cp = ccec_ctx_cp(a);
    uint8_t k[CURVE_MAX_BYTES];
    int status;

    if (cp == NULL || ccec_ctx_cp(b) == NULL) {
        return CCERR_PARAMETER;
    }
    if (cp != ccec_ctx_cp(b)) {
        return CCERR_KEY_MISMATCH;
    }
    ccn_write_uint_padded(curve_n(cp), ccec_ctx_k(a), curve_bytes(cp), k);
    write_xy(b, xy);
    status = engine_mul(cp, xy, k, xy);
    cc_clear(sizeof(k), k);
    return status == 0 ? CCERR_OK : CCERR_PARAMETER;
}

int ccecdh_compute_shared_secret(ccec_full_ctx_t private_key, ccec_pub_ctx_t public_key,
                                 size_t *out_len, uint8_t *out, CC_UNUSED struct ccrng_state *rng)
{
    uint8_t xy[2 * CURVE_MAX_BYTES];
    size_t bytes;
    int status;

    if (private_key == NULL || public_key == NULL || out_len == NULL || out == NULL ||
        ccec_ctx_cp(private_key) == NULL) {
        return CCERR_PARAMETER;
    }
    bytes = curve_bytes(ccec_ctx_cp(private_key));
    if (*out_len < bytes) {
        *out_len = bytes;
        return CCERR_BUFFER_TOO_SMALL;
    }
    status = multiply_keys(private_key, public_key, xy);
    if (status == CCERR_OK) {
        memcpy(out, xy, bytes);
        *out_len = bytes;
    }
    cc_clear(sizeof(xy), xy);
    return status;
}

int ccec_generate_blinding_keys(ccec_const_cp_t cp, struct ccrng_state *rng, ccec_full_ctx_t blind,
                                ccec_full_ctx_t unblind)
{
    cc_unit ws[CCN_INVMOD_WS(CURVE_MAX_N)];
    int status;

    if (cp == NULL || blind == NULL || unblind == NULL) {
        return CCERR_PARAMETER;
    }
    ccec_ctx_init(cp, ccec_ctx_public(unblind));
    ccn_clear(3 * curve_n(cp), ccec_ctx_x(unblind));
    status = ccec_generate_key(cp, rng, blind);
    if (status != CCERR_OK) {
        return status;
    }
    status = ccn_invmod(curve_n(cp), ccec_ctx_k(unblind), ccec_ctx_k(blind), cczp_prime(cp->q), ws);
    ccn_clear(CCN_INVMOD_WS(CURVE_MAX_N), ws);
    return status == CCERR_OK ? derive(unblind) : status;
}

static int blind_key(ccec_full_ctx_t number, ccec_pub_ctx_t key, ccec_pub_ctx_t out)
{
    uint8_t xy[2 * CURVE_MAX_BYTES];
    int status;

    if (number == NULL || key == NULL || out == NULL) {
        return CCERR_PARAMETER;
    }
    status = multiply_keys(number, key, xy);
    if (status == CCERR_OK) {
        read_xy(ccec_ctx_cp(number), out, xy);
    }
    cc_clear(sizeof(xy), xy);
    return status;
}

int ccec_blind(CC_UNUSED struct ccrng_state *rng, ccec_full_ctx_t blind, ccec_pub_ctx_t key,
               ccec_pub_ctx_t blinded)
{
    return blind_key(blind, key, blinded);
}

int ccec_unblind(CC_UNUSED struct ccrng_state *rng, ccec_full_ctx_t unblind, ccec_pub_ctx_t key,
                 ccec_pub_ctx_t unblinded)
{
    return blind_key(unblind, key, unblinded);
}
