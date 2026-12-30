/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* What corecrypto_aes.c takes from <kern/debug.h>; check.c defines it. */

#ifndef TEST_KERN_DEBUG_H
#define TEST_KERN_DEBUG_H

void panic(const char *format, ...) __attribute__((noreturn, format(printf, 1, 2)));

#endif /* TEST_KERN_DEBUG_H */
