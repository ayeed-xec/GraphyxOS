/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
#ifndef IMAGE4_INTERNAL_H
#define IMAGE4_INTERNAL_H

#include <stddef.h>
#include <stdint.h>

#include <TrustCache/API.h>

#include "../include/trustcache.h"

/* The type of the trust cache holding cdhash, or kTCTypeInvalid. */
TCType_t image4_lookup(const uint8_t cdhash[TC_HASH_SIZE]);

/* Lower-case hex of count bytes into out, which holds 2 * count + 1. */
void image4_hex(char *out, const uint8_t *bytes, size_t count);

/* Registers the code signature policy (Image4Policy.c). */
int image4_policy_register(void);

#endif /* IMAGE4_INTERNAL_H */
