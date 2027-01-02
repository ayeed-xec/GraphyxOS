// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include "engine.h"

#include <string.h>

bool engine_init(struct engine *engine, const struct engine_card *card,
                 struct audio_clock_page *page, double ticks_per_second, float gain)
{
    memset(engine, 0, sizeof *engine);
    engine->card = *card;
    engine->page = page;
    engine->ticks_per_second = ticks_per_second;
    audio_clock_init(&engine->clock, card->format.rate, ticks_per_second);
    audio_clock_page_write(page, &engine->clock.line);
    return card->format.rate > 0 &&
           mixer_init(&engine->mixer, &card->format, card->ring, card->frames, card->margin, gain);
}

// ---- control

bool engine_give(struct engine *engine, const struct engine_order *order)
{
    const uint32_t given = atomic_load_explicit(&engine->given, memory_order_relaxed);
    if (given - atomic_load_explicit(&engine->taken, memory_order_acquire) >= ENGINE_ORDERS) {
        return false;
    }
    engine->orders[given % ENGINE_ORDERS] = *order;
    atomic_store_explicit(&engine->given, given + 1, memory_order_release);
    return true;
}

uint32_t engine_last(const struct engine *engine)
{
    return atomic_load_explicit(&engine->given, memory_order_relaxed);
}

bool engine_done(const struct engine *engine, uint32_t order)
{
    return (int32_t)(atomic_load_explicit(&engine->taken, memory_order_acquire) - order) >= 0;
}

double engine_rate(const struct engine *engine)
{
    const uint64_t bits = atomic_load_explicit(&engine->rate, memory_order_relaxed);
    double rate;
    memcpy(&rate, &bits, sizeof rate);
    return rate;
}

// ---- the thread

// A clock that has no line yet. Programs see that it does not run, and later that time jumped.
static void new_clock(struct engine *engine)
{
    const uint32_t jumps = engine->clock.line.jumps;
    audio_clock_init(&engine->clock, engine->card.format.rate, engine->ticks_per_second);
    engine->clock.line.jumps = jumps;
    audio_clock_page_write(engine->page, &engine->clock.line);
}

static void take(struct engine *engine, const struct engine_order *order, uint64_t now)
{
    struct mixer *mixer = &engine->mixer;
    switch (order->kind) {
    case ENGINE_RUN:
        new_clock(engine);
        mixer_restart(mixer);
        engine->running = true;
        engine->pair_frame = engine->pair_ticks = 0;
        engine->moved = now;
        atomic_store_explicit(&engine->still, false, memory_order_relaxed);
        return;
    case ENGINE_REST:
        engine->running = false;
        new_clock(engine);
        return;
    case ENGINE_CARD:
        engine->card = order->card;
        mixer_set_card(mixer, &order->card.format, order->card.ring, order->card.frames,
                       order->card.margin);
        new_clock(engine);
        return;
    case ENGINE_PLAY: {
        struct audio_ring ring = order->ring;
        audio_ring_take(&ring, mixer_add(mixer, order->stream, &ring, order->cycle, order->yes));
        return;
    }
    case ENGINE_LEAVE:
        if (mixer->streams[order->stream].there) {
            audio_ring_rest(&mixer->streams[order->stream].ring);
        }
        mixer_remove(mixer, order->stream);
        return;
    case ENGINE_CYCLE:
        mixer_set_cycle(mixer, order->stream, order->cycle);
        return;
    case ENGINE_AUDIBLE:
        mixer_set_audible(mixer, order->stream, order->yes);
        return;
    case ENGINE_GAIN:
        mixer_set_gain(mixer, order->gain, (uint32_t)(engine->card.format.rate / 100));
        return;
    case ENGINE_MONO:
        mixer->mono = order->yes;
        return;
    case ENGINE_END:
        engine->running = false;
        engine->ended = true;
        new_clock(engine);
        return;
    }
}

static void look_at_card(struct engine *engine, uint64_t now)
{
    uint64_t frame, ticks;
    if (engine->card.pair(engine->card.context, &frame, &ticks) &&
        (frame != engine->pair_frame || ticks != engine->pair_ticks)) {
        engine->pair_frame = frame;
        engine->pair_ticks = ticks;
        engine->moved = now;
        if (audio_clock_add(&engine->clock, frame, ticks) != AUDIO_CLOCK_LEFT_OUT) {
            audio_clock_page_write(engine->page, &engine->clock.line);
            const double rate = engine->ticks_per_second / engine->clock.line.ticks_per_frame;
            uint64_t bits;
            memcpy(&bits, &rate, sizeof bits);
            atomic_store_explicit(&engine->rate, bits, memory_order_relaxed);
        }
    }
    const double quiet = now > engine->moved ? (double)(now - engine->moved) : 0;
    atomic_store_explicit(&engine->still, quiet > ENGINE_STILL * engine->ticks_per_second,
                          memory_order_relaxed);
}

uint64_t engine_turn(struct engine *engine, uint64_t now)
{
    uint32_t taken = atomic_load_explicit(&engine->taken, memory_order_relaxed);
    while (taken != atomic_load_explicit(&engine->given, memory_order_acquire)) {
        take(engine, &engine->orders[taken % ENGINE_ORDERS], now);
        atomic_store_explicit(&engine->taken, ++taken, memory_order_release);
    }
    if (!engine->running) {
        return ENGINE_RESTS;
    }
    look_at_card(engine, now);
    if (!engine->clock.line.running) {
        // The first pair comes when the card has started, and nobody says when.
        return now + (uint64_t)(engine->ticks_per_second / 1000);
    }
    const uint64_t wake = mixer_cycle(&engine->mixer, &engine->clock.line, now);
    atomic_store_explicit(&engine->skipped, engine->mixer.skipped, memory_order_relaxed);
    return wake;
}

void engine_over(struct engine *engine)
{
    atomic_store_explicit(&engine->over, true, memory_order_release);
}
