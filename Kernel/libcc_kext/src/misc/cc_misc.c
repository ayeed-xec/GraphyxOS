/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* The constant-time helpers the kernel calls through <corecrypto/cc.h>. */

#include <corecrypto/cc.h>
#include <corecrypto/ccglue.h>

#if defined(__STDC_HOSTED__) && __STDC_HOSTED__
/* Declared here rather than through <stdlib.h>, which a kernel target lacks. */
extern void abort(void) __attribute__((noreturn));
#endif

/*
 * cc_abort's message sink. Weak on purpose: a platform may define it.
 *
 * The freestanding build gets its definition from src/glue/kernel_glue.c. A
 * hosted build has none, and Mach-O, unlike ELF, refuses to link a weak
 * undefined symbol without -U, so hosted builds carry a weak no-op instead of
 * leaving it undefined: messages are dropped, as before, unless a platform
 * supplies a strong sink.
 */
#if defined(__STDC_HOSTED__) && __STDC_HOSTED__
__attribute__((weak)) void cc_platform_log(const char *msg)
{
    (void)msg;
}
#else
__attribute__((weak)) void cc_platform_log(const char *msg);
#endif

void cc_clear(size_t len, void *dst)
{
    cc_memset(dst, 0, len);
    __asm__ __volatile__("" : : "r"(dst) : "memory");
}

int cc_cmp_safe(size_t num, const void *s1, const void *s2)
{
    const volatile unsigned char *a = (const volatile unsigned char *)s1;
    const volatile unsigned char *b = (const volatile unsigned char *)s2;
    unsigned char diff = 0;

    for (size_t i = 0; i < num; i++) {
        diff |= (unsigned char)(a[i] ^ b[i]);
    }
    /* 1 when any byte differed, never a branch on the difference itself. */
    return (diff | (unsigned char)(0u - (unsigned int)diff)) >> 7 & 1u;
}

void cc_abort(const char *msg)
{
    /*
     * The message goes to a platform that defines this weak hook -- the kernel's
     * panic path can. A build without one drops it: a kernel library has no
     * stdio, and requiring a console to link would break every small suite.
     */
#if defined(__STDC_HOSTED__) && __STDC_HOSTED__
    /* Hosted builds always carry a definition (the weak no-op above). */
    cc_platform_log(msg != NULL ? msg : "internal error");
#else
    if (cc_platform_log != NULL) {
        cc_platform_log(msg != NULL ? msg : "internal error");
    }
#endif
#if defined(__STDC_HOSTED__) && __STDC_HOSTED__
    abort();
#else
    __builtin_trap();
#endif
}
