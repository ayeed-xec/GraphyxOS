/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "exits.h"

void exits_add(struct exits *exits, const struct exit_record *record)
{
    exits->last[exits->count++ % EXITS_KEPT] = *record;
}

const struct exit_record *exits_get(const struct exits *exits, size_t back)
{
    if (back >= exits->count || back >= EXITS_KEPT) {
        return NULL;
    }
    return &exits->last[(exits->count - 1 - back) % EXITS_KEPT];
}

bool exits_is_crash(const struct exit_record *record)
{
    (void)record;
    return false;
}

void exits_describe(const struct exit_record *record, char *text, size_t cap)
{
    (void)record;
    if (cap > 0) {
        text[0] = '\0';
    }
}
