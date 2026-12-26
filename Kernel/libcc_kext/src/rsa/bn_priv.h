/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef LIBCC_KEXT_RSA_BN_PRIV_H
#define LIBCC_KEXT_RSA_BN_PRIV_H

#include <stddef.h>
#include <stdint.h>

int ccbn_mod_exp_ref(uint32_t *dst, const uint32_t *base, const uint32_t *exp,
                     const uint32_t *modulus, size_t len_words);
int ccbn_mod_exp_public(uint32_t *dst, const uint32_t *base, const uint32_t *exp,
                        const uint32_t *modulus, size_t len_words);
int ccbn_mod_exp_secret(uint32_t *dst, const uint32_t *base, const uint32_t *exp,
                        const uint32_t *modulus, size_t len_words);

#endif /* LIBCC_KEXT_RSA_BN_PRIV_H */