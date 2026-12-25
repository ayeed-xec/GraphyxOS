/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Private digest entry points of corecrypto, as libcc_kext provides them.
 * Apple's header of this name is under the Internal Use License Agreement, so
 * this one is written from the kernel's call sites and carries nothing else.
 *
 * Measured surface: `osfmk/prng/prng_random.c:40` includes this header and
 * uses no symbol from it -- both of its digests arrive as `struct
 * ccdigest_info` from `ccdigest.h` (`&ccsha512_ltc_di` at :162,
 * `&ccsha256_ltc_di` at :196). The kernel sources that did use the private
 * helpers (`ccdigest_copy_state()`, `ccdigest_final_64be()`,
 * `ccdigest_final_64le()`) are the
 * C files under `osfmk/corecrypto/` that `Tools/xnuhook/src/compile.rs` replaces
 * with libcc_kext units, and libcc_kext defines none of those helpers.
 * Declaring one here would make an extern that the kernel link cannot
 * resolve, so none is declared.
 *
 * `ccdigest_state_ccn()` is the exception: it needs no symbol of its own,
 * so `ccdigest.h` provides it as a macro over the ordinary context layout.
 *
 * The public digest interface lives in `<corecrypto/ccdigest.h>`; this header
 * includes it so a translation unit that includes only this file still sees
 * `struct ccdigest_info` and the context types.
 */

#ifndef _CCK_CCDIGEST_PRIV_H_
#define _CCK_CCDIGEST_PRIV_H_

#include <corecrypto/ccdigest.h>

#endif /* _CCK_CCDIGEST_PRIV_H_ */
