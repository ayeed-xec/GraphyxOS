/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * SHA-1 on the SHA extensions lives in `src/digest/sha1_shani.c`, next to
 * `sha2_shani.c`, because the digest suites link every file in `src/digest/`
 * and nothing else — a unit here would leave `ccsha1_compress_shani` undefined in them.
 * This translation unit is kept empty so the per-arch unit lists stay stable.
 */

typedef int cc_sha1_shani_moved;
