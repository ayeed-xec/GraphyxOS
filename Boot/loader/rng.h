// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors
#ifndef LOADER_RNG_H
#define LOADER_RNG_H

#include "efi.h"

// XNU seeds its early random generator from 64 bytes of /chosen/random-seed
// and panics without them (pexpert/gen/pe_gen.c, PE_get_random_seed).
#define RANDOM_SEED_LENGTH 64u

// Which generators contributed to a seed.
#define RNG_SOURCE_PROTOCOL 0x1u // the firmware's EFI_RNG_PROTOCOL
#define RNG_SOURCE_CPU_SEED 0x2u // RDSEED (x86_64) or RNDRRS (arm64)
#define RNG_SOURCE_CPU_RAND 0x4u // RDRAND (x86_64) or RNDR (arm64)

/*
 * Fills seed[RANDOM_SEED_LENGTH] and returns the mask of sources used, or 0
 * when the machine offers no random number generator; the seed is then left
 * zeroed and must not be handed to a kernel. Every source that answers is
 * XORed in, so the seed is at least as unpredictable as the best of them. A
 * source that fails part way contributes nothing.
 */
uint32_t random_seed(struct efi_boot_services *bs, uint8_t *seed);

#endif
