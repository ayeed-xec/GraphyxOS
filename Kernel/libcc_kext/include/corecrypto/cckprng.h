/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The kernel PRNG interface of corecrypto, derived from the way XNU's
 * `osfmk/prng/prng_random.c` uses it.
 *
 * `struct cckprng_ctx` stays incomplete on purpose: the kernel only ever holds
 * a pointer to one (`static struct cckprng_ctx *prng_ctx;`), and no
 * translation unit in the live tree takes its `sizeof` or declares an array of
 * it, so the storage is the PRNG provider's business, not ours. A caller that
 * needs the size allocates through the provider, not through this header.
 *
 * `struct cckprng_funcs` is a complete type here because `prng_random.c`
 * declares `static SECURITY_READ_ONLY_LATE(struct cckprng_funcs) prng_funcs;`
 * and copies into it by value (`prng_funcs = *funcs;`), so the compiler must
 * know its size. Its members are exactly the operations that file calls, in
 * the order it first reaches them; nothing in the tree initialises one
 * positionally, so this order is the contract we publish.
 *
 * The PRNG provider is expected to fill the table and own the context; this
 * header declares the shape it must fill, not an implementation.
 */

#ifndef _CORECRYPTO_CCKPRNG_H_
#define _CORECRYPTO_CCKPRNG_H_

#include <stddef.h>
#include <stdint.h>

struct cckprng_ctx;

/*
 * Source of entropy, as `osfmk/prng/entropy.c` implements it: on entry
 * `*entropy_size` is the capacity of `entropy`, on return the number of bytes
 * written, and the return value says whether the sample is usable. `arg` is
 * the value passed beside the callback.
 */
typedef int32_t (*cckprng_getentropy_fn)(size_t *entropy_size, void *entropy, void *arg);

struct cckprng_funcs {
    /*
     * `prng_random.c:343`: ctx, generator count (MAX_CPUS), seed length and
     * seed, nonce length and nonce, the entropy callback, its argument.
     */
    void (*init_with_getentropy)(struct cckprng_ctx *ctx, unsigned max_ngens, size_t seed_nbytes,
                                 const void *seed, size_t nonce_nbytes, const void *nonce,
                                 cckprng_getentropy_fn getentropy, void *getentropy_arg);

    /* `prng_random.c:344` and `:366`: ctx, generator index. */
    void (*initgen)(struct cckprng_ctx *ctx, unsigned gen_idx);

    /* `prng_random.c:349` and `:431`: ctx, entropy length, entropy. */
    void (*reseed)(struct cckprng_ctx *ctx, size_t entropy_nbytes, const void *entropy);

    /* `prng_random.c:373`: ctx. */
    void (*refresh)(struct cckprng_ctx *ctx);

    /*
     * `prng_random.c:405`: ctx, generator index, output length, output.
     */
    void (*generate)(struct cckprng_ctx *ctx, unsigned gen_idx, size_t out_nbytes, void *out);
};

/*
 * The largest single request `generate` must accept. `prng_random.c:403`
 * chunks `read_random()` by it, so any larger request is split by the caller.
 * One MiB is the bound our implementation will enforce; it matches the
 * per-request ceiling of a 2^20-byte Fortuna-style output, and is a power of
 * two so the chunking stays trivial.
 */
#define CCKPRNG_GENERATE_MAX_NBYTES ((size_t)1 << 20)

#endif /* _CORECRYPTO_CCKPRNG_H_ */
