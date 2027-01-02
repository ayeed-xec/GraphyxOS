// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The service's control: one thread that answers programs, starts and stops cards, and gives orders
// to the threads of the cards. It knows no Mach and no driver; those are behind a table of
// functions.

#ifndef CONTROL_H
#define CONTROL_H

#include "engine.h"
#include "hub.h"
#include "settings.h"

#define CONTROL_LINGER 1.0 // seconds that a card runs on after the last program
#define CONTROL_STARTS 3u  // of a card that stands still
#define CONTROL_SPAN 10.0  // within these seconds; after that it counts as gone

struct control_calls {
    void *context;
    uint64_t (*now)(void *context);
    double ticks_per_second;
    void (*pause)(void *context); // about a millisecond, while a thread takes its orders

    // Memory of zeros that a program and the service share. NULL when there is none.
    void *(*share)(void *context, uint32_t client, uint32_t card, size_t size);
    void (*unshare)(void *context, uint32_t client, uint32_t card, void *memory, size_t size);
    // A page that programs can only read.
    struct audio_clock_page *(*page)(void *context, uint32_t card);
    void (*unpage)(void *context, uint32_t card, struct audio_clock_page *page);

    void (*tell)(void *context, uint32_t client, const void *message, size_t size);
    void (*save)(void *context, const char *text, size_t size);

    // The thread of a card calls engine_turn until engine->ended, and then engine_over.
    bool (*thread)(void *context, uint32_t card, struct engine *engine);
    void (*wake)(void *context, uint32_t card);

    // The driver. With start, frames count from 0 and the ring is silent. `set` is called while the
    // card stands, and changes what of `card` is another now.
    bool (*start)(void *context, uint32_t card);
    void (*stop)(void *context, uint32_t card);
    bool (*set)(void *context, uint32_t card, double rate, uint32_t format,
                struct engine_card *changed);
    void (*lost)(void *context, uint32_t card); // it was given up, and is not used any more
};

struct control;

struct control *control_make(const struct control_calls *calls, const char *settings, size_t size);
void control_end(struct control *control);

// A card came. `key` is the caller's name for it. 0 when it cannot be used.
AudioObjectID control_plug(struct control *control, uint32_t key,
                           const struct hub_device_info *info, double rate, uint32_t format,
                           const struct engine_card *card);
void control_unplug(struct control *control, uint32_t key);

uint32_t control_join(struct control *control, int32_t pid, bool trusted); // or HUB_CLIENTS
void control_trust(struct control *control, uint32_t client, bool trusted);
void control_leave(struct control *control, uint32_t client);
size_t control_answer(struct control *control, uint32_t client, const void *question, size_t size,
                      void *answer);

// Looks after the cards. Returns when it wants to be called again, or UINT64_MAX: after the next
// message.
uint64_t control_turn(struct control *control);

// What a program may ask for to put it into its memory: of a stream that it has open.
bool control_shared(const struct control *control, uint32_t client, AudioObjectID device,
                    uint32_t *key, void **ring, size_t *size);

#endif
