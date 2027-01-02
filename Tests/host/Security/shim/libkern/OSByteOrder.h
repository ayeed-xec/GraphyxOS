/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
#pragma once

#include <endian.h>
#define OSSwapInt16(x) __builtin_bswap16(x)
#define OSSwapInt32(x) __builtin_bswap32(x)
#define OSSwapInt64(x) __builtin_bswap64(x)
#define OSSwapHostToBigInt16 htobe16
#define OSSwapHostToBigInt32 htobe32
#define OSSwapHostToBigInt64 htobe64
#define OSSwapBigToHostInt16 be16toh
#define OSSwapBigToHostInt32 be32toh
#define OSSwapBigToHostInt64 be64toh
#define OSSwapHostToLittleInt64 htole64
#define ntohll be64toh
#define htonll htobe64
