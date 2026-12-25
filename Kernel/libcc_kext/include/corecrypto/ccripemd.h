/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* RIPEMD-160 (Dobbertin, Bosselaers, Preneel 1996), the digest Apple's
 * corecrypto exposes as `ccripemd160_di`. Nothing in the kernel calls it
 * today; it is here so a caller that names the descriptor finds it rather
 * than a missing symbol. */

#ifndef _CORECRYPTO_CCRIPEMD_H_
#define _CORECRYPTO_CCRIPEMD_H_

#include <corecrypto/ccdigest.h>

const struct ccdigest_info *ccripemd160_di(void);

#endif /* _CORECRYPTO_CCRIPEMD_H_ */
