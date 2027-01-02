// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The time of a device: a straight line from sample frames to ticks of the computer's clock. The
// service draws it through the pairs of position and time that the card gives (ADR-1236), and
// shows it to programs on a page that they can only read. Ticks are those of whoever uses it:
// mach_absolute_time in the system, and a number that the test turns on the host.

#ifndef AUDIO_CLOCK_H
#define AUDIO_CLOCK_H

#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>

struct audio_line {
    uint64_t frame;         // one frame of the device, and
    uint64_t ticks;         // when it is played
    double ticks_per_frame; // as it is, which is never quite what the rate says
    double nominal;         // as the rate says
    uint32_t jumps;         // how often the line was begun anew
    bool running;
};

// When the frame is played. Frames before the line's own are as good as those behind it.
uint64_t audio_line_ticks(const struct audio_line *line, double frame);
// Which frame is played then; below 0 when that was before the device began.
double audio_line_frame(const struct audio_line *line, uint64_t ticks);

// Programs give their sound in cycles that begin at multiples of their length, and the service
// takes it at places on this grid (Docs/spec/audio.md, M). `safety` is how long before a frame is
// played the service may come for it: M, and what the card needs.
#define AUDIO_GRID 32u

// When the program has to wake to have a whole cycle of time for the one that begins at `frame`.
uint64_t audio_cycle_wake(const struct audio_line *line, uint64_t frame, uint32_t cycle,
                          uint32_t safety);
// When that cycle has to be there.
uint64_t audio_cycle_due(const struct audio_line *line, uint64_t frame, uint32_t safety);
// The first cycle whose wake is not over yet, and that does not begin before `from`.
uint64_t audio_cycle_first(const struct audio_line *line, uint64_t now, uint64_t from,
                           uint32_t cycle, uint32_t safety);

// The filter.
struct audio_clock {
    struct audio_line line;
    double fraction; // of a tick, behind line.ticks
    double width;    // of the loop: how much it believes the newest pair
    double ticks_per_second;
    double rate;
    uint32_t strays; // pairs in a row that lay far off
};

// No line yet: the first pair gives it.
void audio_clock_init(struct audio_clock *clock, double rate, double ticks_per_second);

enum audio_clock_step {
    AUDIO_CLOCK_MOVED,
    AUDIO_CLOCK_LEFT_OUT, // the pair lies too far off the line, or is not later than the last one
    AUDIO_CLOCK_JUMPED,   // the line was begun anew: with the first pair, or the third far one in a
                          // row
};
// A frame, counted from the start of the device without end, and the time at which it was played.
enum audio_clock_step audio_clock_add(struct audio_clock *clock, uint64_t frame, uint64_t ticks);

// The page. Only the service writes it; who reads it copies the line whole, or is told that it
// cannot, because the writer stopped in the middle.
struct audio_clock_page {
    _Atomic uint32_t turn; // odd while it is written
    _Atomic uint32_t running;
    _Atomic uint64_t frame;
    _Atomic uint64_t ticks;
    _Atomic uint64_t ticks_per_frame; // the bits of a double
    _Atomic uint64_t nominal;         // the same
    _Atomic uint32_t jumps;
    uint32_t reserved;
};

void audio_clock_page_write(struct audio_clock_page *page, const struct audio_line *line);
bool audio_clock_page_read(const struct audio_clock_page *page, struct audio_line *line);

#endif
