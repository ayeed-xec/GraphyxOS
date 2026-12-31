/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef LIBCC_KEXT_BENCH_H
#define LIBCC_KEXT_BENCH_H

#include <stdbool.h>
#include <stddef.h>

typedef void (*bench_body)(void);

/* `bytes` handled by one call of `body`, or 0 for an operation on a key, which
   is counted in operations a second. */
struct bench_row {
    const char *name;
    bench_body body;
    bench_body ref;
    size_t bytes;
};

#if defined(BENCH_OPENSSL)
#define BENCH_REF(_f_) (_f_)
#else
#define BENCH_REF(_f_) NULL
#endif

/* publickey.c: makes the keys and tries every operation once, our signatures
   with OpenSSL and the other way round. The second one says whether every call
   up to now did its work. */
const struct bench_row *public_key_rows(size_t *count);
bool public_key_rows_worked(void);

#endif /* LIBCC_KEXT_BENCH_H */
