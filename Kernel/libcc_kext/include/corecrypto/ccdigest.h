/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The digest interface of corecrypto, as the kernel uses it: a
 * `struct ccdigest_info` describes one hash, and `ccdigest_*` drive it over a
 * context the caller sizes with `ccdigest_di_size()`.
 *
 * The layout below is the contract's layout, field for field and macro for
 * macro: a kernel translation unit sizes and fills a `ccdigest_ctx` with the
 * definitions in `Kernel/xnu/EXTERNAL_HEADERS/corecrypto/ccdigest.h` and then
 * calls the functions in this library, so the two must agree or the context
 * is overrun. `Tools/ci/check-corecrypto-contract.sh` compiles this unit
 * against that contract to keep it so.
 *
 * `CCK_MAX_BLOCK`, `CCK_MAX_STATE` and `CCK_MAX_CTX` are ours, not the
 * contract's: a size a context of the widest digest the library does.
 */

#ifndef _CORECRYPTO_CCDIGEST_H_
#define _CORECRYPTO_CCDIGEST_H_

#include <corecrypto/cc.h>

/* Widest block and widest chaining value over every descriptor this library
 * returns, and the context size the macros below derive from them. The widest
 * block is SHA3-224's 144-byte rate, not SHA-512's 128-byte block, and the
 * widest state is the 200-byte Keccak sponge: a `ccdigest_di_decl` of a SHA-3
 * descriptor has to be at least `ccdigest_di_size()` of it, or `ccdigest_init`
 * would clear past the end of the caller's block. */
#define CCK_MAX_BLOCK 144
#define CCK_MAX_STATE 200
#define CCK_MAX_CTX (CCK_MAX_STATE + sizeof(uint64_t) + CCK_MAX_BLOCK + sizeof(unsigned int))
/* Widest digest output (SHA-512 and SHA3-512). Key material and DRBG Key/V are
 * one digest output each, not one state each, so they size by this. */
#define CCK_MAX_DIGEST_OUTPUT 64

struct ccdigest_ctx {
    uint8_t state[1];
} CC_ALIGNED(8);

typedef struct ccdigest_ctx *ccdigest_ctx_t;

struct ccdigest_state {
    uint8_t state[1];
} CC_ALIGNED(8);

typedef struct ccdigest_state *ccdigest_state_t;

struct ccdigest_info {
    size_t output_size; /* digest bytes */
    size_t state_size;  /* chaining bytes */
    size_t block_size;  /* compression bytes */
    size_t oid_size;    /* DER bytes of oid, or 0 */
    const unsigned char *oid;
    const void *initial_state; /* state_size bytes of IV */
    void (*compress)(ccdigest_state_t state, size_t nblocks, const void *data);
    void (*final)(const struct ccdigest_info *di, ccdigest_ctx_t ctx, unsigned char *digest);
    const void *impl; /* reserved, as in the contract */
    void (*compress_parallel)(ccdigest_state_t state1, size_t nblocks1, const void *data1,
                              ccdigest_state_t state2, size_t nblocks2, const void *data2);
};

typedef const struct ccdigest_info *(*ccdigest_info_selector_t)(void);

/* The contract sizes a context exactly from its two arguments, and so does this
 * header, since a caller may keep one in a structure whose size is fixed. For
 * the `_di_` form the contract has a VLA; here it is as wide as the widest
 * digest the library implements, which costs a few bytes of stack. */
#define ccdigest_ctx_size(_state_size_, _block_size_)                                              \
    ((_state_size_) + sizeof(uint64_t) + (_block_size_) + sizeof(unsigned int))
#define ccdigest_di_size(_di_) (ccdigest_ctx_size((_di_)->state_size, (_di_)->block_size))
#define ccdigest_ctx_decl(_state_size_, _block_size_, _name_)                                      \
    cc_ctx_decl_vla(struct ccdigest_ctx, ccdigest_ctx_size((_state_size_), (_block_size_)), _name_)
#define ccdigest_ctx_clear(_state_size_, _block_size_, _name_)                                     \
    cc_clear(ccdigest_ctx_size(_state_size_, _block_size_), _name_)
#define ccdigest_di_decl(_di_, _name_) cc_ctx_decl(struct ccdigest_ctx, CCK_MAX_CTX, _name_)
#define ccdigest_di_clear(_di_, _name_) cc_clear(ccdigest_di_size(_di_), _name_)

/* Context field accessors, the same offsets the contract's macros use. */
#define ccdigest_nbits(_di_, _ctx_) (*((uint64_t *)((ccdigest_ctx_t)(_ctx_))->state))
#define ccdigest_state(_di_, _ctx_)                                                                \
    ((ccdigest_state_t)(((ccdigest_ctx_t)(_ctx_))->state + sizeof(uint64_t)))
/* Apple's name for the same pointer, used by the kernel's corecrypto_md5.c
 * and corecrypto_sha1.c. */
#define ccdigest_state_ccn(_di_, _ctx_) ccdigest_state((_di_), (_ctx_))
/* The same as bytes: CommonDigest.c saves contexts by hand. */
#define ccdigest_state_u8(_di_, _ctx_) ((uint8_t *)ccdigest_state((_di_), (_ctx_)))
#define ccdigest_data(_di_, _ctx_)                                                                 \
    (((ccdigest_ctx_t)(_ctx_))->state + (_di_)->state_size + sizeof(uint64_t))
#define ccdigest_num(_di_, _ctx_)                                                                  \
    (*((unsigned int *)(((ccdigest_ctx_t)(_ctx_))->state + (_di_)->state_size + sizeof(uint64_t) + \
                        (_di_)->block_size)))

/* Starts a digest; the context is the caller's ccdigest_di_decl block. */
void ccdigest_init(const struct ccdigest_info *di, ccdigest_ctx_t ctx);
/* Absorbs `len` bytes; any split of the message is allowed. */
void ccdigest_update(const struct ccdigest_info *di, ccdigest_ctx_t ctx, size_t len,
                     const void *data);
/* Pads and writes di->output_size bytes; the context must not be reused. The
 * contract makes this an inline over `di->final`, and so does this header, so
 * that both worlds expose the same call and no symbol in between. */
static inline void ccdigest_final(const struct ccdigest_info *di, ccdigest_ctx_t ctx,
                                  unsigned char *digest)
{
    di->final(di, ctx, digest);
}
/* init, update and final in one call: `bsd/...` uses it for one-shot hashes. */
void ccdigest(const struct ccdigest_info *di, size_t len, const void *data, void *digest);

/* Fixed-width absorbs, so a caller can hash a scalar without a temporary. All
 * four are big-endian, which is what every signature and KDF in the tree wants. */
void ccdigest_u8(const struct ccdigest_info *di, ccdigest_ctx_t ctx, uint8_t n);
void ccdigest_u16(const struct ccdigest_info *di, ccdigest_ctx_t ctx, uint16_t n);
void ccdigest_u32(const struct ccdigest_info *di, ccdigest_ctx_t ctx, uint32_t n);
void ccdigest_u64(const struct ccdigest_info *di, ccdigest_ctx_t ctx, uint64_t n);
/* Absorbs a big-endian bignum of `nbytes`; `ccn` spells the buffer. */
void ccdigest_ccn(const struct ccdigest_info *di, ccdigest_ctx_t ctx, size_t nbytes,
                  const void *number);

/* Hashes two equal-sized inputs; the contract declares it, the software
 * implementation runs them one after the other. */
void ccdigest_parallel(const struct ccdigest_info *di, size_t data_nbytes, const void *data1,
                       void *digest1, const void *data2, void *digest2);

/*
 * The DER encoding of each digest's OID, tag and length included, at the names
 * XNU names them (register_crypto.h, chunklist.c). A verification call names
 * its digest this way rather than by descriptor.
 */
#define OID_DEF(_VALUE_) ((const unsigned char *)_VALUE_)
#define CC_DIGEST_OID_MD5 OID_DEF("\x06\x08\x2A\x86\x48\x86\xF7\x0D\x02\x05")
#define CC_DIGEST_OID_SHA1 OID_DEF("\x06\x05\x2b\x0e\x03\x02\x1a")
#define CC_DIGEST_OID_SHA224 OID_DEF("\x06\x09\x60\x86\x48\x01\x65\x03\x04\x02\x04")
#define CC_DIGEST_OID_SHA256 OID_DEF("\x06\x09\x60\x86\x48\x01\x65\x03\x04\x02\x01")
#define CC_DIGEST_OID_SHA384 OID_DEF("\x06\x09\x60\x86\x48\x01\x65\x03\x04\x02\x02")
#define CC_DIGEST_OID_SHA512 OID_DEF("\x06\x09\x60\x86\x48\x01\x65\x03\x04\x02\x03")

#endif /* _CORECRYPTO_CCDIGEST_H_ */
