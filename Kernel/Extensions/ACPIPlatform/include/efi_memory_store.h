/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Variable services over a piece of memory.
 *
 * When the firmware's runtime services cannot be used (the loader withholds
 * them from the kernel when the firmware does not say which of its runtime
 * pages are written), EFINVRAM still has to be the machine's NVRAM object:
 * programs read and set variables, the rules for who may do so hold, and the
 * kernel must not wait for a store that will never come. This is the store
 * for that case. It answers the same four calls the firmware would, so
 * everything above it is the same code, and it keeps nothing: what is set is
 * gone when the machine restarts, which the driver says in the log and in a
 * property.
 *
 * Plain C, no kernel headers. Not safe for two callers at once; EFINVRAM
 * calls it under its lock.
 */

#ifndef EFI_MEMORY_STORE_H
#define EFI_MEMORY_STORE_H

#include "efi_variables.h"

#ifdef __cplusplus
extern "C" {
#endif

struct efi_memory_store {
    uint8_t *bytes;    /* records, one behind the other */
    uint64_t capacity; /* of bytes */
    uint64_t used;
};

/* The room a fresh store is given. */
#define EFI_MEMORY_STORE_SIZE 65536u

/* An empty store in `bytes`. */
void efi_memory_store_init(struct efi_memory_store *store, uint8_t *bytes, uint64_t capacity);
/* The four services over it. The store must outlive them. */
void efi_memory_store_services(struct efi_memory_store *store,
                               struct efi_variable_services *services);

#ifdef __cplusplus
}
#endif

#endif /* EFI_MEMORY_STORE_H */
