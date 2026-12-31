// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Who uses a surface, and what follows from it (Docs/design/IOSURFACE.md). No calls and no lock:
// the surface's own is held around each of these. The same file in the kernel and in the test on a
// host.

#ifndef SURFACE_STATE_H
#define SURFACE_STATE_H

#include <stdbool.h>
#include <stdint.h>

// The start of the page that clients map for reading. Written with single stores.
struct surface_page {
    uint32_t seed;
    uint32_t use_count; // of all processes
    uint32_t in_use;    // 0 or 1: a use count, or a right that is somewhere
    uint32_t purgeable; // enum surface_purgeable
};

enum surface_purgeable { // the values of the public header
    SURFACE_NON_VOLATILE = 0,
    SURFACE_VOLATILE = 1,
    SURFACE_EMPTY = 2,
    SURFACE_KEEP_CURRENT = 3,
};

enum surface_result {
    SURFACE_OK = 0,
    SURFACE_NOT_PERMITTED, // it does not hold what it lets go
    SURFACE_NOT_READY,     // volatile or empty memory in use, or used memory made so
    SURFACE_NO_SPACE,      // a count is full
    SURFACE_BAD,           // no such value
};

struct surface_state {
    struct surface_page *page;
    uint32_t rights; // objects of the kernel that send rights name
};

// What one client has done, and so what is undone when it ends.
struct surface_holder {
    uint32_t uses;
    uint32_t read_locks;
    uint32_t write_locks;
};

void surface_state_init(struct surface_state *state, struct surface_page *page); // the page is zero

// A lock keeps nobody out. Each one for writing raises the seed, also within another.
enum surface_result surface_lock(struct surface_state *state, struct surface_holder *holder,
                                 bool read_only);
enum surface_result surface_unlock(struct surface_state *state, struct surface_holder *holder,
                                   bool read_only);

enum surface_result surface_use(struct surface_state *state, struct surface_holder *holder);
enum surface_result surface_unuse(struct surface_state *state, struct surface_holder *holder);

enum surface_result surface_right_made(struct surface_state *state);
void surface_right_gone(struct surface_state *state);

// `asked` is an enum surface_purgeable, and `before` is what it was.
enum surface_result surface_purge(struct surface_state *state, uint32_t asked, uint32_t *before);
// The memory was looked at, and the machine had taken what was volatile.
void surface_emptied(struct surface_state *state);

void surface_holder_gone(struct surface_state *state, struct surface_holder *holder);

#endif
