/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * <corecrypto/ccmode_impl.h>, the name XNU's mode code includes.
 *
 * In Apple's tree this file defines the mode structures. Here those structures
 * are this library's (`ccaes.h`, `ccgcm.h`, `ccccm.h`, `ccxts.h`), so a
 * translation unit that includes both <corecrypto/ccmode.h> and this file must
 * not see a second definition of `struct ccmode_ecb` and its siblings.
 *
 * The guard is the same one Apple's file uses, and `ccaes.h` honours it: include
 * this file first or last, the structures appear once.
 */

#ifndef _CORECRYPTO_CCMODE_IMPL_H_
#define _CORECRYPTO_CCMODE_IMPL_H_

#include <corecrypto/ccaes.h>
#include <corecrypto/ccccm.h>
#include <corecrypto/ccgcm.h>
#include <corecrypto/ccmode_compat.h>
#include <corecrypto/ccpad_compat.h>
#include <corecrypto/ccxts.h>

#endif /* _CORECRYPTO_CCMODE_IMPL_H_ */
