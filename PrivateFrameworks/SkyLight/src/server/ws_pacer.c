// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include "ws_pacer.h"

static uint64_t add_sat(uint64_t a, uint64_t b)
{
    if (a > UINT64_MAX - b)
        return UINT64_MAX;
    return a + b;
}

static uint64_t grid_after(uint64_t base, uint64_t refresh, uint64_t steps)
{
    if (steps > (UINT64_MAX - base) / refresh)
        return UINT64_MAX;
    return base + steps * refresh;
}

enum ws_status ws_pacer_init(struct ws_pacer *pacer, uint64_t refresh_ns, uint64_t budget_ns,
                             uint64_t first_vsync_ns)
{
    if (refresh_ns == 0 || budget_ns == 0 || budget_ns >= refresh_ns)
        return WS_ERR_INVALID;
    pacer->refresh_ns = refresh_ns;
    pacer->budget_ns = budget_ns;
    pacer->last_vsync_ns = first_vsync_ns;
    pacer->composed_vsync = 0;
    pacer->target_vsync = 0;
    return WS_OK;
}

uint64_t ws_pacer_next_vsync(const struct ws_pacer *pacer, uint64_t now)
{
    uint64_t delta;
    uint64_t quotient;
    uint64_t steps;

    if (now < pacer->last_vsync_ns)
        return pacer->last_vsync_ns;
    delta = now - pacer->last_vsync_ns;
    quotient = delta / pacer->refresh_ns;
    if (quotient == UINT64_MAX)
        return UINT64_MAX;
    steps = quotient + 1;
    return grid_after(pacer->last_vsync_ns, pacer->refresh_ns, steps);
}

void ws_pacer_vsync(struct ws_pacer *pacer, uint64_t vsync_ns, uint64_t now)
{
    uint64_t target;
    uint64_t diff;
    uint64_t steps;
    uint64_t rem;

    if (vsync_ns <= pacer->last_vsync_ns || vsync_ns > now)
        return;
    pacer->last_vsync_ns = vsync_ns;
    target = pacer->target_vsync;
    if (target == 0)
        return;
    if (target <= vsync_ns) {
        steps = 1;
    } else {
        diff = target - vsync_ns;
        steps = diff / pacer->refresh_ns;
        rem = diff % pacer->refresh_ns;
        // Halfway is a tie; the earlier refresh is the safer reading.
        if (rem > pacer->refresh_ns - rem)
            steps++;
        if (steps == 0)
            steps = 1;
    }
    pacer->target_vsync = grid_after(vsync_ns, pacer->refresh_ns, steps);
}

uint64_t ws_pacer_damage(struct ws_pacer *pacer, uint64_t now)
{
    uint64_t v;
    uint64_t half;

    if (pacer->target_vsync != 0)
        return pacer->target_vsync;
    v = ws_pacer_next_vsync(pacer, now);
    if (v != UINT64_MAX && v - now < pacer->budget_ns)
        v = add_sat(v, pacer->refresh_ns);
    if (pacer->composed_vsync != 0 &&
        (v <= pacer->composed_vsync ||
         v - pacer->composed_vsync <= pacer->refresh_ns / 2u)) {
        half = pacer->refresh_ns / 2u;
        if (pacer->composed_vsync > UINT64_MAX - half)
            v = UINT64_MAX;
        else
            v = ws_pacer_next_vsync(pacer, pacer->composed_vsync + half);
    }
    pacer->target_vsync = v;
    return v;
}

uint64_t ws_pacer_wake_time(const struct ws_pacer *pacer)
{
    if (pacer->target_vsync == 0)
        return 0;
    if (pacer->target_vsync <= pacer->budget_ns)
        return 1;
    return pacer->target_vsync - pacer->budget_ns;
}

uint64_t ws_pacer_begin(struct ws_pacer *pacer, uint64_t now)
{
    uint64_t target = pacer->target_vsync;
    uint64_t result;

    if (target == 0)
        return 0;
    if (now < target && target - now > pacer->budget_ns)
        return 0;
    if (now < target)
        result = target;
    else
        result = ws_pacer_next_vsync(pacer, now);
    pacer->target_vsync = 0;
    pacer->composed_vsync = result;
    return result;
}

uint32_t ws_pacer_divisor(uint32_t hz, uint32_t asked)
{
    if (asked == 0 || hz < asked)
        return 1;
    return hz / asked;
}
