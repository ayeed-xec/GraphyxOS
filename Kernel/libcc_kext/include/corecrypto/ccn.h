/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The slice of corecrypto's bignum header the kernel's crypto headers use.
 * A `ccn_` vector is an array of `cc_unit` words, and `ccn_sizeof_size()`
 * rounds a byte count up to a whole number of such words.
 *
 * The kernel uses the sizing macros: `libkern/crypto/aes.h:45,47` and
 * `libkern/crypto/aesxts.h:43` bound fixed-size context buffers with it
 * (`libkern/crypto/des.h:38` includes this header but uses nothing from it).
 * The arithmetic is for RSA, Diffie-Hellman, the curves and CommonCrypto.
 *
 * Written from those call sites; the wording and the rest of Apple's header
 * are under the Internal Use License Agreement and are not reproduced.
 */

#ifndef _CCK_CCN_H_
#define _CCK_CCN_H_

#include <stdint.h>

/*
 * The word width is the target's, which `cc_config.h` states as
 * `CCN_UNIT_SIZE` in the kernel build. When this header is used on its own
 * (the host compile checks) take it from the compiler instead.
 */
#ifndef CCN_UNIT_SIZE
#if defined(__LP64__) || (defined(__SIZEOF_POINTER__) && __SIZEOF_POINTER__ == 8)
#define CCN_UNIT_SIZE 8
#else
#define CCN_UNIT_SIZE 4
#endif
#endif

#if CCN_UNIT_SIZE == 8
typedef uint64_t cc_unit;
#elif CCN_UNIT_SIZE == 4
typedef uint32_t cc_unit;
#else
#error "CCN_UNIT_SIZE must be 4 or 8"
#endif

/*
 * Bytes needed to hold a `_size_`-byte value as whole `cc_unit` words: the
 * same rounding as the contract's `ccn_sizeof(ccn_nof_size(...))`. Callers
 * use the result to bound context buffers, so it must never round down.
 */
#define ccn_sizeof(_bits_) (((_bits_) + 7) / 8)
#define ccn_sizeof_n(_n_) ((_n_) * sizeof(cc_unit))
#define ccn_bitsof_n(_n_) ((_n_) * sizeof(cc_unit) * 8)
#define ccn_bitsof_size(_size_) ((_size_) * 8)
#define CC_BITLEN_TO_BYTELEN(_bits_) (((_bits_) + 7) / 8)
#define ccn_nof(_bits_) (((_bits_) + 8 * sizeof(cc_unit) - 1) / (8 * sizeof(cc_unit)))
#define ccn_sizeof_size(_size_)                                                                    \
    ((((_size_) + sizeof(cc_unit) - 1) / sizeof(cc_unit)) * sizeof(cc_unit))

/*
 * A `ccn_` value is `n` limbs, little-endian by limb: limb 0 holds the least
 * significant bits. Zero limbs above the value are allowed; `ccn_n` reports how
 * many are significant. All of these operate modulo 2**(n * 8 * sizeof(cc_unit))
 * and never allocate. Only the lengths may show in the time a call takes, except
 * where a comment says otherwise.
 */
#include <stddef.h>

typedef size_t cc_size;

/* Number of significant limbs: the length after dropping zero high limbs. The
   time shows the answer. */
cc_size ccn_n(cc_size n, const cc_unit *s);

/* r = a + b. Returns the carry out of the top limb. */
cc_unit ccn_add(cc_size n, cc_unit *r, const cc_unit *a, const cc_unit *b);

/* r = a - b, wrapping around. Returns the borrow out of the top limb. */
cc_unit ccn_sub(cc_size n, cc_unit *r, const cc_unit *a, const cc_unit *b);

/* Compare two n-limb values: -1, 0 or 1. */
int ccn_cmp(cc_size n, const cc_unit *a, const cc_unit *b);

/* Compare an n-limb value with an m-limb one, as numbers. */
int ccn_cmpn(cc_size n, const cc_unit *a, cc_size m, const cc_unit *b);

/* 1 when every limb is zero, else 0. */
int ccn_zero(cc_size n, cc_unit *r);

/* r = s, and r = v. r may be s. */
void ccn_set(cc_size n, cc_unit *r, const cc_unit *s);
void ccn_seti(cc_size n, cc_unit *r, cc_unit v);

/* The number of bits up to the highest one set; 0 for 0. */
size_t ccn_bitlen(cc_size n, const cc_unit *s);

/* Reverse the bytes of the whole vector: limbs to a big-endian string and back. */
void ccn_swap(cc_size n, cc_unit *r);

/* Overwrite n limbs with zero, in a way the compiler may not elide. */
void ccn_clear(cc_size n, cc_unit *r);

/*
 * Import a big-endian byte string into n limbs, zero-filling the rest.
 * Returns 0 on success and -1 when the value needs more than n limbs, in which
 * case r is not written.
 */
int ccn_read_uint(cc_size n, cc_unit *r, size_t data_size, const uint8_t *data);

/*
 * Export the low out_size bytes of s as a big-endian string: the value is
 * zero-padded on the left when out_size exceeds its width, and truncated to its
 * low out_size bytes otherwise. The caller owns the bytes at out_size.
 */
void ccn_write_uint(cc_size n, const cc_unit *s, size_t out_size, void *out);

/* The same, for a caller that relies on the zeros on the left. */
void ccn_write_uint_padded(cc_size n, const cc_unit *s, size_t out_size, void *out);

/* Bytes the value takes without leading zeros; 0 for 0. The time shows nothing,
   the length does. */
size_t ccn_write_uint_size(cc_size n, const cc_unit *s);

/* The value as the content of a DER INTEGER: big endian, at least one byte, and
   a zero in front when the top bit would make it negative. */
size_t ccn_write_int_size(cc_size n, const cc_unit *s);
void ccn_write_int(cc_size n, const cc_unit *s, size_t out_size, void *out);

/* Limbs needed to hold nbytes bytes; 0 for 0. */
cc_size ccn_nof_size(size_t nbytes);

/* Limbs in a byte count already rounded by ccn_sizeof_size(). */
cc_size ccn_nof_sizeof(size_t nbytes);

/* Set bit i, counting from the least significant bit of limb 0. */
void ccn_set_bit(cc_unit *s, size_t i);

#endif /* _CCK_CCN_H_ */
