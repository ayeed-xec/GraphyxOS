/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef LIBCC_KEXT_SRC_DIGEST_KECCAK_PRIV_H
#define LIBCC_KEXT_SRC_DIGEST_KECCAK_PRIV_H

#include <stddef.h>
#include <stdint.h>

void cckeccak_xor_in(uint64_t state[25], const unsigned char *data, size_t len);
void cckeccak_permute(uint64_t state[25]);
void cckeccak_absorb_blocks(uint64_t state[25], size_t rate, const unsigned char *data,
                            size_t nblocks);

#endif /* LIBCC_KEXT_SRC_DIGEST_KECCAK_PRIV_H */
