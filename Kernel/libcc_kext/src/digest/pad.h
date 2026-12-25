/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The padding shared by the digests in this directory, and only by them: it
 * is what each digest's `final` runs before it writes its chaining value out.
 * A caller never sees this header; the contract (`ccdigest.h`) has no padding
 * hook, `di->final` is where the padding is.
 */

#ifndef LIBCC_KEXT_DIGEST_PAD_H
#define LIBCC_KEXT_DIGEST_PAD_H

#include <corecrypto/ccdigest.h>

/* The pad block is 0x80 then zeroes; no digest here blocks on more than 144
 * bytes (SHA3-224's rate, the widest), and a header that already says so keeps
 * its number. */
#ifndef CCK_MAX_BLOCK
#define CCK_MAX_BLOCK 144
#endif

/*
 * Appends 0x80, zeroes, and the message bit length to `ctx`: an 8-byte field
 * for SHA-1/256 and MD5, 16 for SHA-512/384 (`len_bytes`), written big-endian
 * unless `le` is set (RFC 1321 §3.2 keeps MD5 little-endian). The length comes
 * from the 64-bit bit count the stream kept, so one count serves every digest.
 */
void cck_digest_pad(const struct ccdigest_info *di, ccdigest_ctx_t ctx, size_t len_bytes, int le);

#endif /* LIBCC_KEXT_DIGEST_PAD_H */
