// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Decides when a display is composed and which refresh a commit is shown at. It has no
// clock of its own: every time comes from the caller, so tests need no waiting.

#ifndef WS_PACER_H
#define WS_PACER_H

#include "../shared/ws_types.h"

struct ws_pacer {
    uint64_t refresh_ns;     // time between refreshes, never 0
    uint64_t budget_ns;      // how long before a refresh composing must start
    uint64_t last_vsync_ns;  // a refresh that happened
    uint64_t composed_vsync; // the refresh the last composition was for, 0 before any
    uint64_t target_vsync;   // the refresh ws_pacer_damage promised; 0 when nothing waits
};

// WS_ERR_INVALID when refresh_ns is 0 or budget_ns is 0 or not less than refresh_ns.
enum ws_status ws_pacer_init(struct ws_pacer *pacer, uint64_t refresh_ns, uint64_t budget_ns,
                             uint64_t first_vsync_ns);

// The first refresh strictly after `now`; last_vsync_ns itself for an earlier `now`. When the
// next one does not fit in 64 bits it is UINT64_MAX, and that one may then be given more than
// once.
uint64_t ws_pacer_next_vsync(const struct ws_pacer *pacer, uint64_t now);

// The display reports a refresh at `vsync_ns`, as of `now`. A report not newer than the
// last one, or later than `now` (impossible: a refresh cannot be reported before it
// happens), is ignored, so one bad time cannot freeze the display. The next ones are
// counted from here, so a drifting or late report corrects the pacer. A promised refresh
// moves to the nearest one of the new count, but at least one refresh after the report.
void ws_pacer_vsync(struct ws_pacer *pacer, uint64_t vsync_ns, uint64_t now);

// Something changed at `now`. Returns the refresh it will be shown at: the one already
// promised, if any; otherwise the first refresh v after `now` with v - now >= budget_ns and,
// after a composition, v > composed_vsync + refresh_ns / 2, so that a corrected count does
// not make one refresh look like two.
uint64_t ws_pacer_damage(struct ws_pacer *pacer, uint64_t now);

// When to wake to compose: 0 when nothing waits, else target_vsync - budget_ns, or 1 when
// that would be 0 or less. It may already be past, which means now.
uint64_t ws_pacer_wake_time(const struct ws_pacer *pacer);

// Composing starts at `now`: returns the refresh it is for and forgets the promise. Returns 0
// and changes nothing when nothing waits or it is too early (now < target_vsync and
// target_vsync - now > budget_ns). Being late is no reason to wait: while `now` is before
// target_vsync it returns that, and afterwards ws_pacer_next_vsync(now).
uint64_t ws_pacer_begin(struct ws_pacer *pacer, uint64_t now);

// How many refreshes lie between two callbacks for a client that asks for `asked` a
// second on a display that does `hz`: at least 1; the largest whole divisor that is not
// slower than asked. 60 and 30 give 2; 60 and 24 give 2, as macOS does; 0 asked gives 1.
uint32_t ws_pacer_divisor(uint32_t hz, uint32_t asked);

#endif
