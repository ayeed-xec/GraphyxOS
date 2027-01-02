// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The world of coreaudio_threads (../coreaudio/world.h) made of the service's own control and
// engines, each with its thread. Only the messages and the cards are the test's.

#include <pthread.h>
#include <semaphore.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "../coreaudio/world.h"
#include "../coreaudiod_hub/world.h"
#include "client.h"
#include "control.h"
#include "listeners.h"
#include "service.h"
#include "system.h"

struct hub world_hub; // not used: the control has its own
struct card world_cards[CARDS];
bool world_off, world_refuse;

static struct control *control;
static uint32_t me;
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER; // the control is one thread

// Memory that two sides have. In the system each has a mapping of its own.
struct shared {
    struct shared *next;
    void *memory;
    _Atomic int users;
};
static struct shared *all;
static pthread_mutex_t shared_lock = PTHREAD_MUTEX_INITIALIZER;

static void let_go(void *memory)
{
    pthread_mutex_lock(&shared_lock);
    struct shared **place = &all;
    while ((*place)->memory != memory) {
        place = &(*place)->next;
    }
    struct shared *one = *place;
    const bool last = atomic_fetch_sub(&one->users, 1) == 1;
    if (last) {
        *place = one->next;
    }
    pthread_mutex_unlock(&shared_lock);
    if (last) {
        free(one->memory);
        free(one);
    }
}

// ---- cards

struct device {
    _Atomic bool plays;
    _Atomic uint64_t begun;
    _Atomic uint64_t end; // of its thread's rest
    float ring[CARD_FRAMES * 4];
    sem_t work;
    struct engine *engine;
    _Atomic double rate;
};
static struct device devices[PLUGS];
static struct audio_clock_page pages[PLUGS];
static unsigned plugs;

static bool pair(void *context, uint64_t *frame, uint64_t *ticks)
{
    struct device *device = context;
    const uint64_t begun = atomic_load(&device->begun);
    const double rate = atomic_load(&device->rate);
    const uint64_t eighth =
        (uint64_t)((double)(system_now() - begun) * rate / 1e9) / (CARD_FRAMES / 8);
    *frame = eighth * (CARD_FRAMES / 8);
    *ticks = begun + (uint64_t)((double)*frame / rate * 1e9);
    return atomic_load(&device->plays);
}

static void *serve(void *context)
{
    struct device *device = context;
    while (!device->engine->ended) {
        const uint64_t wake = engine_turn(device->engine, system_now());
        if (wake == ENGINE_RESTS) {
            if (!device->engine->ended) {
                sem_wait(&device->work);
            }
        }
        else {
            system_wait_until(wake);
        }
    }
    engine_over(device->engine);
    return NULL;
}

static uint64_t get_now(void *context)
{
    (void)context;
    return system_now();
}
static void rest(void *context)
{
    (void)context;
    usleep(1000);
}
static void *share(void *context, uint32_t client, uint32_t key, size_t size)
{
    (void)context;
    (void)client;
    (void)key;
    struct shared *new = malloc(sizeof *new);
    new->memory = calloc(1, size);
    atomic_init(&new->users, 1);
    pthread_mutex_lock(&shared_lock);
    new->next = all;
    all = new;
    pthread_mutex_unlock(&shared_lock);
    return new->memory;
}
static void unshare(void *context, uint32_t client, uint32_t key, void *memory, size_t size)
{
    (void)context;
    (void)client;
    (void)key;
    (void)size;
    let_go(memory);
}
static struct audio_clock_page *new_page(void *context, uint32_t key)
{
    (void)context;
    return &pages[key];
}
static void end_page(void *context, uint32_t key, struct audio_clock_page *page)
{
    (void)context;
    (void)key;
    (void)page;
}
static void tell(void *context, uint32_t client, const void *message, size_t size)
{
    (void)context;
    (void)client;
    notices_take(message, size);
}
static void save(void *context, const char *text, size_t size)
{
    (void)context;
    (void)text;
    (void)size;
}
static bool begin_thread(void *context, uint32_t key, struct engine *engine)
{
    (void)context;
    devices[key].engine = engine;
    sem_init(&devices[key].work, 0, 0);
    pthread_t thread;
    return pthread_create(&thread, NULL, serve, &devices[key]) == 0 && pthread_detach(thread) == 0;
}
static void wake(void *context, uint32_t key)
{
    (void)context;
    sem_post(&devices[key].work);
}
static bool start(void *context, uint32_t key)
{
    (void)context;
    atomic_store(&devices[key].begun, system_now());
    atomic_store(&devices[key].plays, true);
    return true;
}
static void stop(void *context, uint32_t key)
{
    (void)context;
    atomic_store(&devices[key].plays, false);
}
static bool set(void *context, uint32_t key, double rate, uint32_t format, struct engine_card *card)
{
    (void)context;
    (void)format;
    atomic_store(&devices[key].rate, rate);
    card->format.rate = rate;
    return true;
}
static void lost(void *context, uint32_t key)
{
    (void)context;
    (void)key;
    printf("a card was given up\n");
    abort();
}

// ---- the world

static void begin_control(void)
{
    const struct control_calls calls = {.now = get_now,
                                        .ticks_per_second = 1e9,
                                        .pause = rest,
                                        .share = share,
                                        .unshare = unshare,
                                        .page = new_page,
                                        .unpage = end_page,
                                        .tell = tell,
                                        .save = save,
                                        .thread = begin_thread,
                                        .wake = wake,
                                        .start = start,
                                        .stop = stop,
                                        .set = set,
                                        .lost = lost};
    control = control_make(&calls, "", 0);
    me = control_join(control, 42, true);
}

void world_begin(void)
{
    begin_control();
}

void world_restart(void)
{
    pthread_mutex_lock(&lock);
    control_end(control);
    begin_control();
    pthread_mutex_unlock(&lock);
    for (unsigned k = 0; k < CARDS; k++) {
        if (world_cards[k].there) {
            world_plug(k);
        }
    }
    client_lost();
}

void world_end(void)
{
    pthread_mutex_lock(&lock);
    control_end(control);
    pthread_mutex_unlock(&lock);
}

static unsigned keys[CARDS];

void world_plug(unsigned k)
{
    pthread_mutex_lock(&lock);
    if (plugs == PLUGS) {
        abort();
    }
    keys[k] = plugs++;
    struct device *device = &devices[keys[k]];
    atomic_store(&device->rate, 48000);
    char uid[] = "card 0";
    uid[5] = (char)('0' + k);
    const uint32_t channels = k == 2 ? 3 : 2;
    struct hub_device_info info = world_card(uid, k == 0);
    info.safety[HUB_OUTPUT] = WORLD_MARGIN + AUDIO_GRID;
    if (k == 2) {
        info.stream_count = 2;
        info.streams[1].way = HUB_OUTPUT;
        info.streams[1].channels = 1;
    }
    const struct engine_card card = {.format = {.encoding = AUDIO_FLOAT,
                                                .bytes = 4,
                                                .bits = 32,
                                                .interleaved = true,
                                                .channels = channels,
                                                .frame_bytes = 4 * channels,
                                                .rate = 48000},
                                     .ring = device->ring,
                                     .frames = CARD_FRAMES,
                                     .margin = WORLD_MARGIN,
                                     .pair = pair,
                                     .context = device};
    world_cards[k].id = control_plug(control, keys[k], &info, 48000, 0, &card);
    if (world_cards[k].id == 0) {
        abort();
    }
    world_cards[k].there = true;
    pthread_mutex_unlock(&lock);
}

void world_unplug(unsigned k)
{
    pthread_mutex_lock(&lock);
    control_unplug(control, keys[k]);
    world_cards[k].there = false;
    pthread_mutex_unlock(&lock);
}

// The engines turn themselves; only the control has to be.
void world_turn(unsigned k, uint64_t now)
{
    (void)now;
    if (k == 0) {
        pthread_mutex_lock(&lock);
        control_turn(control);
        pthread_mutex_unlock(&lock);
    }
}

// ---- what the framework asks for

bool service_ask(const void *question, size_t size, void *answer, size_t *answer_size)
{
    pthread_mutex_lock(&lock);
    *answer_size = control_answer(control, me, question, size, answer);
    pthread_mutex_unlock(&lock);
    return *answer_size > 0;
}

bool service_map(AudioObjectID device, size_t ring_size, void **ring,
                 const struct audio_clock_page **page)
{
    uint32_t key;
    size_t size;
    pthread_mutex_lock(&lock);
    const bool done = control_shared(control, me, device, &key, ring, &size) && size == ring_size;
    if (done) {
        *page = &pages[key];
        pthread_mutex_lock(&shared_lock);
        for (struct shared *one = all; one != NULL; one = one->next) {
            atomic_fetch_add(&one->users, one->memory == *ring);
        }
        pthread_mutex_unlock(&shared_lock);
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
    let_go(ring);
}
