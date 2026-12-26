/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef CC_USER_RNG_H
#define CC_USER_RNG_H

#include <corecrypto/ccrand.h>

/* The process's generator (user_rng.c). Never NULL; seeds itself. */
struct ccrng_state *user_rng(void);

#endif
