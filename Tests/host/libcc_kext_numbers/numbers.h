/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef TESTS_LIBCC_KEXT_NUMBERS_H
#define TESTS_LIBCC_KEXT_NUMBERS_H

#include <corecrypto/ccrng.h>

#define NUMBER_BYTES 16384

/* One case of a name that starts with z: whether it came out right. */
int integer_case(const char *name, char text[][NUMBER_BYTES]);
unsigned integer_refusals(struct ccrng_state *rng);

#endif /* TESTS_LIBCC_KEXT_NUMBERS_H */
