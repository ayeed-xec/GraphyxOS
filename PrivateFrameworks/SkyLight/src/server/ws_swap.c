// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include "ws_swap.h"

#include <assert.h>

static bool find(const struct ws_swap *swap, enum ws_swap_state state, uint32_t *buffer)
{
    for (uint32_t i = 0; i < swap->count; i++) {
        if (swap->buffers[i].state == state) {
            *buffer = i;
            return true;
        }
    }
    return false;
}

void ws_swap_init(struct ws_swap *swap, uint32_t count, uint32_t seen)
{
    assert(count >= 1 && count <= WS_SWAP_BUFFERS_MAX && seen <= count);
    *swap = (struct ws_swap){.count = count};
    if (seen < count && count > 1)
        swap->buffers[seen].state = WS_SWAP_SEEN;
}

bool ws_swap_begin(struct ws_swap *swap, uint32_t *buffer, uint32_t *age)
{
    uint32_t best = swap->count;
    if (find(swap, WS_SWAP_DRAWN, &best))
        return false;
    for (uint32_t i = 0; i < swap->count; i++) {
        if (swap->buffers[i].state == WS_SWAP_FREE &&
            (best == swap->count || swap->buffers[i].frame > swap->buffers[best].frame))
            best = i;
    }
    if (best == swap->count)
        return false;
    swap->buffers[best].state = WS_SWAP_DRAWN;
    const uint64_t frame = swap->buffers[best].frame;
    const uint64_t back = frame == 0 ? 0 : swap->frames - frame + 1;
    *buffer = best;
    *age = back > UINT32_MAX ? 0 : (uint32_t)back;
    return true;
}

bool ws_swap_end(struct ws_swap *swap, uint64_t vsync_ns)
{
    uint32_t buffer;
    if (!find(swap, WS_SWAP_DRAWN, &buffer))
        return false;
    if (vsync_ns == 0) {
        swap->buffers[buffer].state = WS_SWAP_FREE;
        swap->buffers[buffer].frame = 0;
        return true;
    }
    swap->buffers[buffer].state = WS_SWAP_READY;
    swap->buffers[buffer].frame = ++swap->frames;
    swap->buffers[buffer].vsync_ns = vsync_ns;
    return true;
}

bool ws_swap_next(const struct ws_swap *swap, uint32_t *buffer)
{
    uint32_t best = swap->count;
    if (find(swap, WS_SWAP_SENT, &best))
        return false;
    for (uint32_t i = 0; i < swap->count; i++) {
        if (swap->buffers[i].state == WS_SWAP_READY &&
            (best == swap->count || swap->buffers[i].frame < swap->buffers[best].frame))
            best = i;
    }
    *buffer = best;
    return best != swap->count;
}

void ws_swap_sent(struct ws_swap *swap, uint32_t buffer)
{
    assert(buffer < swap->count && swap->buffers[buffer].state == WS_SWAP_READY);
    swap->buffers[buffer].state = WS_SWAP_SENT;
}

bool ws_swap_answer(struct ws_swap *swap, bool shown)
{
    uint32_t buffer, seen;
    if (!find(swap, WS_SWAP_SENT, &buffer))
        return false;
    if (!shown) {
        swap->buffers[buffer].state = WS_SWAP_READY;
        return true;
    }
    if (find(swap, WS_SWAP_SEEN, &seen))
        swap->buffers[seen].state = WS_SWAP_FREE;
    swap->buffers[buffer].state = swap->count == 1 ? WS_SWAP_FREE : WS_SWAP_SEEN;
    swap->done = swap->buffers[buffer].vsync_ns;
    return true;
}

bool ws_swap_waits(const struct ws_swap *swap)
{
    uint32_t buffer;
    return swap->done > swap->told || find(swap, WS_SWAP_READY, &buffer) ||
           find(swap, WS_SWAP_SENT, &buffer);
}

uint64_t ws_swap_refresh(struct ws_swap *swap, uint64_t vsync_ns, uint64_t refresh_ns)
{
    if (swap->done <= swap->told ||
        (swap->done > vsync_ns && swap->done - vsync_ns > refresh_ns / 2))
        return 0;
    swap->told = swap->done;
    return swap->done;
}
