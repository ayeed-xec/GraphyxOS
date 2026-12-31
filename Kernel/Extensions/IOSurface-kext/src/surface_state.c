// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include "surface_state.h"

// Clients read it at any time.
static void store(uint32_t *to, uint32_t value)
{
    __atomic_store_n(to, value, __ATOMIC_RELEASE);
}

static void in_use_tell(struct surface_state *state)
{
    store(&state->page->in_use, state->page->use_count != 0 || state->rights != 0);
}

void surface_state_init(struct surface_state *state, struct surface_page *page)
{
    *state = (struct surface_state){.page = page};
}

enum surface_result surface_lock(struct surface_state *state, struct surface_holder *holder,
                                 bool read_only)
{
    uint32_t *locks = read_only ? &holder->read_locks : &holder->write_locks;

    if (*locks == UINT32_MAX)
        return SURFACE_NO_SPACE;
    (*locks)++;
    if (!read_only)
        store(&state->page->seed, state->page->seed + 1);
    return SURFACE_OK;
}

enum surface_result surface_unlock(struct surface_state *state, struct surface_holder *holder,
                                   bool read_only)
{
    uint32_t *locks = read_only ? &holder->read_locks : &holder->write_locks;

    (void)state;
    if (*locks == 0)
        return SURFACE_NOT_PERMITTED;
    (*locks)--;
    return SURFACE_OK;
}

enum surface_result surface_use(struct surface_state *state, struct surface_holder *holder)
{
    if (state->page->purgeable != SURFACE_NON_VOLATILE)
        return SURFACE_NOT_READY;
    if (state->page->use_count == INT32_MAX) // the public function returns a signed number
        return SURFACE_NO_SPACE;
    holder->uses++;
    store(&state->page->use_count, state->page->use_count + 1);
    in_use_tell(state);
    return SURFACE_OK;
}

enum surface_result surface_unuse(struct surface_state *state, struct surface_holder *holder)
{
    if (holder->uses == 0)
        return SURFACE_NOT_PERMITTED;
    holder->uses--;
    store(&state->page->use_count, state->page->use_count - 1);
    in_use_tell(state);
    return SURFACE_OK;
}

enum surface_result surface_right_made(struct surface_state *state)
{
    if (state->rights == UINT32_MAX)
        return SURFACE_NO_SPACE;
    state->rights++;
    in_use_tell(state);
    return SURFACE_OK;
}

void surface_right_gone(struct surface_state *state)
{
    state->rights--;
    in_use_tell(state);
}

enum surface_result surface_purge(struct surface_state *state, uint32_t asked, uint32_t *before)
{
    if (asked > SURFACE_KEEP_CURRENT)
        return SURFACE_BAD;
    *before = state->page->purgeable;
    if (asked == SURFACE_KEEP_CURRENT)
        return SURFACE_OK;
    if (asked != SURFACE_NON_VOLATILE && state->page->use_count != 0)
        return SURFACE_NOT_READY;
    store(&state->page->purgeable, asked);
    return SURFACE_OK;
}

void surface_emptied(struct surface_state *state)
{
    if (state->page->purgeable == SURFACE_VOLATILE)
        store(&state->page->purgeable, SURFACE_EMPTY);
}

void surface_holder_gone(struct surface_state *state, struct surface_holder *holder)
{
    store(&state->page->use_count, state->page->use_count - holder->uses);
    in_use_tell(state);
    *holder = (struct surface_holder){0};
}
