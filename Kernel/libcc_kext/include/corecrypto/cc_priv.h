/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * What libcorecrypto.dylib offers libSystem and nobody else: the fork hooks
 * libSystem's init.c calls. The kernel archive and the static archive do not
 * define them.
 */

#ifndef _CORECRYPTO_CC_PRIV_H_
#define _CORECRYPTO_CC_PRIV_H_

#include <stdint.h>

/*
 * Return codes. Callers compare them by name; everything that is not 0 is a
 * failure. Security writes the number into the text of its errors, so the ones
 * a run on a Mac showed there (R75) have the values it showed, ADR-647. The
 * others are ours.
 */
#define CCERR_OK 0
#define CCERR_VALID_SIGNATURE 0
#define CCERR_KEY_MISMATCH -1 /* observed: two keys of different curves */
#define CCERR_INVALID_SIGNATURE -2
#define CCERR_CALL_SEQUENCE -4
#define CCERR_INTERNAL -5 /* no randomness, or a result that failed its own check */
#define CCERR_MEMORY_ALLOC_FAIL -6
#define CCERR_PARAMETER -7 /* observed: also malformed signatures and points */
#define CCERR_BUFFER_TOO_SMALL -8
#define CCERR_RSA_MESSAGE_SIZE -23 /* observed: a message too long for the key */
#define CCERR_RSA_PADDING -27      /* observed: a decryption without its padding */
#define CCERR_INTEGRITY -69        /* observed: a wrong GCM tag */

/* Big-endian load of four bytes, as used by CommonBigNum.c:290. */
#define CC_LOAD32_BE(_v_, _p_)                                                                     \
    do {                                                                                           \
        const uint8_t *_b_ = (const uint8_t *)(_p_);                                               \
        (_v_) = ((uint32_t)_b_[0] << 24) | ((uint32_t)_b_[1] << 16) | ((uint32_t)_b_[2] << 8) |    \
                (uint32_t)_b_[3];                                                                  \
    } while (0)

/* Big-endian stores, for CommonDigest.c. */
#define CC_STORE32_BE(_v_, _p_)                                                                    \
    do {                                                                                           \
        const uint32_t _w_ = (_v_);                                                                \
        uint8_t *_b_ = (uint8_t *)(_p_);                                                           \
        _b_[0] = (uint8_t)(_w_ >> 24);                                                             \
        _b_[1] = (uint8_t)(_w_ >> 16);                                                             \
        _b_[2] = (uint8_t)(_w_ >> 8);                                                              \
        _b_[3] = (uint8_t)_w_;                                                                     \
    } while (0)
#define CC_STORE64_BE(_v_, _p_)                                                                    \
    do {                                                                                           \
        const uint64_t _w64_ = (_v_);                                                              \
        uint8_t *_b64_ = (uint8_t *)(_p_);                                                         \
        CC_STORE32_BE((uint32_t)(_w64_ >> 32), _b64_);                                             \
        CC_STORE32_BE((uint32_t)_w64_, _b64_ + 4);                                                 \
    } while (0)

/* Keeps the generator still until the matching parent or child call. */
void cc_atfork_prepare(void);
void cc_atfork_parent(void);
/* Drops the state the child shares with its parent, so that the two never
 * draw the same bytes. */
void cc_atfork_child(void);

#endif /* _CORECRYPTO_CC_PRIV_H_ */
