/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * SHA-3 (224/256/384/512) and SHAKE128/256, FIPS 202.
 *
 * A `struct ccdigest_info` (ccdigest.h) cannot describe SHA-3: the sponge has
 * a rate and a domain-separation byte in its padding instead of a block size
 * and an appended length, and its 200-byte state does not fit the 64-byte
 * `state` of `struct ccdigest_ctx`. The struct is shared with SHA-1/SHA-2, so
 * it is left untouched here; instead `struct ccsha3_info` starts with a
 * `struct ccdigest_info` for the common fields (size, name) and adds the
 * sponge parameters, and the `ccsha3_*` calls below drive the 200-byte state.
 *
 * The `ccsha3_*_di()` functions return `&info->di`, so a caller that only
 * wants the output size or name can use the usual type — and so the generic
 * `ccdigest_init/update/final` and `cchmac` work too: each descriptor carries
 * the sponge `compress` at its own rate and a `final` that applies FIPS 202's
 * pad10*1 with the domain byte. `ccsha3_*` below is the direct route and skips
 * the generic engine's buffering.
 */

#ifndef _CORECRYPTO_CCSHA3_H_
#define _CORECRYPTO_CCSHA3_H_

#include <corecrypto/ccdigest.h>
#include <stdint.h>

/* The widest rate is SHAKE128's: 168 bytes = (1600 - 2*128) / 8. */
#define CCSHA3_MAX_RATE 168
#define CCSHA3_STATE_BYTES 200

/* Domain-separation bytes, FIPS 202 section 6.1 and 6.2. */
#define CCSHA3_DOMAIN_SHA3 0x06
#define CCSHA3_DOMAIN_SHAKE 0x1f

/*
 * `struct ccdigest_info` comes first: `di.state_size` is 200 and
 * `di.block_size` is the rate. Everything after `di` is what FIPS 202 needs and
 * what `di.compress`/`di.final` are built from: the rate and the domain byte.
 */
struct ccsha3_info {
    struct ccdigest_info di;
    size_t rate;          /* bytes absorbed per permutation */
    unsigned char domain; /* 0x06 for SHA-3, 0x1f for SHAKE */
};

/*
 * The sponge context. It is larger than `struct ccdigest_ctx` on purpose and
 * is what ccsha3_* and ccshake_* operate on.
 */
struct ccsha3_ctx {
    uint64_t state[25];
    size_t rate;
    size_t index; /* bytes buffered in `buf`, 0..rate */
    unsigned char domain;
    unsigned char buf[CCSHA3_MAX_RATE];
};

/* Keccak-f[1600] and the byte-level sponge, driven by keccak.c. */
void cckeccak_f1600(uint64_t state[25]);
/* Initialises a sponge for `rate` bytes per permutation with the given domain. */
void cckeccak_init(struct ccsha3_ctx *ctx, size_t rate, unsigned char domain);
/* Absorbs `len` bytes, permuting whenever `rate` fills. */
void cckeccak_absorb(struct ccsha3_ctx *ctx, size_t len, const void *data);
/* Pads with `domain` and 0x80, then permutes: the state is ready to squeeze. */
void cckeccak_pad(struct ccsha3_ctx *ctx);
/* Squeezes `outlen` bytes; may be called repeatedly for a longer XOF stream. */
void cckeccak_squeeze(struct ccsha3_ctx *ctx, size_t outlen, unsigned char *out);

/* SHA-3 digest descriptions (FIPS 202 section 6.1). */
const struct ccdigest_info *ccsha3_224_di(void);
const struct ccdigest_info *ccsha3_256_di(void);
const struct ccdigest_info *ccsha3_384_di(void);
const struct ccdigest_info *ccsha3_512_di(void);

/* SHA-3 hashing over the 200-byte sponge context. */
void ccsha3_init(const struct ccdigest_info *di, struct ccsha3_ctx *ctx);
void ccsha3_update(const struct ccdigest_info *di, struct ccsha3_ctx *ctx, size_t len,
                   const void *data);
/* Writes di->output_size bytes and clears the context. */
void ccsha3_final(const struct ccdigest_info *di, struct ccsha3_ctx *ctx, unsigned char *digest);
void ccsha3_digest(const struct ccdigest_info *di, size_t len, const void *data,
                   unsigned char *digest);

/* SHAKE128/256 (FIPS 202 section 6.2): absorb, then squeeze as many bytes. */
void ccshake128_init(struct ccsha3_ctx *ctx);
/* See ccshake128_init; SHAKE256 uses a 136-byte rate. */
void ccshake256_init(struct ccsha3_ctx *ctx);
/* Absorbs input; call before ccshake_final. */
void ccshake_update(struct ccsha3_ctx *ctx, size_t len, const void *data);
/* Pads the sponge; no further ccshake_update is allowed afterwards. */
void ccshake_final(struct ccsha3_ctx *ctx);
/* Squeezes `outlen` bytes; may be called repeatedly to extend the stream. */
void ccshake_squeeze(struct ccsha3_ctx *ctx, size_t outlen, unsigned char *out);
/* One-shot SHAKE128: absorb `inlen` bytes, write `outlen`. */
void ccshake128(size_t outlen, unsigned char *out, size_t inlen, const void *in);
/* One-shot SHAKE256: absorb `inlen` bytes, write `outlen`. */
void ccshake256(size_t outlen, unsigned char *out, size_t inlen, const void *in);

#endif /* _CORECRYPTO_CCSHA3_H_ */
