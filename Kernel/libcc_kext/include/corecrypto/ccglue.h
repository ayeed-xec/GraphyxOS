/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The platform surface corecrypto expects from its host: the CPU probes, the
 * cleared allocator, the console. Apple's libcc_kext supplied these inside the
 * kernel; here they live in `src/glue/kernel_glue.c` so the kernel links one
 * library and the host suites can exercise the same code.
 *
 * The allocator and the console are injected, because the portable library has
 * no business knowing about kalloc or kprintf. The kernel sets them once at
 * startup (`cc_glue_set_allocator`, `cc_glue_set_console`); a caller that
 * reaches `cc_malloc_clear` without an allocator aborts instead of returning a
 * NULL that would be dereferenced later.
 */

#ifndef _CORECRYPTO_CCGLUE_H_
#define _CORECRYPTO_CCGLUE_H_

#include <corecrypto/cc.h>

#include <stdbool.h>

/* One hardware random draw. False means the source is absent or failed. */
bool cc_rdrand(uint64_t *rand);

#if !defined(KERNEL) && !defined(__KERNEL__)
/* Fill `out` from the hardware source; aborts when no source answers. */
void cc_rand_generate(void *out, size_t len);
#endif

/* "x86_64", "arm64" or "unknown". */
const char *cc_current_arch(void);

/* True when running under a hypervisor, as far as the CPU reports. */
bool cc_is_vmm_present(void);

/* True when the CPU implements Data Independent Timing, as far as it reports. */
bool cc_dit_supported(void);

/* Zeroed memory of `size` bytes; aborts when no allocator is installed. */
void *cc_malloc_clear(size_t size);

/* `<label>: <hex bytes>` to the installed console, or nothing if none. */
void cc_print(const char *label, size_t count, const uint8_t *s);

/* Installed by the platform: the kernel at startup, a test in its own suite. */
void cc_glue_set_allocator(void *(*alloc)(size_t size));
void cc_glue_set_console(void (*putc_fn)(int c));

#endif /* _CORECRYPTO_CCGLUE_H_ */
