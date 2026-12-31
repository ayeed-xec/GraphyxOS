/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The hash of names that users choose: labels, Mach service names, keys of property
 * lists. It depends on a key that is random for each run of launchd, which is each boot,
 * so nobody can prepare names that land in one chain of a table. The numbers of a run mean
 * nothing in another one, and none may leave launchd.
 */

#ifndef LAUNCHD_HASH_H
#define LAUNCHD_HASH_H

#include <stdint.h>

/* Equal strings in different scopes have different hashes. */
uint64_t hash_string(uint64_t scope, const char *string);

/* The same with a given key: SipHash-2-4 of the scope's 8 bytes, lowest first, and the string. */
uint64_t hash_with_key(const uint64_t key[2], uint64_t scope, const char *string);

#endif
