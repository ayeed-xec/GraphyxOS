// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include "world.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../coreaudiod_hub/world.h"
#include "client.h"
#include "listeners.h"
#include "service.h"
#include "system.h"

struct hub world_hub;
struct card world_cards[CARDS];
bool world_off, world_refuse;

// The thread of the service for questions, and those of its cards.
static pthread_mutex_t lock;
static uint32_t me;
static struct audio_clock_page pages[PLUGS]; // programs may read one after its card is gone

static void notice(void *context, uint32_t client, const struct audio_address *changed,
                   uint32_t count)
{
    (void)context;
    (void)client;
    _Alignas(8) uint8_t bytes[AUDIO_MESSAGE_MOST];
    const struct audio_message head = {.kind = AUDIO_MESSAGE_NOTICE,
                                       .value_size = count * (uint32_t)sizeof *changed};
    notices_take(bytes, audio_message_write(bytes, &head, NULL, changed));
}

static void begin_line(struct card *card, double rate)
{
    const double ticks = system_ticks_per_second() / rate;
    const uint32_t jumps = card->line.jumps + 1;
    const double frame =
        card->line.running ? audio_line_frame(&card->line, system_now()) + 1000 : 0;
    card->line = (struct audio_line){(uint64_t)frame, system_now(), ticks * 1.0001,
                                     ticks,           jumps,        card->line.running};
    card->played = (uint64_t)frame;
    audio_clock_page_write(card->page, &card->line);
}

static bool set_rate(void *context, uint32_t key, double rate)
{
    (void)context;
    begin_line(&world_cards[key], rate);
    world_cards[key].service = system_now();
    hub_device_rate(&world_hub, key, rate);
    return true;
}

static bool set_format(void *context, uint32_t key, uint32_t format)
{
    (void)context;
    hub_device_format(&world_hub, key, format);
    return true;
}

static void set_gain(void *context, uint32_t key, float gain)
{
    (void)context;
    mixer_set_gain(&world_cards[key].mixer, gain, 480);
}

static bool open_ring(void *context, uint32_t client, uint32_t key, uint32_t channels,
                      uint32_t frames)
{
    (void)context;
    (void)client;
    struct card *card = &world_cards[key];
    if (world_refuse) {
        return false;
    }
    card->memory = calloc(1, audio_ring_size(channels, frames));
    card->program = audio_ring_at(card->memory, channels, frames);
    return true;
}

static void stop(void *context, uint32_t client, uint32_t key)
{
    (void)context;
    (void)client;
    struct card *card = &world_cards[key];
    audio_ring_rest(&card->program);
    mixer_remove(&card->mixer, 0);
    card->plays = false;
}

static void close_ring(void *context, uint32_t client, uint32_t key)
{
    (void)context;
    (void)client;
    (void)key; // its memory goes when nobody uses it: service_unmap
}

static bool start(void *context, uint32_t client, uint32_t key, uint32_t frames)
{
    (void)context;
    (void)client;
    struct card *card = &world_cards[key];
    if (world_refuse) {
        return false;
    }
    if (card->plays) {
        mixer_set_cycle(&card->mixer, 0, frames);
        return true;
    }
    if (!card->line.running) {
        card->line.running = true;
        card->line.ticks = system_now();
        card->service = system_now();
        audio_clock_page_write(card->page, &card->line);
    }
    audio_ring_take(&card->program, mixer_add(&card->mixer, 0, &card->program, frames, true));
    card->plays = true;
    return true;
}

static void settings(void *context)
{
    (void)context;
}

static void begin_hub(void)
{
    const struct hub_calls calls = {NULL,      notice,     set_rate, set_format, set_gain,
                                    open_ring, close_ring, start,    stop,       settings};
    hub_init(&world_hub, &calls);
    me = hub_client_add(&world_hub, 42, true);
}

void world_restart(void)
{
    pthread_mutex_lock(&lock);
    begin_hub();
    for (unsigned k = 0; k < CARDS; k++) {
        if (world_cards[k].there) {
            world_plug(k);
        }
    }
    pthread_mutex_unlock(&lock);
    client_lost();
}

void world_begin(void)
{
    pthread_mutexattr_t recursive;
    pthread_mutexattr_init(&recursive);
    pthread_mutexattr_settype(&recursive, PTHREAD_MUTEX_RECURSIVE);
    pthread_mutex_init(&lock, &recursive);
    begin_hub();
}

void world_end(void)
{
    for (unsigned k = 0; k < CARDS; k++) {
        free(world_cards[k].heard);
        world_cards[k].heard = NULL;
    }
}

void world_plug(unsigned k)
{
    pthread_mutex_lock(&lock);
    struct card *card = &world_cards[k];
    float *heard = card->heard != NULL ? card->heard : malloc(HEARD * 4 * sizeof *heard);
    memset(heard, 0, HEARD * 4 * sizeof *heard);
    const uint32_t jumps = card->line.jumps;
    memset(card, 0, sizeof *card);
    card->heard = heard;
    static unsigned plugs;
    if (plugs == PLUGS) {
        abort();
    }
    card->page = &pages[plugs++];
    card->channels = k == 2 ? 3 : 2;
    card->line.jumps = jumps;
    begin_line(card, 48000);
    const struct audio_format format = {.encoding = AUDIO_FLOAT,
                                        .bytes = 4,
                                        .bits = 32,
                                        .interleaved = true,
                                        .channels = card->channels,
                                        .frame_bytes = 4 * card->channels,
                                        .rate = 48000};
    if (!mixer_init(&card->mixer, &format, card->ring, CARD_FRAMES, WORLD_MARGIN, 1)) {
        abort();
    }
    char uid[] = "card 0";
    uid[5] = (char)('0' + k);
    struct hub_device_info info = world_card(uid, k == 0);
    info.safety[HUB_OUTPUT] = WORLD_MARGIN + AUDIO_GRID;
    if (k == 2) {
        info.stream_count = 2;
        info.streams[1].way = HUB_OUTPUT;
        info.streams[1].channels = 1;
    }
    card->id = hub_device_add(&world_hub, k, &info, 48000, 0);
    card->there = true;
    pthread_mutex_unlock(&lock);
}

void world_unplug(unsigned k)
{
    pthread_mutex_lock(&lock);
    world_cards[k].there = false;
    world_cards[k].line.running = false;
    audio_clock_page_write(world_cards[k].page, &world_cards[k].line);
    hub_device_remove(&world_hub, k);
    pthread_mutex_unlock(&lock);
}

void world_turn(unsigned k, uint64_t now)
{
    struct card *card = &world_cards[k];
    pthread_mutex_lock(&lock);
    if (!card->line.running) {
        pthread_mutex_unlock(&lock);
        return;
    }
    const double frame = audio_line_frame(&card->line, now);
    while ((double)card->played < frame) {
        float *place = card->ring + (card->played % CARD_FRAMES) * card->channels;
        if (card->played < HEARD) {
            memcpy(card->heard + card->played * card->channels, place,
                   card->channels * sizeof(float));
        }
        memset(place, 0, card->channels * sizeof(float));
        card->played++;
    }
    if (now >= card->service) {
        card->service = mixer_cycle(&card->mixer, &card->line, now);
    }
    pthread_mutex_unlock(&lock);
}

// ---- what the framework asks for

bool service_ask(const void *question, size_t size, void *answer, size_t *answer_size)
{
    if (world_off) {
        return false;
    }
    pthread_mutex_lock(&lock);
    *answer_size = hub_answer(&world_hub, me, question, size, answer);
    pthread_mutex_unlock(&lock);
    return *answer_size > 0;
}

static struct card *card_of(AudioObjectID device)
{
    for (unsigned k = 0; k < CARDS; k++) {
        if (world_cards[k].id == device) {
            return &world_cards[k];
        }
    }
    return NULL;
}

bool service_map(AudioObjectID device, size_t ring_size, void **ring,
                 const struct audio_clock_page **page)
{
    pthread_mutex_lock(&lock);
    struct card *card = card_of(device);
    const bool done =
        card != NULL && ring_size == audio_ring_size(card->program.channels, card->program.frames);
    if (done) {
        *ring = card->memory;
        *page = card->page;
    }
    pthread_mutex_unlock(&lock);
    return done;
}

void service_unmap(AudioObjectID device, size_t ring_size, void *ring,
                   const struct audio_clock_page *page)
{
    (void)device;
    (void)ring_size;
    (void)page;
    free(ring);
}
