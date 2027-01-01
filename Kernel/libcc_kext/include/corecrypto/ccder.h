/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * DER (ITU-T X.690) the way Security's files read and write it.
 *
 * Decoders take the bytes from `der` to `der_end` and return the place after
 * what they read, or NULL; encoders write backwards from `der_end`, never
 * before `der`, and return where the encoding starts, or NULL when there is no
 * room. Both return NULL when they are given NULL to go on from, so calls nest
 * and one test at the end is enough.
 *
 * Reading is strict (X.690 section 10): the shortest form of tag, length and
 * INTEGER is the only one, and nothing reaches past `der_end`. Numbers are n
 * limbs, least significant first, and never negative. Time depends on lengths
 * and, when an INTEGER is written, on how many zeros it starts with.
 */

#ifndef _CORECRYPTO_CCDER_H_
#define _CORECRYPTO_CCDER_H_

#include <corecrypto/cc.h>
#include <corecrypto/ccn.h>

#include <stddef.h>
#include <stdint.h>

/*
 * Class and constructed bit, which are the top three bits of the identifier
 * octet, on top, and the number below. CoreEntitlements' der_vm.h keeps an
 * unsigned long and a pair of pointers in its own structures, so both types
 * stay as they are.
 */
typedef unsigned long ccder_tag;

typedef struct ccder_read_blob {
    const unsigned char *der;
    const unsigned char *der_end;
} ccder_read_blob;

#define CCDER_TAG_TOP_(_bits_) ((ccder_tag)(_bits_) << (8 * sizeof(ccder_tag) - 3))
#define CCDER_TAG_NUMBER_ (~CCDER_TAG_TOP_(7))

#define CCDER_UNIVERSAL CCDER_TAG_TOP_(0)
#define CCDER_CONSTRUCTED CCDER_TAG_TOP_(1)
#define CCDER_APPLICATION CCDER_TAG_TOP_(2)
#define CCDER_CONTEXT_SPECIFIC CCDER_TAG_TOP_(4)
#define CCDER_PRIVATE CCDER_TAG_TOP_(6)

#define CCDER_BOOLEAN ((ccder_tag)1)
#define CCDER_INTEGER ((ccder_tag)2)
#define CCDER_BIT_STRING ((ccder_tag)3)
#define CCDER_OCTET_STRING ((ccder_tag)4)
#define CCDER_NULL ((ccder_tag)5)
#define CCDER_OBJECT_IDENTIFIER ((ccder_tag)6)
#define CCDER_SEQUENCE ((ccder_tag)16)
#define CCDER_SET ((ccder_tag)17)
#define CCDER_CONSTRUCTED_SEQUENCE (CCDER_SEQUENCE | CCDER_CONSTRUCTED)
#define CCDER_CONSTRUCTED_SET (CCDER_SET | CCDER_CONSTRUCTED)

/* Bytes of an element with `len` bytes in it, header included, and of an
   INTEGER. SIZE_MAX when there is no such size. */
size_t ccder_sizeof(ccder_tag tag, size_t len);
size_t ccder_sizeof_integer(cc_size n, const cc_unit *s);

/* The header of an element with `len` bytes in it, `size` bytes as they are,
   and an INTEGER. */
uint8_t *ccder_encode_tl(ccder_tag tag, size_t len, const uint8_t *der, uint8_t *der_end);
uint8_t *ccder_encode_body(size_t size, const uint8_t *body, const uint8_t *der, uint8_t *der_end);
uint8_t *ccder_encode_integer(cc_size n, const cc_unit *s, const uint8_t *der, uint8_t *der_end);

/* The header in front of what was written from body_start to body_end. */
uint8_t *ccder_encode_constructed_tl(ccder_tag tag, const uint8_t *body_end, const uint8_t *der,
                                     uint8_t *body_start);

/* The header of an element that has to have this tag. *len is what is in it,
   and all of that is there. */
const uint8_t *ccder_decode_tl(ccder_tag tag, size_t *len, const uint8_t *der,
                               const uint8_t *der_end);

/* The same, giving the end of what is in it. */
const uint8_t *ccder_decode_constructed_tl(ccder_tag tag, const uint8_t **body_end,
                                           const uint8_t *der, const uint8_t *der_end);
const uint8_t *ccder_decode_sequence_tl(const uint8_t **body_end, const uint8_t *der,
                                        const uint8_t *der_end);

/* A SEQUENCE of exactly two INTEGERs that fit n limbs, such as an ECDSA
   signature. r and s are 0 when it is none. */
const uint8_t *ccder_decode_seqii(cc_size n, cc_unit *r, cc_unit *s, const uint8_t *der,
                                  const uint8_t *der_end);

#endif /* _CORECRYPTO_CCDER_H_ */
