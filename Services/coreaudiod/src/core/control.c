// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include "control.h"

#include <stdlib.h>
#include <string.h>

// A thread that does not take its orders within this time has been stopped by something else.
#define PATIENCE 1000u // pauses

struct stream {
    void *memory; // of the ring, NULL when it is not open
    struct audio_ring ring;
    bool playing;
};

// Memory that the thread of a card may still use.
struct waiting {
    struct waiting *next;
    uint32_t client;
    void *memory;
    size_t size;
    uint32_t order;
};

struct card {
    bool there;
    uint32_t key;
    struct engine *engine;
    struct engine_card given;
    struct audio_clock_page *page;
    bool running;
    uint32_t players;
    uint64_t idle; // since when nobody plays
    uint64_t starts[CONTROL_STARTS];
    struct waiting *waiting;
};

struct control {
    struct control_calls calls;
    struct hub hub;
    struct settings settings;
    bool started; // hub and cards agree, so that what changes is worth keeping
    bool mono;
    struct card cards[HUB_DEVICES];
    struct stream streams[HUB_DEVICES][HUB_CLIENTS];
    size_t ring_size[HUB_DEVICES];
};

static struct card *card_of(struct control *control, uint32_t key)
{
    for (uint32_t c = 0; c < HUB_DEVICES; c++) {
        if (control->cards[c].there && control->cards[c].key == key) {
            return &control->cards[c];
        }
    }
    return NULL;
}

static uint32_t place_of(const struct control *control, const struct card *card)
{
    return (uint32_t)(card - control->cards);
}

static uint64_t seconds(const struct control *control, double count)
{
    return (uint64_t)(count * control->calls.ticks_per_second);
}

// ---- orders

static void give(struct control *control, struct card *card, const struct engine_order *order)
{
    // The queue is longer than what one message can need, and the thread empties it at each wake.
    for (uint32_t tries = 0; !engine_give(card->engine, order) && tries < PATIENCE; tries++) {
        control->calls.wake(control->calls.context, card->key);
        control->calls.pause(control->calls.context);
    }
    control->calls.wake(control->calls.context, card->key);
}

// Until the thread has done everything that it was told.
static bool settle(struct control *control, const struct card *card)
{
    const uint32_t last = engine_last(card->engine);
    uint32_t tries = 0;
    while (!engine_done(card->engine, last) && tries++ < PATIENCE) {
        control->calls.pause(control->calls.context);
    }
    return engine_done(card->engine, last);
}

static void give_back(struct control *control, struct card *card, bool all)
{
    for (struct waiting **place = &card->waiting; *place != NULL;) {
        struct waiting *one = *place;
        if (!all && !engine_done(card->engine, one->order)) {
            place = &one->next;
            continue;
        }
        *place = one->next;
        control->calls.unshare(control->calls.context, one->client, card->key, one->memory,
                               one->size);
        free(one);
    }
}

// ---- starting and stopping a card

static bool start_card(struct control *control, struct card *card)
{
    if (!control->calls.start(control->calls.context, card->key)) {
        return false;
    }
    card->running = true;
    give(control, card, &(struct engine_order){.kind = ENGINE_RUN});
    return true;
}

static void stop_card(struct control *control, struct card *card)
{
    if (card->running) {
        // First the thread, so that it writes nothing into a ring that stands.
        give(control, card, &(struct engine_order){.kind = ENGINE_REST});
        settle(control, card);
        control->calls.stop(control->calls.context, card->key);
        card->running = false;
    }
}

// ---- what the hub wants

static void notice(void *context, uint32_t client, const struct audio_address *changed,
                   uint32_t count)
{
    struct control *control = context;
    _Alignas(8) uint8_t bytes[AUDIO_MESSAGE_MOST];
    const struct audio_message head = {.kind = AUDIO_MESSAGE_NOTICE,
                                       .value_size = count * (uint32_t)sizeof *changed};
    const size_t size = audio_message_write(bytes, &head, NULL, changed);
    control->calls.tell(control->calls.context, client, bytes, size);
}

static const struct hub_device *hub_device(const struct control *control, uint32_t key)
{
    for (uint32_t d = 0; d < HUB_DEVICES; d++) {
        if (control->hub.devices[d].there && control->hub.devices[d].key == key) {
            return &control->hub.devices[d];
        }
    }
    return NULL;
}

// The card stands while it changes. Programs hear a short gap, as the time of the card begins anew.
static bool change(struct control *control, uint32_t key, double rate, uint32_t format)
{
    struct card *card = card_of(control, key);
    const bool ran = card->running;
    stop_card(control, card);
    struct engine_card new = card->given;
    const bool done = control->calls.set(control->calls.context, key, rate, format, &new);
    if (done) {
        card->given = new;
        give(control, card, &(struct engine_order){.kind = ENGINE_CARD, .card = new});
    }
    if (ran) {
        start_card(control, card); // when it does not start, it stands still, and is looked after
    }
    return done;
}

static bool set_rate(void *context, uint32_t key, double rate)
{
    struct control *control = context;
    const bool done = change(control, key, rate, hub_device(control, key)->format);
    if (done) {
        hub_device_rate(&control->hub, key, rate);
    }
    return done;
}

static bool set_format(void *context, uint32_t key, uint32_t format)
{
    struct control *control = context;
    const bool done = change(control, key, hub_device(control, key)->rate, format);
    if (done) {
        hub_device_format(&control->hub, key, format);
    }
    return done;
}

static void set_gain(void *context, uint32_t key, float gain)
{
    struct control *control = context;
    give(control, card_of(control, key), &(struct engine_order){.kind = ENGINE_GAIN, .gain = gain});
}

static bool open_stream(void *context, uint32_t client, uint32_t key, uint32_t channels,
                        uint32_t frames)
{
    struct control *control = context;
    const uint32_t place = place_of(control, card_of(control, key));
    const size_t size = audio_ring_size(channels, frames);
    void *memory =
        size > 0 ? control->calls.share(control->calls.context, client, key, size) : NULL;
    if (memory == NULL) {
        return false;
    }
    control->ring_size[place] = size;
    control->streams[place][client] =
        (struct stream){.memory = memory, .ring = audio_ring_at(memory, channels, frames)};
    return true;
}

static void close_stream(void *context, uint32_t client, uint32_t key)
{
    struct control *control = context;
    struct card *card = card_of(control, key);
    const uint32_t place = place_of(control, card);
    struct stream *stream = &control->streams[place][client];
    struct waiting *new = malloc(sizeof *new);
    if (new != NULL) {
        *new = (struct waiting){.next = card->waiting,
                                .client = client,
                                .memory = stream->memory,
                                .size = control->ring_size[place],
                                .order = engine_last(card->engine)};
        card->waiting = new;
    }
    else if (settle(control, card)) {
        control->calls.unshare(control->calls.context, client, key, stream->memory,
                               control->ring_size[place]);
    }
    *stream = (struct stream){0};
}

static bool start_stream(void *context, uint32_t client, uint32_t key, uint32_t frames)
{
    struct control *control = context;
    struct card *card = card_of(control, key);
    struct stream *stream = &control->streams[place_of(control, card)][client];
    if (stream->playing) {
        give(control, card,
             &(struct engine_order){.kind = ENGINE_CYCLE, .stream = client, .cycle = frames});
        return true;
    }
    if (!card->running && !start_card(control, card)) {
        return false;
    }
    stream->playing = true;
    card->players++;
    give(control, card,
         &(struct engine_order){.kind = ENGINE_PLAY,
                                .stream = client,
                                .cycle = frames,
                                .yes = control->hub.clients[client].trusted,
                                .ring = stream->ring});
    return true;
}

static void stop_stream(void *context, uint32_t client, uint32_t key)
{
    struct control *control = context;
    struct card *card = card_of(control, key);
    struct stream *stream = &control->streams[place_of(control, card)][client];
    give(control, card, &(struct engine_order){.kind = ENGINE_LEAVE, .stream = client});
    stream->playing = false;
    card->players--;
    card->idle = control->calls.now(control->calls.context);
}

static void keep(void *context)
{
    struct control *control = context;
    if (!control->started) {
        return;
    }
    struct hub *hub = &control->hub;
    if (control->mono != hub->mono) {
        control->mono = hub->mono;
        for (uint32_t c = 0; c < HUB_DEVICES; c++) {
            if (control->cards[c].there) {
                give(control, &control->cards[c],
                     &(struct engine_order){.kind = ENGINE_MONO, .yes = hub->mono});
            }
        }
    }
    _Static_assert(HUB_TEXT == SETTINGS_TEXT, "the same UIDs");
    memcpy(control->settings.wished, hub->wished, sizeof hub->wished);
    control->settings.mono = hub->mono;
    for (uint32_t d = HUB_DEVICES; d-- > 0;) {
        const struct hub_device *device = &hub->devices[d];
        if (device->there) {
            struct settings_device one = {.rate = device->rate,
                                          .format = device->format,
                                          .volume = device->scalar,
                                          .mute = device->mute};
            memcpy(one.uid, device->info.uid, sizeof one.uid);
            settings_keep(&control->settings, &one);
        }
    }
    char text[SETTINGS_MOST];
    const size_t size = settings_write(&control->settings, text);
    control->calls.save(control->calls.context, text, size);
}

// ---- the whole

struct control *control_make(const struct control_calls *calls, const char *settings, size_t size)
{
    struct control *new = calloc(1, sizeof *new);
    if (new == NULL) {
        return NULL;
    }
    new->calls = *calls;
    const struct hub_calls hub = {new,         notice,       set_rate,     set_format,  set_gain,
                                  open_stream, close_stream, start_stream, stop_stream, keep};
    hub_init(&new->hub, &hub);
    if (settings_read(&new->settings, settings, size)) {
        memcpy(new->hub.wished, new->settings.wished, sizeof new->hub.wished);
        new->hub.mono = new->mono = new->settings.mono;
    }
    new->started = true;
    return new;
}

static void drop_card(struct control *control, struct card *card)
{
    const uint32_t key = card->key;
    hub_device_remove(&control->hub, key); // and everybody's streams are closed
    stop_card(control, card);
    give(control, card, &(struct engine_order){.kind = ENGINE_END});
    // A thread that does not end keeps its memory. Everything else goes on without it.
    uint32_t tries = 0;
    while (!atomic_load_explicit(&card->engine->over, memory_order_acquire) && tries++ < PATIENCE) {
        control->calls.pause(control->calls.context);
    }
    if (atomic_load_explicit(&card->engine->over, memory_order_acquire)) {
        give_back(control, card, true);
        control->calls.unpage(control->calls.context, key, card->page);
        free(card->engine);
    }
    *card = (struct card){0};
}

void control_end(struct control *control)
{
    control->started = false;
    for (uint32_t c = 0; c < HUB_DEVICES; c++) {
        if (control->cards[c].there) {
            drop_card(control, &control->cards[c]);
        }
    }
    free(control);
}

// A rate and a format that were kept, when the card has them still.
static void restore(struct control *control, uint32_t key, const struct hub_device_info *info,
                    double *rate, uint32_t *format, struct engine_card *card)
{
    const struct settings_device *kept = settings_find(&control->settings, info->uid);
    if (kept == NULL || kept->format >= info->format_count ||
        (kept->rate == *rate && kept->format == *format)) {
        return;
    }
    for (uint32_t r = 0; r < info->rate_count; r++) {
        if (info->rates[r] == kept->rate &&
            control->calls.set(control->calls.context, key, kept->rate, kept->format, card)) {
            *rate = kept->rate;
            *format = kept->format;
            return;
        }
    }
}

AudioObjectID control_plug(struct control *control, uint32_t key,
                           const struct hub_device_info *info, double rate, uint32_t format,
                           const struct engine_card *given)
{
    struct card *card = NULL;
    for (uint32_t c = HUB_DEVICES; c-- > 0;) {
        card = control->cards[c].there ? card : &control->cards[c];
    }
    if (card == NULL || card_of(control, key) != NULL || strnlen(info->uid, HUB_TEXT) == HUB_TEXT) {
        return kAudioObjectUnknown;
    }
    *card = (struct card){.key = key, .given = *given};
    restore(control, key, info, &rate, &format, &card->given);
    const struct settings_device *kept = settings_find(&control->settings, info->uid);
    card->engine = calloc(1, sizeof *card->engine);
    card->page = control->calls.page(control->calls.context, key);
    if (card->engine == NULL || card->page == NULL ||
        !engine_init(card->engine, &card->given, card->page, control->calls.ticks_per_second, 1) ||
        !control->calls.thread(control->calls.context, key, card->engine)) {
        free(card->engine);
        if (card->page != NULL) {
            control->calls.unpage(control->calls.context, key, card->page);
        }
        *card = (struct card){0};
        return kAudioObjectUnknown;
    }
    card->there = true;
    const AudioObjectID id = hub_device_add(&control->hub, key, info, rate, format);
    if (id == kAudioObjectUnknown) {
        drop_card(control, card);
        return id;
    }
    give(control, card, &(struct engine_order){.kind = ENGINE_MONO, .yes = control->mono});
    if (kept != NULL && info->volume) {
        hub_device_volume(&control->hub, key, kept->volume, kept->mute);
    }
    return id;
}

void control_unplug(struct control *control, uint32_t key)
{
    struct card *card = card_of(control, key);
    if (card != NULL) {
        drop_card(control, card);
    }
}

uint32_t control_join(struct control *control, int32_t pid, bool trusted)
{
    return hub_client_add(&control->hub, pid, trusted);
}

void control_trust(struct control *control, uint32_t client, bool trusted)
{
    if (control->hub.clients[client].trusted == trusted) {
        return;
    }
    hub_client_trust(&control->hub, client, trusted);
    for (uint32_t c = 0; c < HUB_DEVICES; c++) {
        if (control->cards[c].there && control->streams[c][client].playing) {
            give(control, &control->cards[c],
                 &(struct engine_order){.kind = ENGINE_AUDIBLE, .stream = client, .yes = trusted});
        }
    }
}

void control_leave(struct control *control, uint32_t client)
{
    hub_client_remove(&control->hub, client);
}

size_t control_answer(struct control *control, uint32_t client, const void *question, size_t size,
                      void *answer)
{
    return hub_answer(&control->hub, client, question, size, answer);
}

bool control_shared(const struct control *control, uint32_t client, AudioObjectID device,
                    uint32_t *key, void **ring, size_t *size)
{
    for (uint32_t c = 0; c < HUB_DEVICES; c++) {
        const struct card *card = &control->cards[c];
        if (card->there && control->streams[c][client].memory != NULL &&
            hub_device(control, card->key)->id == device) {
            *key = card->key;
            *ring = control->streams[c][client].memory;
            *size = control->ring_size[c];
            return true;
        }
    }
    return false;
}

// A card that should move and does not. True when it was given up.
static bool look_after(struct control *control, struct card *card, uint64_t now)
{
    if (!atomic_load_explicit(&card->engine->still, memory_order_relaxed)) {
        return false;
    }
    const uint64_t oldest = card->starts[CONTROL_STARTS - 1];
    if (oldest != 0 && now - oldest < seconds(control, CONTROL_SPAN)) {
        const uint32_t key = card->key;
        drop_card(control, card);
        control->calls.lost(control->calls.context, key);
        return true;
    }
    memmove(&card->starts[1], &card->starts[0], sizeof card->starts - sizeof card->starts[0]);
    card->starts[0] = now;
    stop_card(control, card);
    start_card(control, card);
    settle(control, card); // and it does not count as still any more
    return false;
}

uint64_t control_turn(struct control *control)
{
    const uint64_t now = control->calls.now(control->calls.context);
    uint64_t next = UINT64_MAX;
    for (uint32_t c = 0; c < HUB_DEVICES; c++) {
        struct card *card = &control->cards[c];
        if (!card->there) {
            continue;
        }
        give_back(control, card, false);
        if (card->waiting != NULL) {
            const uint64_t soon = now + seconds(control, 0.1);
            next = soon < next ? soon : next;
        }
        if (card->running && card->players == 0) {
            const uint64_t end = card->idle + seconds(control, CONTROL_LINGER);
            if (now >= end) {
                stop_card(control, card);
            }
            else {
                next = end < next ? end : next;
            }
        }
        if (card->players > 0) {
            if (!card->running && !start_card(control, card)) {
                atomic_store_explicit(&card->engine->still, true, memory_order_relaxed);
            }
            if (look_after(control, card, now)) {
                continue;
            }
            hub_device_actual_rate(&control->hub, card->key, engine_rate(card->engine));
            const uint64_t soon = now + seconds(control, ENGINE_STILL / 2);
            next = soon < next ? soon : next;
        }
    }
    return next;
}
