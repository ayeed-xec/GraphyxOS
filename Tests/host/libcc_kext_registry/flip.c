/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The include order XNU's mode code uses, compiled once: the public aggregate,
 * the implementation header, the digest headers XNU names and the random one.
 * If any of them defines a structure twice the build of this file fails, which
 * is the whole point of keeping it.
 */

#include <corecrypto/ccmode.h>
#include <corecrypto/ccmode_impl.h>
#include <corecrypto/ccrng.h>
#include <corecrypto/ccsha1.h>
#include <corecrypto/ccsha2.h>

/* Referenced by the registry check, so the linker keeps this unit. */
const struct ccmode_ecb *cckext_flip_ecb(void);
const struct ccmode_ecb *cckext_flip_ecb(void)
{
    return ccaes_ecb_encrypt_mode();
}
