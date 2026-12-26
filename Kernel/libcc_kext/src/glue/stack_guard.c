/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The stack protector's two symbols, for the static archive dyld links.
 *
 * clang enables -fstack-protector by default for a Darwin target, so every
 * object it compiles for one references __stack_chk_guard and __stack_chk_fail.
 * libSystem defines them for the corecrypto dylib and libkern for the kernel;
 * dyld runs before either, so its archive
 * (Manifests/libcorecrypto_static, -DCCGLUE_FREESTANDING) has its own.
 *
 * The guard is filled from the component's own random source in an initialiser,
 * which the loader runs before any other function in the image. Until it runs
 * the guard reads zero, which is harmless: a protected function compares the
 * value it saved against the same location, so the two always agree.
 *
 * A failure stops the process. There is no libc to call abort() through, and a
 * trap is what an unwound stack the compiler cannot see must not return from.
 */

#include <corecrypto/cc.h>
#include <corecrypto/ccglue.h>

#if defined(CCGLUE_FREESTANDING)

uintptr_t __stack_chk_guard;

void __stack_chk_fail(void)
{
    __builtin_trap();
}

__attribute__((constructor)) static void cc_stack_guard_init(void)
{
    uintptr_t guard = 0;

    cc_rand_generate(&guard, sizeof guard);
    /* A zero guard would compare equal to the initial value and catch nothing,
     * so a source that answered zero is given a constant instead. */
    __stack_chk_guard = guard != 0 ? guard : (uintptr_t)0x9E3779B97F4A7C15ULL;
}

#endif /* CCGLUE_FREESTANDING */
