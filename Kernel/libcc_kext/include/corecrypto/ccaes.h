/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * AES (FIPS 197) and the three modes the kernel asks for first — ECB, CBC and
 * CTR — in the shape corecrypto's callers use: `ccaes_cbc_encrypt_mode()`
 * returns a `const struct ccmode_cbc *`, and the `cccbc_*` macros drive it.
 *
 * Our own layout throughout. A key schedule is `struct ccaes_key` (round keys
 * and the round count); every mode carries that struct as its context, so a
 * caller's context declaration is simply a correctly sized block of bytes.
 */

#ifndef _CORECRYPTO_CCAES_H_
#define _CORECRYPTO_CCAES_H_

#include <corecrypto/cc.h>

#define CCAES_MAX_ROUND_KEYS 60
#define CCAES_BLOCK_SIZE 16
#define CCAES_KEY_SIZE_128 16
#define CCAES_KEY_SIZE_192 24
#define CCAES_KEY_SIZE_256 32

struct ccaes_key {
    uint32_t rk[CCAES_MAX_ROUND_KEYS];
    unsigned rounds;
};

/* CTR may be handed a length that ends mid-block, so its context also holds
 * the unused keystream and how much of it has been consumed. */
struct ccaes_ctr_ctx {
    struct ccaes_key key;
    unsigned char keystream[CCAES_BLOCK_SIZE];
    size_t used;
};

/* One block at a time, on a schedule already expanded. */
void ccaes_expand_key(struct ccaes_key *key, size_t key_len, const void *raw);
/* One-block encryption; `in` and `out` are 16 bytes and may alias. */
void ccaes_encrypt_block(const struct ccaes_key *key, const void *in, void *out);
/* One-block decryption; `in` and `out` are 16 bytes and may alias. */
void ccaes_decrypt_block(const struct ccaes_key *key, const void *in, void *out);

/*
 * Backend seam. Every multi-block loop in the modes goes through this
 * structure, chosen once on first use: AES-NI when the CPU has it, the
 * bitsliced portable path otherwise. Both are constant-time — the portable one
 * by construction (Boolean circuit, no tables), AES-NI because the instruction
 * has no data-dependent timing — so a caller's timing properties do not change
 * with the CPU it runs on. The mode tables stay the contract's; this is the
 * only place the choice is made.
 */
struct ccaes_impl {
    const char *name;
    void (*encrypt_blocks)(const struct ccaes_key *, size_t nblocks, const void *in, void *out);
    void (*decrypt_blocks)(const struct ccaes_key *, size_t nblocks, const void *in, void *out);
    /* CBC feeds back, so the chain stays inside the backend; `iv` is updated. */
    void (*cbc_encrypt)(const struct ccaes_key *, unsigned char *iv, size_t nblocks, const void *in,
                        void *out);
    /* Whole-run fused kernel: one pass, chaining XOR in registers, `iv` updated.
     * NULL means the mode's own loop, which is also the oracle. */
    void (*cbc_decrypt)(const struct ccaes_key *, unsigned char *iv, size_t nblocks, const void *in,
                        void *out);
    /* Optional whole-run kernels. `ctr_blocks` XORs nblocks whole blocks with
     * the keystream from `counter` and advances it; it is used only when the
     * low 32 bits of the counter cannot wrap inside the run. `gcm_blocks`
     * fuses the CTR keystream with the GHASH fold: it absorbs nblocks whole
     * blocks of ciphertext into `y`, leaves the last keystream block in
     * `keystream`, advances `counter`, and returns 0 when it handled the run.
     * NULL in either means the mode's own loop, which every backend has. */
    void (*ctr_blocks)(const struct ccaes_key *, unsigned char *counter, size_t nblocks,
                       const void *in, void *out);
    int (*gcm_blocks)(const struct ccaes_key *, const uint64_t h[2], uint64_t y[2],
                      unsigned char *counter, size_t nblocks, const void *in, void *out,
                      int decrypt, unsigned char *keystream);
    /* Whole-unit XTS kernel: masks nblocks blocks, leaves `t` at the next one. */
    int (*xts_blocks)(const struct ccaes_key *, unsigned char *t, int decrypt, size_t nblocks,
                      const void *in, void *out);
};

/* The backend this CPU will use, and the portable one for a suite that compares
 * them. Neither allocates or fails. */
const struct ccaes_impl *ccaes_impl(void);
const struct ccaes_impl *ccaes_portable_impl(void);

struct ccmode_ecb {
    size_t size; /* sizeof this structure */
    size_t block_size;
    size_t key_size; /* the largest key it takes */
    size_t custom;
    int (*init)(const struct ccmode_ecb *mode, void *ctx, size_t key_len, const void *key);
    int (*ecb)(const void *ctx, size_t nblocks, const void *in, void *out);
};

struct ccmode_cbc {
    size_t size;
    size_t block_size;
    size_t key_size;
    size_t custom;
    int (*init)(const struct ccmode_cbc *mode, void *ctx, size_t key_len, const void *key);
    int (*set_iv)(const struct ccmode_cbc *mode, void *iv, const void *raw_iv);
    int (*crypt)(const struct ccmode_cbc *mode, const void *ctx, const void *iv, size_t nblocks,
                 const void *in, void *out);
};

struct ccmode_ctr {
    size_t size;
    size_t block_size;
    size_t key_size;
    size_t custom;
    int (*init)(const struct ccmode_ctr *mode, void *ctx, size_t key_len, const void *key);
    void (*set_ctr)(const struct ccmode_ctr *mode, void *ctr, const void *raw_ctr);
    int (*crypt)(const struct ccmode_ctr *mode, void *ctx, void *ctr, size_t nbytes, const void *in,
                 void *out);
};

const struct ccmode_ecb *ccaes_ecb_encrypt_mode(void);
const struct ccmode_ecb *ccaes_ecb_decrypt_mode(void);
const struct ccmode_cbc *ccaes_cbc_encrypt_mode(void);
const struct ccmode_cbc *ccaes_cbc_decrypt_mode(void);
const struct ccmode_ctr *ccaes_ctr_crypt_mode(void);

#define ccmode_ecb_ctx_size(mode) ((mode)->size)
#define ccmode_cbc_ctx_size(mode) ((mode)->size)
#define ccmode_ctr_ctx_size(mode) ((size_t)sizeof(struct ccaes_ctr_ctx))
#define ccmode_cbc_iv_size(mode) ((mode)->block_size)
#define ccmode_ctr_iv_size(mode) ((mode)->block_size)

/* Declarations take the size the callers pass; the context is fixed-size. */
#define ccmode_ecb_ctx_decl(_size_, _name_)                                                        \
    unsigned char _name_[sizeof(struct ccaes_key)] CC_ALIGNED(8)
#define ccmode_cbc_ctx_decl(_size_, _name_) ccmode_ecb_ctx_decl(_size_, _name_)
#define ccmode_ctr_ctx_decl(_size_, _name_)                                                        \
    unsigned char _name_[sizeof(struct ccaes_ctr_ctx)] CC_ALIGNED(8)
#define ccmode_cbc_iv_decl(_size_, _name_) unsigned char _name_[CCAES_BLOCK_SIZE] CC_ALIGNED(8)
#define ccmode_ctr_iv_decl(_size_, _name_) ccmode_cbc_iv_decl(_size_, _name_)

#define ccecb_init(mode, ctx, key_len, key) ((mode)->init((mode), (ctx), (key_len), (key)))
#define ccecb_update(mode, ctx, nblocks, in, out) ((mode)->ecb((ctx), (nblocks), (in), (out)))
#define cccbc_init(mode, ctx, key_len, key) ((mode)->init((mode), (ctx), (key_len), (key)))
#define cccbc_set_iv(mode, iv, raw_iv) ((mode)->set_iv((mode), (iv), (raw_iv)))
#define cccbc_update(mode, ctx, iv, nblocks, in, out)                                              \
    ((mode)->crypt((mode), (ctx), (iv), (nblocks), (in), (out)))
#define ccctr_init(mode, ctx, key_len, key) ((mode)->init((mode), (ctx), (key_len), (key)))
#define ccctr_set_ctr(mode, ctr, raw) ((mode)->set_ctr((mode), (ctr), (raw)))
#define ccctr_update(mode, ctx, ctr, nbytes, in, out)                                              \
    ((mode)->crypt((mode), (ctx), (ctr), (nbytes), (in), (out)))

#endif /* _CORECRYPTO_CCAES_H_ */
