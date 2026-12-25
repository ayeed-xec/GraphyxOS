/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Our DER codec (ITU-T X.690), private to libcc_kext: it serves this library's
 * own RSA builder (`src/table/rsa_make_pub.c`) and nothing else.
 *
 * It is deliberately NOT `<corecrypto/ccder.h>`. The contract's DER interface
 * (`Kernel/xnu/EXTERNAL_HEADERS/corecrypto/ccder.h`) works in `cc_unit`s --
 * `ccder_decode_uint(cc_size n, cc_unit *r, der, der_end)`,
 * `ccder_encode_integer(cc_size n, const cc_unit *s, der, der_end)` -- and the
 * RSA key encodings sit on top of them. This tree has no `ccn` implementation
 * yet, so those cannot be written; and declaring our byte-oriented functions
 * under the contract's names would hand XNU's calls the wrong signatures, the
 * defect that cost the digest family. One owner per name instead: the contract
 * keeps `ccder_*`, this header owns `cck_der_*` until `ccn` lands and the real
 * interface can be implemented.
 *
 * Semantics are the codec the kernel's own suite already exercises:
 *
 * Decoding works on a cursor pair: `*der` points at the next byte and `der_end`
 * is one past the last byte of the enclosing buffer. Every decoder consumes one
 * complete element from `*der` and, only on success, advances it past that
 * element. On failure it returns -1 and leaves `*der` untouched, so a rejected
 * element can be reported without losing the caller's position. The decoders
 * never allocate and never assert on input.
 *
 * Encoding is write-backwards. The caller supplies a buffer as `[der, der_end)`
 * and the encoder fills it from the end, returning the new start of the encoded
 * element (>= `der`) or NULL if the element would not fit. Because everything
 * already encoded in that buffer ends at the same `der_end`, a constructed
 * element is wrapped with `cck_der_encode_constructed(tag, body_start, der_end)`
 * where `body_start` is the value a previous encode returned.
 *
 * Decoders reject: indefinite length, a length field wider than 4 bytes,
 * a non-minimal length or tag, truncation, unterminated nesting, and, per type,
 * a non-minimal INTEGER, an empty INTEGER, an out-of-range BIT STRING unused
 * count and a malformed OID.
 */

#ifndef _CCK_DER_H_
#define _CCK_DER_H_

#include <corecrypto/cc.h>

#define CCK_DER_CLASS_UNIVERSAL 0u
#define CCK_DER_CLASS_APPLICATION 1u
#define CCK_DER_CLASS_CONTEXT 2u
#define CCK_DER_CLASS_PRIVATE 3u

#define CCK_DER_TAG_INTEGER 2u
#define CCK_DER_TAG_BIT_STRING 3u
#define CCK_DER_TAG_OCTET_STRING 4u
#define CCK_DER_TAG_NULL 5u
#define CCK_DER_TAG_OID 6u
#define CCK_DER_TAG_SEQUENCE 16u

struct cck_der_tag {
    uint8_t cls; /* one of CCK_DER_CLASS_* */
    uint8_t constructed;
    uint32_t number;
};

/* Reads one tag and advances `*der`. */
int cck_der_decode_tag(struct cck_der_tag *tag, const uint8_t **der, const uint8_t *der_end);

/* Reads one definite length and advances `*der`. */
int cck_der_decode_len(size_t *len, const uint8_t **der, const uint8_t *der_end);

/* Reads one tag and one length, leaving `*der` at the content. */
int cck_der_decode_tl(struct cck_der_tag *tag, size_t *len, const uint8_t **der,
                      const uint8_t *der_end);

/*
 * INTEGER. Writes the magnitude big-endian without leading zero bytes and sets
 * `*negative` when the value is negative; zero is magnitude length 0 and not
 * negative. `out` may be NULL only when `cap` is 0. *out_len receives the
 * magnitude length.
 */
int cck_der_decode_integer(const uint8_t **der, const uint8_t *der_end, int *negative, uint8_t *out,
                           size_t cap, size_t *out_len);

/* OCTET STRING, primitive. Copies the content; empty is valid. */
int cck_der_decode_octet_string(const uint8_t **der, const uint8_t *der_end, uint8_t *out,
                                size_t cap, size_t *out_len);

/* BIT STRING, primitive. Copies the data bits; sets the unused-bit count. */
int cck_der_decode_bit_string(const uint8_t **der, const uint8_t *der_end, uint8_t *out, size_t cap,
                              size_t *out_len, unsigned *unused_bits);

/* NULL: tag 5 with length 0. */
int cck_der_decode_null(const uint8_t **der, const uint8_t *der_end);

/* SEQUENCE: returns its content bounds and advances `*der` past the element. */
int cck_der_decode_sequence(const uint8_t **der, const uint8_t *der_end, const uint8_t **content,
                            const uint8_t **content_end);

/* OID as a dotted-decimal string, e.g. "1.2.840.113549.1.1.1". */
int cck_der_decode_oid(const uint8_t **der, const uint8_t *der_end, char *out, size_t cap,
                       size_t *out_len);

/* Encoders. All return the new start or NULL on overflow / invalid input. */
/* Writes the identifier octets; high tag numbers use the long form. */
uint8_t *cck_der_encode_tag(struct cck_der_tag tag, uint8_t *der, uint8_t *der_end);
/* Writes the definite length octets, shortest form, up to 8 length bytes. */
uint8_t *cck_der_encode_len(size_t len, uint8_t *der, uint8_t *der_end);
/* Writes identifier and length octets; the body is written separately. */
uint8_t *cck_der_encode_tl(struct cck_der_tag tag, size_t len, uint8_t *der, uint8_t *der_end);
/* Copies `len` body bytes; caller sized the length octets for them. */
uint8_t *cck_der_encode_body(const uint8_t *body, size_t len, uint8_t *der, uint8_t *der_end);
/* Wraps an already written body in identifier and length octets. */
uint8_t *cck_der_encode_constructed(struct cck_der_tag tag, uint8_t *der, uint8_t *body_start,
                                    uint8_t *der_end);
/* INTEGER from a sign and a big-endian magnitude; a leading zero is added
   when the top bit would otherwise make a positive value look negative. */
uint8_t *cck_der_encode_integer(int negative, const uint8_t *magnitude, size_t magnitude_len,
                                uint8_t *der, uint8_t *der_end);
/* OCTET STRING; tag, length and body in one call. */
uint8_t *cck_der_encode_octet_string(const uint8_t *body, size_t len, uint8_t *der,
                                     uint8_t *der_end);
/* BIT STRING; `unused_bits` above 7 is rejected. */
uint8_t *cck_der_encode_bit_string(const uint8_t *body, size_t len, unsigned unused_bits,
                                   uint8_t *der, uint8_t *der_end);
/* NULL: identifier and a zero length octet. */
uint8_t *cck_der_encode_null(uint8_t *der, uint8_t *der_end);
/* OID from dotted decimal; an arc too large for the encoding is rejected. */
uint8_t *cck_der_encode_oid(const char *dotted, uint8_t *der, uint8_t *der_end);

#endif /* _CCK_DER_H_ */
