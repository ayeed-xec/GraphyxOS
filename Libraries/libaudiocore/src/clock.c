// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include "audio_clock.h"

#include <math.h>
#include <string.h>

// The loop is of the second order: each pair moves the line by a part of what it is off, and turns
// it by a part of that. Both parts come from the width, so that the loop neither swings nor creeps
// (its damping is 1/sqrt(2)). It starts wide and narrows to a bandwidth of a tenth of a hertz.
#define WIDEST 0.5
#define NARROWS 0.85 // with each pair
#define BANDWIDTH 0.1
#define FAR_OFF 0.005 // seconds
#define STRAYS 3u
// No crystal is a hundredth off.
#define MOST_DRIFT 0.01

uint64_t audio_line_ticks(const struct audio_line *line, double frame)
{
    const double away = (frame - (double)line->frame) * line->ticks_per_frame;
    const double ticks = (double)line->ticks;
    if (!(away > -ticks)) {
        return 0;
    }
    // Added as whole numbers, for a double does not hold the ticks of some months.
    return away < 0 ? line->ticks - (uint64_t)-away : line->ticks + (uint64_t)away;
}

double audio_line_frame(const struct audio_line *line, uint64_t ticks)
{
    const double away =
        ticks >= line->ticks ? (double)(ticks - line->ticks) : -(double)(line->ticks - ticks);
    return (double)line->frame + away / line->ticks_per_frame;
}

void audio_clock_init(struct audio_clock *clock, double rate, double ticks_per_second)
{
    const double nominal = ticks_per_second / rate;
    *clock = (struct audio_clock){.line = {.ticks_per_frame = nominal, .nominal = nominal},
                                  .width = WIDEST,
                                  .ticks_per_second = ticks_per_second,
                                  .rate = rate};
}

static void begin(struct audio_clock *clock, uint64_t frame, uint64_t ticks)
{
    clock->line.frame = frame;
    clock->line.ticks = ticks;
    clock->line.ticks_per_frame = clock->line.nominal;
    clock->line.jumps++;
    clock->line.running = true;
    clock->fraction = 0;
    clock->width = WIDEST;
    clock->strays = 0;
}

enum audio_clock_step audio_clock_add(struct audio_clock *clock, uint64_t frame, uint64_t ticks)
{
    struct audio_line *line = &clock->line;
    if (!line->running) {
        begin(clock, frame, ticks);
        return AUDIO_CLOCK_JUMPED;
    }

    const bool later = frame > line->frame && ticks > line->ticks;
    const double frames = later ? (double)(frame - line->frame) : 0;
    const double expected = clock->fraction + frames * line->ticks_per_frame;
    const double off = later ? (double)(ticks - line->ticks) - expected : 0;
    if (!later || fabs(off) > FAR_OFF * clock->ticks_per_second) {
        if (++clock->strays < STRAYS) {
            return AUDIO_CLOCK_LEFT_OUT;
        }
        begin(clock, frame, ticks);
        return AUDIO_CLOCK_JUMPED;
    }
    clock->strays = 0;

    // A pair that comes after a longer time has more to say, but it is still only one.
    const double narrow = fmin(2 * M_PI * BANDWIDTH * frames / clock->rate, 0.1);
    const double width = fmax(clock->width, narrow);
    clock->width = fmax(clock->width * NARROWS, narrow);

    const double to = expected + M_SQRT2 * width * off;
    const double whole = floor(to);
    line->frame = frame;
    line->ticks += (uint64_t)whole; // not below 0: what was expected is, and off is no more than it
    clock->fraction = to - whole;
    const double turned = line->ticks_per_frame + width * width * off / frames;
    line->ticks_per_frame =
        fmin(fmax(turned, line->nominal * (1 - MOST_DRIFT)), line->nominal * (1 + MOST_DRIFT));
    return AUDIO_CLOCK_MOVED;
}

static uint64_t bits_of_double(double value)
{
    uint64_t bits;
    memcpy(&bits, &value, sizeof bits);
    return bits;
}

static double double_of_bits(uint64_t bits)
{
    double value;
    memcpy(&value, &bits, sizeof value);
    return value;
}

uint64_t audio_cycle_wake(const struct audio_line *line, uint64_t frame, uint32_t cycle,
                          uint32_t safety)
{
    return audio_line_ticks(line, (double)frame - safety - cycle);
}

uint64_t audio_cycle_due(const struct audio_line *line, uint64_t frame, uint32_t safety)
{
    return audio_line_ticks(line, (double)frame - safety);
}

uint64_t audio_cycle_first(const struct audio_line *line, uint64_t now, uint64_t from,
                           uint32_t cycle, uint32_t safety)
{
    const double at = audio_line_frame(line, now) + safety + cycle;
    const uint64_t frame = at > 0 ? (uint64_t)at + 1 : 0;
    const uint64_t first = frame > from ? frame : from;
    return (first + cycle - 1) / cycle * cycle;
}

void audio_clock_page_write(struct audio_clock_page *page, const struct audio_line *line)
{
    const uint32_t turn = atomic_load_explicit(&page->turn, memory_order_relaxed) | 1;
    atomic_store_explicit(&page->turn, turn, memory_order_relaxed);
    atomic_thread_fence(memory_order_release);
    atomic_store_explicit(&page->running, line->running, memory_order_relaxed);
    atomic_store_explicit(&page->frame, line->frame, memory_order_relaxed);
    atomic_store_explicit(&page->ticks, line->ticks, memory_order_relaxed);
    atomic_store_explicit(&page->ticks_per_frame, bits_of_double(line->ticks_per_frame),
                          memory_order_relaxed);
    atomic_store_explicit(&page->nominal, bits_of_double(line->nominal), memory_order_relaxed);
    atomic_store_explicit(&page->jumps, line->jumps, memory_order_relaxed);
    atomic_store_explicit(&page->turn, turn + 1, memory_order_release);
}

bool audio_clock_page_read(const struct audio_clock_page *page, struct audio_line *line)
{
    // Writing takes some nanoseconds. A writer that is stopped in it is waited for no longer
    // than this; the caller goes on with the line it has.
    for (int tries = 0; tries < 1000; tries++) {
        const uint32_t turn = atomic_load_explicit(&page->turn, memory_order_acquire);
        if (turn & 1) {
            continue;
        }
        const struct audio_line read = {
            .frame = atomic_load_explicit(&page->frame, memory_order_relaxed),
            .ticks = atomic_load_explicit(&page->ticks, memory_order_relaxed),
            .ticks_per_frame =
                double_of_bits(atomic_load_explicit(&page->ticks_per_frame, memory_order_relaxed)),
            .nominal = double_of_bits(atomic_load_explicit(&page->nominal, memory_order_relaxed)),
            .jumps = atomic_load_explicit(&page->jumps, memory_order_relaxed),
            .running = atomic_load_explicit(&page->running, memory_order_relaxed) != 0,
        };
        atomic_thread_fence(memory_order_acquire);
        if (atomic_load_explicit(&page->turn, memory_order_relaxed) == turn) {
            *line = read;
            return true;
        }
    }
    return false;
}
