/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* What cck_der and ccder share. */

#ifndef LIBCC_KEXT_DER_PRIV_H
#define LIBCC_KEXT_DER_PRIV_H

#include <corecrypto/cck_der.h>

/* cck_der_decode_len() for lengths of up to `most` bytes, at most sizeof(size_t). */
int cck_der_decode_len_max(size_t *len, const uint8_t **der, const uint8_t *der_end, unsigned most);

#endif /* LIBCC_KEXT_DER_PRIV_H */
