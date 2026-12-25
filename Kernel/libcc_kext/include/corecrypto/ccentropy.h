/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * A small entropy-source wrapper for the DRBGs: draw bytes from the
 * platform's getrandom(2) when it exists, falling back to /dev/urandom.
 *
 * ccentropy_init() probes the sources, ccentropy_get() fills a buffer, and
 * ccentropy_selftest() checks that two independent draws differ. Every call
 * returns 0 on success and -1 on failure.
 */

#ifndef _CORECRYPTO_CCENTROPY_H_
#define _CORECRYPTO_CCENTROPY_H_

#include <stddef.h>

int ccentropy_init(void);
int ccentropy_get(void *buf, size_t len);
int ccentropy_selftest(void);

#endif /* _CORECRYPTO_CCENTROPY_H_ */
