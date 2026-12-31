/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * ANSI X9.63 KDF (the `ccansikdf` Apple ships): the key is
 *
 *   Hash(Z || [Counter]_4 || SharedInfo)
 *
 * concatenated over Counter = 1, 2, ... until the requested length is filled,
 * with Counter big-endian.
 */

#ifndef _CORECRYPTO_CCANSIKDF_H_
#define _CORECRYPTO_CCANSIKDF_H_

#include <corecrypto/ccdigest.h>

/* Returns 0, or -1 for no digest, a missing buffer or more output than the
 * counter can number, with nothing written. */
int ccansikdf_x963(const struct ccdigest_info *di, size_t z_nbytes, const void *z,
                   size_t shared_info_nbytes, const void *shared_info, size_t key_nbytes,
                   void *key);

#endif /* _CORECRYPTO_CCANSIKDF_H_ */
