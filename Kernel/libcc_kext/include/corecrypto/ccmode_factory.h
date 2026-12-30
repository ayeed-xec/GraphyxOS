/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * <corecrypto/ccmode_factory.h>, a name CommonCrypto's
 * `lib/corecryptoSymmetricBridge.h` includes and takes nothing from: every mode
 * object it uses comes from an accessor such as `ccaes_cbc_encrypt_mode()`.
 * The one thing it does need is a declaration of memcpy(3), which that file calls
 * without including <string.h> itself. This header is not for the kernel.
 *
 * What a caller could use to build its own mode object is not documented in any
 * public place, so none is offered here.
 */

#ifndef _CORECRYPTO_CCMODE_FACTORY_H_
#define _CORECRYPTO_CCMODE_FACTORY_H_

#include <string.h>

#include <corecrypto/ccmode.h>

#endif /* _CORECRYPTO_CCMODE_FACTORY_H_ */
