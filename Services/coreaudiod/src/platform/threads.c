// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include "threads.h"

#include <stdatomic.h>
#include <stdlib.h>

#include "hub.h"
#include "system.h"

struct thread {
    uint32_t card;
    _Atomic bool used;
    bool has_event;
    struct system_event event;
    struct engine *engine;
};
static struct thread threads[2 * HUB_DEVICES]; // some may end while others begin

static void body(void *context)
{
    struct thread *thread = context;
    struct engine *engine = thread->engine;
    // It wakes each time that there is room for the next part of the sound.
    system_real_time((uint64_t)(AUDIO_GRID / engine->card.format.rate * system_ticks_per_second()));
    while (!engine->ended) {
        const uint64_t wake = engine_turn(engine, system_now());
        if (wake != ENGINE_RESTS) {
            system_wait_until(wake);
        }
        else if (!engine->ended) {
            system_event_wait(&thread->event);
        }
    }
    atomic_store(&thread->used, false); // a wake that still comes is one too many, and harmless
    engine_over(engine);
}

bool threads_begin(void *context, uint32_t card, struct engine *engine)
{
    (void)context;
    for (uint32_t i = 0; i < 2 * HUB_DEVICES; i++) {
        struct thread *thread = &threads[i];
        if (atomic_load(&thread->used)) {
            continue;
        }
        thread->has_event = thread->has_event || system_event_init(&thread->event);
        if (!thread->has_event) {
            return false;
        }
        thread->card = card;
        thread->engine = engine;
        atomic_store(&thread->used, true);
        if (!system_thread("com.apple.audio.card", body, thread)) {
            atomic_store(&thread->used, false);
            return false;
        }
        return true;
    }
    return false;
}

void threads_wake(void *context, uint32_t card)
{
    (void)context;
    for (uint32_t i = 0; i < 2 * HUB_DEVICES; i++) {
        if (atomic_load(&threads[i].used) && threads[i].card == card) {
            system_event_signal(&threads[i].event);
        }
    }
}
