/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * SHA-1 and SHA-2 (256/384/512). XNU writes `ccsha256_di()` — a call, not a
 * symbol — so each one is a function returning its `struct ccdigest_info`;
 * `bsd/netinet6/ah_core.c:388` reads the same pointer out of
 * `g_crypto_funcs->ccsha256_di`.
 */

#ifndef _CORECRYPTO_CCSHA_H_
#define _CORECRYPTO_CCSHA_H_

#include <corecrypto/ccdigest.h>

const struct ccdigest_info *ccsha1_di(void);
const struct ccdigest_info *ccsha224_di(void);
const struct ccdigest_info *ccsha256_di(void);
const struct ccdigest_info *ccsha384_di(void);
const struct ccdigest_info *ccsha512_di(void);
const struct ccdigest_info *ccsha512_224_di(void);
const struct ccdigest_info *ccsha512_256_di(void);

#endif /* _CORECRYPTO_CCSHA_H_ */
