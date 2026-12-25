/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The out-of-line forms of the primitives <corecrypto/ccmem.h> lowers to.
 *
 * That header maps memcpy, memmove, memset, memcmp and strlen onto clang's
 * builtins, and a size the compiler cannot see at compile time is lowered to a
 * call to the function of that name. Inside the kernel libkern answers the call;
 * a dylib linked against libSystem would take it from libc. The user-space
 * corecrypto dylib (Libraries/libcorecrypto) has neither behind it and asks for
 * this file with -DCCGLUE_FREESTANDING, exactly as the kernel asks libkern for
 * the same names.
 *
 * bzero is the sixth: on an arm64 Darwin target clang lowers a zero fill of
 * unknown length to bzero rather than memset, so the dylib link failed on it
 * while x86_64 linked. It is the one name here that no header maps to.
 *
 * The wide copies are `__builtin_memcpy` of a constant size, which clang turns
 * into a load and a store rather than a call to the function being written.
 * -fno-builtin keeps the tail loop from being recognised as a copy idiom and
 * folded back into such a call, and no function here is written as a builtin of
 * itself: bzero walks its own loop rather than calling __builtin_memset, which
 * on arm64 is what lowers to bzero.
 *
 * Nothing here applies to the kernel archive, where libkern's versions are the
 * ones the kernel links: defining them there would duplicate a symbol.
 */

#include <corecrypto/cc.h>

#if defined(CCGLUE_FREESTANDING)

void *memcpy(void *dst, const void *src, size_t n)
{
    unsigned char *d = (unsigned char *)dst;
    const unsigned char *s = (const unsigned char *)src;

    while (n >= sizeof(uint64_t)) {
        __builtin_memcpy(d, s, sizeof(uint64_t));
        d += sizeof(uint64_t);
        s += sizeof(uint64_t);
        n -= sizeof(uint64_t);
    }
    while (n != 0) {
        *d++ = *s++;
        n--;
    }
    return dst;
}

void *memmove(void *dst, const void *src, size_t n)
{
    unsigned char *d = (unsigned char *)dst;
    const unsigned char *s = (const unsigned char *)src;

    /* Backwards only where a forward copy would overwrite a byte still to be
     * read; the two pointers are compared as addresses, which is defined for
     * pointers into the same object and is the case this function is for. */
    if (d <= s) {
        while (n >= sizeof(uint64_t)) {
            __builtin_memcpy(d, s, sizeof(uint64_t));
            d += sizeof(uint64_t);
            s += sizeof(uint64_t);
            n -= sizeof(uint64_t);
        }
        while (n != 0) {
            *d++ = *s++;
            n--;
        }
    }
    else {
        while (n >= sizeof(uint64_t)) {
            n -= sizeof(uint64_t);
            __builtin_memcpy(d + n, s + n, sizeof(uint64_t));
        }
        while (n != 0) {
            n--;
            d[n] = s[n];
        }
    }
    return dst;
}

void *memset(void *dst, int c, size_t n)
{
    unsigned char *d = (unsigned char *)dst;
    uint64_t w = 0x0101010101010101ULL * (uint64_t)(unsigned char)c;

    while (n >= sizeof(uint64_t)) {
        __builtin_memcpy(d, &w, sizeof(uint64_t));
        d += sizeof(uint64_t);
        n -= sizeof(uint64_t);
    }
    while (n != 0) {
        *d++ = (unsigned char)c;
        n--;
    }
    return dst;
}

int memcmp(const void *a, const void *b, size_t n)
{
    const unsigned char *x = (const unsigned char *)a;
    const unsigned char *y = (const unsigned char *)b;

    while (n != 0) {
        if (*x != *y) {
            return (int)*x - (int)*y;
        }
        x++;
        y++;
        n--;
    }
    return 0;
}

size_t strlen(const char *s)
{
    const char *p = s;

    while (*p != '\0') {
        p++;
    }
    return (size_t)(p - s);
}

/* Zero fill of unknown length: clang lowers exactly that to bzero on an arm64
 * Darwin target and to __bzero on x86_64, so this body must not be written as a
 * builtin memset. Both names are defined because the compiler picks one. */
void __bzero(void *dst, size_t n)
{
    unsigned char *d = (unsigned char *)dst;

    while (n >= sizeof(uint64_t)) {
        __builtin_memcpy(d, &(uint64_t){0}, sizeof(uint64_t));
        d += sizeof(uint64_t);
        n -= sizeof(uint64_t);
    }
    while (n != 0) {
        *d++ = 0;
        n--;
    }
}

void bzero(void *dst, size_t n)
{
    __bzero(dst, n);
}

#endif /* CCGLUE_FREESTANDING */
