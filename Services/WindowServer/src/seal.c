// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include "seal.h"

#include <CommonCrypto/CommonHMAC.h>

_Static_assert(SEAL_SIZE == CC_SHA256_DIGEST_LENGTH, "all of it is used");

void seal(const uint8_t key[EPOCH_KEY_SIZE], const void *bytes, size_t length,
          uint8_t out[SEAL_SIZE])
{
    CCHmac(kCCHmacAlgSHA256, key, EPOCH_KEY_SIZE, bytes, length, out);
}
