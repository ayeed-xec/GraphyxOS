/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "ids.h"

bool ids_start(struct ids *ids, uint64_t saved, uint64_t seconds)
{
    /* A clock that is not set, or far off, must not use up the numbers. */
    const uint64_t clock = seconds < IDS_LIMIT / IDS_BLOCK ? seconds * IDS_BLOCK : 0;
    const bool possible = saved < IDS_LIMIT;

    *ids = (struct ids){.next = clock, .unsaved = !possible};
    if (possible && saved > clock) {
        ids->next = saved;
    }
    /* 0 is no number of an event. */
    if (ids->next == 0) {
        ids->next = 1;
    }
    ids->reserved = ids->next;
    return possible;
}

uint64_t ids_take(struct ids *ids)
{
    if (ids->next >= ids->reserved) {
        ids->unsaved = true;
    }
    return ids->next++;
}

uint64_t ids_wanted(const struct ids *ids)
{
    if (ids->reserved > ids->next && ids->reserved - ids->next > IDS_BLOCK / 2) {
        return 0;
    }
    return ids->next + IDS_BLOCK;
}

void ids_reserved(struct ids *ids, uint64_t end)
{
    if (end > ids->reserved) {
        ids->reserved = end;
    }
}
