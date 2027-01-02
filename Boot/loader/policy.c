// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors
#include "policy.h"

/*
 * What a kernel may be told without developer mode. An entry that ends in '='
 * takes a decimal number; any other entry is the whole word.
 */
static const char *const allowed_words[] = {"-v", "-noprogress", "rd=md0", "cpus=", "maxmem="};

static int word_matches(const char *word, uint32_t length, const char *entry)
{
    uint32_t i = 0;
    for (; entry[i] != 0; i++) {
        if (i >= length || word[i] != entry[i])
            return 0;
    }
    if (entry[i - 1] != '=')
        return i == length;
    // A number: one to ten decimal digits.
    if (length == i || length - i > 10)
        return 0;
    for (; i < length; i++) {
        if (word[i] < '0' || word[i] > '9')
            return 0;
    }
    return 1;
}

int policy_word_allowed(const char *word, uint32_t length)
{
    if (length == 0)
        return 0;
    for (uint32_t i = 0; i < sizeof(allowed_words) / sizeof(allowed_words[0]); i++) {
        if (word_matches(word, length, allowed_words[i]))
            return 1;
    }
    return 0;
}

// Whether the word sets the kernel's debugger flags.
static int is_debug_word(const char *word, uint32_t length)
{
    static const char key[] = "debug=";
    if (length < sizeof(key) - 1)
        return 0;
    for (uint32_t i = 0; i < sizeof(key) - 1; i++) {
        if (word[i] != key[i])
            return 0;
    }
    return 1;
}

enum policy_verdict policy_check(uint32_t key_id, uint64_t policy, const char *line,
                                 uint32_t length)
{
    uint64_t flags = policy & 0xffffffffull;
    if ((flags & ~POLICY_KNOWN_BITS) != 0)
        return POLICY_BAD_WORD;
    if ((policy >> 32) != 0 && (flags & POLICY_INTEGRITY_MASK) == 0)
        return POLICY_BAD_WORD;
    if (flags != 0 && (flags & POLICY_DEVELOPER) == 0)
        return POLICY_BAD_WORD;
    // The production key never signs a relaxed state; an unknown key signs
    // nothing.
    if (key_id == POLICY_KEY_PRODUCTION ? policy != 0 : key_id != POLICY_KEY_BUILD)
        return POLICY_BAD_WORD;

    uint32_t at = 0;
    while (at < length) {
        if (line[at] == ' ') {
            at++;
            continue;
        }
        uint32_t end = at;
        while (end < length && line[end] != ' ')
            end++;
        if ((flags & POLICY_DEVELOPER) == 0) {
            if (!policy_word_allowed(line + at, end - at))
                return POLICY_BAD_LINE;
        }
        else if ((flags & POLICY_KERNEL_DEBUG) == 0 && is_debug_word(line + at, end - at)) {
            return POLICY_BAD_LINE;
        }
        at = end;
    }
    return POLICY_OK;
}
