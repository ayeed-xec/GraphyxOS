/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The bridge to XNU's crypto table (M8).
 *
 * XNU defines `g_crypto_funcs` itself, as NULL, and fills it only through
 * `register_crypto_functions()`. This is the table that call is handed: one
 * provider, every entry a real entry point of this library.
 *
 * `struct crypto_functions` comes from XNU's own header when the kernel headers
 * are on the include path, and from the byte-for-byte mirror in
 * cryptodispatch.h when they are not, so the provider source compiles in both
 * worlds. Tests/host/libcc_kext_registry compiles it against the real header
 * and proves the two declarations agree.
 */

#ifndef _CORECRYPTO_CCKEXT_H_
#define _CORECRYPTO_CCKEXT_H_

#include <corecrypto/cryptodispatch.h>

/*
 * Returns the table. Built once, on the first call, before any thread can see
 * it; the caller passes it to register_crypto_functions() and does not modify
 * it afterwards.
 */
crypto_functions_t cckeckext_crypto_functions(void);

/*
 * The kernel PRNG, for register_and_init_prng() (`osfmk/prng/prng_random.c`).
 * Returns the provider's function table and stores in `*ctx` the one context
 * those functions run on; the kernel keeps both for its lifetime and calls
 * `init_with_getentropy` first, on the boot CPU, before any other entry.
 *
 * Apple's corecrypto kext makes both registrations from its start routine.
 * This library is linked into the kernel instead of loaded, so the kernel
 * makes them itself, at the point that kext would have started
 * (Manifests/xnu/patches/corecrypto-linked-registration). The provider owns
 * the context's storage (see <corecrypto/cckprng.h>).
 */
struct cckprng_ctx;
struct cckprng_funcs;
const struct cckprng_funcs *cckeckext_kprng_funcs(struct cckprng_ctx **ctx);

/*
 * The kernel PRNG as a ccrng instance, or NULL until register_and_init_prng()
 * has seeded it. ccrng_get() returns this one when there is one. It is safe to
 * call from several CPUs at once.
 */
struct ccrng_state;
struct ccrng_state *cckeckext_kprng_rng(void);

#endif /* _CORECRYPTO_CCKEXT_H_ */
