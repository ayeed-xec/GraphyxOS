/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* MD5 (RFC 1321), kept only for the legacy callers XNU still has. */

#ifndef _CORECRYPTO_CCMD5_H_
#define _CORECRYPTO_CCMD5_H_

#include <corecrypto/ccdigest.h>

const struct ccdigest_info *ccmd5_di(void);

#endif /* _CORECRYPTO_CCMD5_H_ */
