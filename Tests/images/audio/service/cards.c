// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Two cards that play into nothing, at the speed of the machine's clock. A thread looks at each
// frame after its time, as a card would read it, and says on the console which programs were heard
// and how many frames in order. SIGUSR1 pulls out the first card.

#include "cards.h"

#include <signal.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

#include "../played.h"
#include "system.h"

#define CARDS 2u
#define FRAMES 16384u
#define STEP 512u // frames between two times that the card tells
// Frames, 30 ms. A card in a PC needs 1 ms, but threads of a system in QEMU wake up to 11 ms late,
// and here it is the way of the sound that is tested, not QEMU's clock.
#define MARGIN 1440u
#define WORTH 4800 // frames in order that are worth a line

struct card {
    _Atomic bool plays;
    _Atomic uint64_t begun;
    float ring[2 * FRAMES];
    // Only the thread that looks.
    bool looked; // since it was started
    uint64_t seen;
    uint32_t program;
    uint32_t next; // the frame of its signal that has to come
    uint32_t length;
};
static struct card cards[CARDS];
static struct control *control;
static mach_port_t events;
static volatile sig_atomic_t pulled;

static double rate(void)
{
    return 48000 / system_ticks_per_second();
}

static bool pair(void *context, uint64_t *frame, uint64_t *ticks)
{
    struct card *card = context;
    const uint64_t begun = atomic_load(&card->begun);
    const uint64_t steps = (uint64_t)((double)(system_now() - begun) * rate()) / STEP;
    *frame = steps * STEP;
    *ticks = begun + (uint64_t)((double)*frame / rate());
    return atomic_load(&card->plays);
}

static void say(const struct card *card)
{
    if (card->length >= WORTH) {
        fprintf(stderr, "card %c: program %u: %u frames in order\n", (char)('A' + (card - cards)),
                card->program, card->length);
    }
}

static void look(struct card *card, uint64_t until)
{
    for (; card->seen < until; card->seen++) {
        float *frame = &card->ring[2 * (card->seen % FRAMES)];
        uint32_t program = 0, number = 0;
        const bool good = played_read(frame[0], frame[1], &program, &number);
        if (!good || program != card->program || number != card->next) {
            say(card);
            card->length = 0;
        }
        card->length += good;
        card->program = program;
        card->next = (number + 1) % PLAYED_TURN;
        if (good && card->length == WORTH) {
            say(card); // at once too, as the service may be killed before the end
        }
        frame[0] = frame[1] = 0; // what is not written again is silence
    }
}

static void body(void *nothing)
{
    (void)nothing;
    for (;;) {
        for (uint32_t i = 0; i < CARDS; i++) {
            struct card *card = &cards[i];
            if (atomic_load(&card->plays)) {
                const uint64_t played =
                    (uint64_t)((double)(system_now() - atomic_load(&card->begun)) * rate());
                card->seen = card->looked ? card->seen : 0;
                card->looked = true;
                look(card, played);
            }
            else if (card->looked) {
                say(card);
                card->length = 0;
                card->looked = false;
            }
        }
        if (pulled == 1) {
            pulled = 2;
            mach_msg_header_t message = {.msgh_bits = MACH_MSGH_BITS(MACH_MSG_TYPE_MAKE_SEND, 0),
                                         .msgh_size = sizeof message,
                                         .msgh_remote_port = events};
            mach_msg(&message, MACH_SEND_MSG, sizeof message, 0, MACH_PORT_NULL, 0, MACH_PORT_NULL);
        }
        system_wait_until(system_now() + (uint64_t)(0.005 * system_ticks_per_second()));
    }
}

static void pull(int nothing)
{
    (void)nothing;
    pulled = pulled == 0 ? 1 : pulled;
}

static void plug(uint32_t i)
{
    struct hub_device_info info = {
        .model_uid = "test",
        .maker = "GRAPHYX",
        .transport = kAudioDeviceTransportTypePCI,
        .safety = {MARGIN + AUDIO_GRID},
        .stream_count = 1,
        .streams = {{HUB_OUTPUT, 2, kAudioStreamTerminalTypeSpeaker}},
        .rate_count = 1,
        .rates = {48000},
        .format_count = 1,
        .formats = {{0, kAudioFormatLinearPCM, kAudioFormatFlagIsFloat | kAudioFormatFlagIsPacked,
                     8, 1, 8, 2, 32, 0}},
        .volume = true,
        .lowest = -64};
    snprintf(info.uid, sizeof info.uid, "test-card-%c", (char)('A' + i));
    snprintf(info.name, sizeof info.name, "Test card %c", (char)('A' + i));
    const struct engine_card card = {.format = {.encoding = AUDIO_FLOAT,
                                                .bytes = 4,
                                                .bits = 32,
                                                .interleaved = true,
                                                .channels = 2,
                                                .frame_bytes = 8,
                                                .rate = 48000},
                                     .ring = cards[i].ring,
                                     .frames = FRAMES,
                                     .margin = MARGIN,
                                     .pair = pair,
                                     .context = &cards[i]};
    if (control_plug(control, i, &info, 48000, 0, &card) == 0) {
        fprintf(stderr, "card %c: refused\n", (char)('A' + i));
    }
}

void cards_begin(struct control *with, mach_port_t set)
{
    control = with;
    if (mach_port_allocate(mach_task_self(), MACH_PORT_RIGHT_RECEIVE, &events) != KERN_SUCCESS ||
        mach_port_insert_member(mach_task_self(), events, set) != KERN_SUCCESS ||
        !system_thread("card", body, NULL)) {
        fprintf(stderr, "card: no thread\n");
        return;
    }
    signal(SIGUSR1, pull);
    for (uint32_t i = 0; i < CARDS; i++) {
        plug(i);
    }
}

void cards_message(mach_msg_header_t *message)
{
    if (message->msgh_local_port == events) {
        control_unplug(control, 0);
    }
}

bool cards_start(void *context, uint32_t card)
{
    (void)context;
    memset(cards[card].ring, 0, sizeof cards[card].ring);
    atomic_store(&cards[card].begun, system_now());
    atomic_store(&cards[card].plays, true);
    return true;
}

void cards_stop(void *context, uint32_t card)
{
    (void)context;
    atomic_store(&cards[card].plays, false);
}

bool cards_set(void *context, uint32_t card, double new_rate, uint32_t format,
               struct engine_card *changed)
{
    (void)context;
    (void)card;
    (void)changed;
    return new_rate == 48000 && format == 0;
}

void cards_lost(void *context, uint32_t card)
{
    (void)context;
    fprintf(stderr, "card %c: given up\n", (char)('A' + card));
}
