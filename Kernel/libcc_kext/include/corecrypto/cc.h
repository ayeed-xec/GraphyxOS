/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The subset of corecrypto's <cc.h> the kernel uses: constant-time helpers and
 * the clearing primitive. Written from the kernel's own call sites, not from
 * Apple's header, which is under the Internal Use License Agreement.
 */

#ifndef _CORECRYPTO_CC_H_
#define _CORECRYPTO_CC_H_

#include <stddef.h>
#include <stdint.h>

/* CommonBigNum.c and CommonHMAC.c call memcpy() and strlen() with no header but
 * ours to declare them. The kernel and dyld have no <string.h>. */
#if !defined(KERNEL) && !defined(CCGLUE_FREESTANDING) && defined(__has_include)
#if __has_include(<string.h>)
#include <string.h>
#endif
#endif

/*
 * Apple's <cc_config.h> and <cc_impl.h> used to be included here when present
 * (`__has_include`) because they owned the configuration and implementation
 * kinds. Those files are pruned from the vendored tree (VENDORS), and this
 * header defines every macro below itself, so taking a foreign definition would
 * only reintroduce the shape mismatch that broke `ccdigest_ctx_decl` before:
 * one declaration of the interface, in this directory.
 */

#ifndef CC_MIN
#define CC_MIN(_a_, _b_) ((_a_) < (_b_) ? (_a_) : (_b_))
#endif
#ifndef CC_MAX
#define CC_MAX(_a_, _b_) ((_a_) > (_b_) ? (_a_) : (_b_))
#endif

#ifndef CC_ALIGNED
#define CC_ALIGNED(x) __attribute__((aligned(x)))
#endif

/* The remaining macros Apple's headers are written against (ccmode_impl.h,
 * ccdigest_impl.h, ccmode.h). Shapes follow the places XNU uses them: a
 * context of _alignment_ bytes, the mode-function name with no decoration,
 * a compile-time assert, and the ctx-depth arithmetic cc_ctx_decl needs. */
#define cc_concat_(a, b) a##b
#define cc_concat(a, b) cc_concat_(a, b)

#ifndef cc_assert
#define cc_assert(x) ((void)0)
#endif

#ifndef cc_static_assert
#define cc_static_assert(e, m) _Static_assert(e, m)
#endif

#ifndef CC_MAX_ALIGNMENT
#define CC_MAX_ALIGNMENT ((size_t)16)
#endif

#define cc_pad_align(_size_) (((_size_) + CC_MAX_ALIGNMENT - 1) & ~(CC_MAX_ALIGNMENT - 1))

#define cc_ctx_n(_type_, _size_) ((_size_) + sizeof(_type_) - 1) / sizeof(_type_)

/* A context of `_size_` bytes declared as an array of `_type_`, named
 * `_name_`: the contract's macro, one member declaration, so it is valid both
 * at block scope (where the array decays to the pointer the call sites pass)
 * and inside a `typedef struct` — `libkern/libkern/crypto/sha2.h` declares
 * `SHA256_CTX` with it, and a pointer-plus-initialiser expansion is not a
 * declarator there. */
#ifndef cc_ctx_decl
#define cc_ctx_decl(_type_, _size_, _name_) _type_ _name_[cc_ctx_n(_type_, (_size_))]
#endif
/* The same declaration for a size known only at run time (a mode's `size` or
 * `block_size` field): a variable-length array. The kernel compiles its
 * callers with -Werror and without -Wno-vla, so the declaration carries its
 * own diagnostic scope: -Wvla is off for the declarator alone and back to the
 * caller's setting at the next token. Constant-size callers use cc_ctx_decl,
 * where -Wvla stays in force. */
#ifndef cc_ctx_decl_vla
#if defined(__clang__)
#define cc_ctx_decl_vla(_type_, _size_, _name_)                                                    \
    _Pragma("clang diagnostic push") _Pragma("clang diagnostic ignored \"-Wvla\"")                 \
        cc_ctx_decl(_type_, _size_, _name_) _Pragma("clang diagnostic pop")
#else
#define cc_ctx_decl_vla(_type_, _size_, _name_) cc_ctx_decl(_type_, _size_, _name_)
#endif
#endif

#ifndef cc_aligned_struct
#define cc_aligned_struct(_alignment_)                                                             \
    typedef struct {                                                                               \
        uint8_t b[_alignment_];                                                                    \
    } CC_ALIGNED(_alignment_)
#endif

/* Apple's ptrauth builds sign these pointers; a kernel without ptrauth, and
 * the host, use the plain name. */
#ifndef CC_SPTR
#define CC_SPTR(_sn_, _n_) _n_
#endif

/* A parameter an interface asks for and a function does not need. */
#ifndef CC_UNUSED
#define CC_UNUSED __attribute__((unused))
#endif

/* An enum whose constants keep the width of _type_: a name, then the constants.
 * XNU's register_crypto.h declares crypto_digest_alg_t this way. */
#ifndef __enum_decl
#define __enum_decl(_name, _type, ...)                                                             \
    typedef _type _name;                                                                           \
    enum __VA_ARGS__
#endif

/* Zeroes `len` bytes at `dst` in a way the compiler may not elide. */
void cc_clear(size_t len, void *dst);

/*
 * Compares `num` bytes without branching on their values. Returns 0 when the
 * buffers are equal and 1 when they differ: `bsd/netinet6/ah_input.c:323` reads
 * `cc_cmp_safe(siz, sumpos, cksum) != 0` as "the checksum is wrong", while
 * `bsd/net/necps.c:1939` reads `== 0` as "the tag matches".
 */
int cc_cmp_safe(size_t num, const void *s1, const void *s2);

/* Reports an internal inconsistency and stops: crypto never continues on it. */
void cc_abort(const char *msg) __attribute__((noreturn));

/*
 * The helpers XNU's own crypto code calls from this header. Apple's cc.h is
 * replaced by this file, so every name the kernel uses has to exist here; the
 * shapes are the ones the call sites rely on. A zero input to clz/ctz/ffs is
 * defined (the width, or zero for ffs), because a helper that traps is worse
 * than one that answers.
 */
#define cc_byte(x) ((uint8_t)(x))
#define cc_ceiling(a, b) (((a) + (b) - 1) / (b))
#define cc_ctx_sizeof(type, size) ((size) == 0 ? sizeof(type) : (size))

/* cc_sized_by, cc_counted_by and cc_unsafe_forge_bidi_indexable were the
 * pointer-check annotations Apple's `cc_config.h` and `cc_priv.h` supplied, and
 * no header left in the vendored tree or in this directory uses them: they are
 * not restated, because a second definition of an annotation that appears
 * nowhere is dead weight, and a wrong one breaks the headers that do use it. */

#define cc_clz32(x) ((unsigned)((x) == 0u ? 32u : (unsigned)__builtin_clz((unsigned)(x))))
#define cc_clz64(x)                                                                                \
    ((unsigned)((x) == 0u ? 64u : (unsigned)__builtin_clzll((unsigned long long)(x))))
#define cc_ctz32(x) ((unsigned)((x) == 0u ? 32u : (unsigned)__builtin_ctz((unsigned)(x))))
#define cc_ctz64(x)                                                                                \
    ((unsigned)((x) == 0u ? 64u : (unsigned)__builtin_ctzll((unsigned long long)(x))))
#define cc_ffs32(x) ((unsigned)((x) == 0u ? 0u : (unsigned)__builtin_ffs((int)(x))))
#define cc_ffs64(x) ((unsigned)((x) == 0u ? 0u : (unsigned)__builtin_ffsll((long long)(x))))
#define cc_popcount32(x) ((unsigned)__builtin_popcount((unsigned)(x)))
#define cc_popcount64(x) ((unsigned)__builtin_popcountll((unsigned long long)(x)))

#define cc_clz32_fallback(x) cc_clz32(x)
#define cc_clz64_fallback(x) cc_clz64(x)
#define cc_ctz32_fallback(x) cc_ctz32(x)
#define cc_ctz64_fallback(x) cc_ctz64(x)
#define cc_ffs32_fallback(x) cc_ffs32(x)
#define cc_ffs64_fallback(x) cc_ffs64(x)
#define cc_popcount32_fallback(x) cc_popcount32(x)
#define cc_popcount64_fallback(x) cc_popcount64(x)

/* cc_load32_be, cc_load64_be, cc_store32_be, cc_store64_be, cc_load_le and
 * cc_store_le are `cc_priv.h`'s: it declares them as static inline functions
 * whose value comes first. Restating them here as macros with the other
 * argument order made that header's own declarations expand into statements. */

#define cc_mul_overflow(a, b, r) __builtin_mul_overflow((a), (b), (r))

/*
 * The memory helpers the kernel's crypto sources call. They used to come from
 * Apple's `cc_priv.h`, which enumerated the kernel's crypto files and included
 * them one by one at the bottom of this header. That file is pruned (VENDORS),
 * and a source that reaches `cc_memcpy` through `<corecrypto/cc.h>` —
 * `osfmk/prng/prng_random.c:98` — has to find it here.
 *
 * The compiler builtins, not `<string.h>`: the kernel compiles with
 * `-nostdlibinc -isysroot sysroot`, where `string.h` does not exist, and adding
 * the include made every kernel source that includes this header fail to
 * compile. `__builtin_memcpy` needs no header and lowers to the same code the
 * kernel's `memcpy` does.
 */
#ifndef cc_memcpy
#define cc_memcpy(dst, src, len) __builtin_memcpy((dst), (src), (len))
#endif
#ifndef cc_memcpy_nochk
#define cc_memcpy_nochk(dst, src, len) __builtin_memcpy((dst), (src), (len))
#endif
#ifndef cc_memmove
#define cc_memmove(dst, src, len) __builtin_memmove((dst), (src), (len))
#endif
#ifndef cc_memset
#define cc_memset(dst, val, len) __builtin_memset((dst), (val), (len))
#endif
#ifndef cc_memcmp
#define cc_memcmp(s1, s2, len) __builtin_memcmp((s1), (s2), (len))
#endif
#ifndef CC_MEMCPY
#define CC_MEMCPY(D, S, L) cc_memcpy((D), (S), (L))
#endif
#ifndef CC_MEMSET
#define CC_MEMSET(D, V, L) cc_memset((D), (V), (L))
#endif
#ifndef cc_zero
#define cc_zero(size, dst) cc_clear((size), (dst))
#endif

/* The same contract as cc_assert, with a message and an explicit stop. */
#ifndef cc_require
#define cc_require(cond, msg)                                                                      \
    do {                                                                                           \
        if (!(cond))                                                                               \
            cc_abort(msg);                                                                         \
    } while (0)
#endif
#define cc_require_action(cond, msg, action)                                                       \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            action;                                                                                \
            cc_abort(msg);                                                                         \
        }                                                                                          \
    } while (0)
#define cc_require_or_return(cond, ret)                                                            \
    do {                                                                                           \
        if (!(cond))                                                                               \
            return (ret);                                                                          \
    } while (0)

#endif /* _CORECRYPTO_CC_H_ */
