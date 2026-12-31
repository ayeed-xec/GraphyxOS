/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* The groups of ccdh. */

#ifndef _CORECRYPTO_CCDH_GP_H_
#define _CORECRYPTO_CCDH_GP_H_

#include <corecrypto/ccdh.h>

/* RFC 3526 section 2, "group 5": 1536 bits, generator 2. It is worth about 90
   to 120 bits of security (section 8), so its private keys have 256 bits. */
ccdh_const_gp_t ccdh_gp_rfc3526group05(void);

#endif /* _CORECRYPTO_CCDH_GP_H_ */
