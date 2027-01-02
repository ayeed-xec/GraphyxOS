// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors
#ifndef LOADER_POLICY_H
#define LOADER_POLICY_H

#include <stdint.h>

/*
 * The policy word of a boot manifest and the rules that bind it to the key
 * and to the command line (Docs/design/BOOT-TRUST.md, section 5). This file
 * and policy.c are compiled into the loader and into Boot/mkmanifest, so the
 * tool refuses to sign exactly what the loader refuses to boot.
 */
#define POLICY_DEVELOPER 0x01ull          // developer mode; every other bit needs it
#define POLICY_OPERATOR_ARGUMENTS 0x02ull // load options or \boot.cfg are added
#define POLICY_KERNEL_DEBUG 0x04ull       // debugger arguments pass
#define POLICY_FIXED_ADDRESS 0x08ull      // no KASLR slide
#define POLICY_UNSEALED_ROOT 0x10ull      // CSR_ALLOW_UNAUTHENTICATED_ROOT
#define POLICY_INTEGRITY_MASK 0x20ull     // bits 32-63 are the CSR mask
#define POLICY_KNOWN_BITS 0x3full

#define POLICY_KEY_PRODUCTION 1u
#define POLICY_KEY_BUILD 2u

enum policy_verdict {
    POLICY_OK = 0,
    POLICY_BAD_WORD = 1, // the policy word itself, or the key that signed it
    POLICY_BAD_LINE = 2  // a word of the command line the policy does not allow
};

// Judges a policy word signed by key_id together with the signed command
// line: length bytes of printable ASCII, no terminator needed.
enum policy_verdict policy_check(uint32_t key_id, uint64_t policy, const char *line,
                                 uint32_t length);

// Whether one word of a command line may reach a kernel without developer
// mode. The list is in policy.c and nowhere else.
int policy_word_allowed(const char *word, uint32_t length);

#endif
