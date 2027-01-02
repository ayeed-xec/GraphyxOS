// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// What belongs to one card: its clock, its mixer, and the thread that serves both. The thread takes
// no lock, no memory and no time that it does not know. What it should do comes as orders through a
// queue with one writer, the service's control, and one reader, the thread (ADR-1232, ADR-1234).

#ifndef ENGINE_H
#define ENGINE_H

#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>

#include "audio_clock.h"
#include "mixer.h"

// What the driver gives. The ring has a power of two of frames, and a frame's place is its number.
struct engine_card {
    struct audio_format format;
    void *ring;
    uint32_t frames;
    uint32_t margin; // S: how long before it is played a frame has to be written
    // The newest pair of a frame and the time at which it was played, both read at once. False when
    // the card has not played yet. The thread calls it.
    bool (*pair)(void *context, uint64_t *frame, uint64_t *ticks);
    void *context;
};

enum engine_order_kind {
    ENGINE_RUN,   // the card was started, its frames count from 0
    ENGINE_REST,  // it will be stopped
    ENGINE_CARD,  // it has another format: between REST and RUN
    ENGINE_PLAY,  // a program's ring is mixed from now on
    ENGINE_LEAVE, // not any more
    ENGINE_CYCLE,
    ENGINE_AUDIBLE,
    ENGINE_GAIN,
    ENGINE_MONO,
    ENGINE_END, // the thread ends
};

struct engine_order {
    enum engine_order_kind kind;
    uint32_t stream;
    uint32_t cycle;
    bool yes; // audible, mono
    float gain;
    struct audio_ring ring;
    struct engine_card card;
};

#define ENGINE_ORDERS 1024u
#define ENGINE_STILL 0.2 // seconds without a new pair, after which a card counts as standing still

struct engine {
    // Both sides.
    _Atomic uint32_t given; // orders, counted without end
    _Atomic uint32_t taken;
    _Atomic bool over;        // the thread does not use this any more
    _Atomic bool still;       // the card does not move
    _Atomic uint64_t rate;    // measured: the bits of a double
    _Atomic uint64_t skipped; // frames that the card played before they were written
    struct engine_order orders[ENGINE_ORDERS];

    // Only the thread.
    struct engine_card card;
    struct audio_clock_page *page; // that programs read
    struct audio_clock clock;
    struct mixer mixer;
    double ticks_per_second;
    bool running;
    bool ended;
    uint64_t pair_frame;
    uint64_t pair_ticks;
    uint64_t moved; // when the last new pair came
};

// Before its thread. False when there can be no such card.
bool engine_init(struct engine *engine, const struct engine_card *card,
                 struct audio_clock_page *page, double ticks_per_second, float gain);

// Control. False when the queue is full: the thread takes all of them each time that it wakes, so
// wait. The thread has to be woken when it rests.
bool engine_give(struct engine *engine, const struct engine_order *order);
// Whether everything up to now was done, and memory that was taken away is not used any more.
uint32_t engine_last(const struct engine *engine);
bool engine_done(const struct engine *engine, uint32_t order);
double engine_rate(const struct engine *engine);

#define ENGINE_RESTS UINT64_MAX
// The thread, woken at `now`. Returns when to wake it again, or ENGINE_RESTS: when there is an
// order. engine->ended says that there is nothing more to do, ever.
uint64_t engine_turn(struct engine *engine, uint64_t now);
// The last thing that the thread does, when engine->ended.
void engine_over(struct engine *engine);

#endif
