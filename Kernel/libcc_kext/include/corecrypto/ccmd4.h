/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* MD4 (RFC 1320), kept only for the legacy callers XNU still has. */

#ifndef _CORECRYPTO_CCMD4_H_
#define _CORECRYPTO_CCMD4_H_

#include <corecrypto/ccdigest.h>

const struct ccdigest_info *ccmd4_di(void);

#endif /* _CORECRYPTO_CCMD4_H_ */
