// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors
#include "epoch.h"

enum epoch_verdict epoch_decide(uint32_t key_id, uint64_t epoch, uint64_t loader_floor,
                                enum epoch_store state, uint64_t stored, uint64_t *floor)
{
    int production = key_id == EPOCH_PRODUCTION_KEY;

    if (state != EPOCH_STORE_ABSENT && state != EPOCH_STORE_VALUE) {
        if (production)
            return EPOCH_NO_STORE;
        state = EPOCH_STORE_ABSENT;
    }
    uint64_t least = loader_floor;
    if (state == EPOCH_STORE_VALUE && stored > least)
        least = stored;
    *floor = least;
    if (epoch < least)
        return EPOCH_OLD;
    if (production && (state == EPOCH_STORE_ABSENT || epoch > stored))
        return EPOCH_ACCEPT_AND_STORE;
    return EPOCH_ACCEPT;
}
