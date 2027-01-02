// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The world around the service's hub, for its suite and its fuzzer: cards that do what they are
// told, and a note of everything that programs hear.

#ifndef WORLD_H
#define WORLD_H

#include <CoreAudio/AudioHardware.h>
#include <CoreAudio/AudioHardwareDeprecated.h>
#include <string.h>

#include "hub.h"

struct world {
    struct hub hub;
    unsigned heard[HUB_CLIENTS];
    struct audio_address last[HUB_CLIENTS][64]; // of them, round and round
    bool open[HUB_CLIENTS][HUB_DEVICES];        // by the key of the device
    bool running[HUB_CLIENTS][HUB_DEVICES];
    uint32_t frames[HUB_CLIENTS][HUB_DEVICES];
    float gain[HUB_DEVICES];
    unsigned saved;
    bool refuse;    // the next thing that can be refused
    unsigned wrong; // calls that make no sense
};

static void world_notice(void *context, uint32_t client, const struct audio_address *changed,
                         uint32_t count)
{
    struct world *world = context;
    world->wrong += !world->hub.clients[client].there || count == 0;
    for (uint32_t i = 0; i < count; i++) {
        world->last[client][world->heard[client]++ % 64] = changed[i];
    }
}

static bool world_set_rate(void *context, uint32_t key, double rate)
{
    struct world *world = context;
    if (world->refuse) {
        return false;
    }
    hub_device_rate(&world->hub, key, rate);
    return true;
}

static bool world_set_format(void *context, uint32_t key, uint32_t format)
{
    struct world *world = context;
    if (world->refuse) {
        return false;
    }
    hub_device_format(&world->hub, key, format);
    return true;
}

static void world_set_gain(void *context, uint32_t key, float gain)
{
    struct world *world = context;
    world->gain[key] = gain;
    world->wrong += !(gain >= 0 && gain <= 1);
}

static bool world_open(void *context, uint32_t client, uint32_t key, uint32_t channels,
                       uint32_t frames)
{
    struct world *world = context;
    world->wrong += world->open[client][key] || channels == 0 || frames != HUB_RING_FRAMES;
    world->open[client][key] = !world->refuse;
    return !world->refuse;
}

static void world_close(void *context, uint32_t client, uint32_t key)
{
    struct world *world = context;
    world->wrong += !world->open[client][key] || world->running[client][key];
    world->open[client][key] = false;
}

static bool world_start(void *context, uint32_t client, uint32_t key, uint32_t frames)
{
    struct world *world = context;
    world->wrong +=
        !world->open[client][key] || frames < HUB_LEAST_FRAMES || frames > HUB_MOST_FRAMES;
    if (world->refuse && !world->running[client][key]) {
        return false;
    }
    world->running[client][key] = true;
    world->frames[client][key] = frames;
    return true;
}

static void world_stop(void *context, uint32_t client, uint32_t key)
{
    struct world *world = context;
    world->wrong += !world->running[client][key];
    world->running[client][key] = false;
}

static void world_settings(void *context)
{
    ((struct world *)context)->saved++;
}

static inline void world_init(struct world *world)
{
    memset(world, 0, sizeof *world);
    const struct hub_calls calls = {world,          world_notice,  world_set_rate, world_set_format,
                                    world_set_gain, world_open,    world_close,    world_start,
                                    world_stop,     world_settings};
    hub_init(&world->hub, &calls);
}

// A card with a stereo output, and one input as well when it is asked for.
static inline struct hub_device_info world_card(const char *uid, bool input)
{
    struct hub_device_info info = {.transport = kAudioDeviceTransportTypePCI,
                                   .latency = {24, 30},
                                   .safety = {80, 64},
                                   .stream_count = input ? 2 : 1,
                                   .streams = {{HUB_OUTPUT, 2, kAudioStreamTerminalTypeSpeaker},
                                               {HUB_INPUT, 1, kAudioStreamTerminalTypeMicrophone}},
                                   .rate_count = 3,
                                   .rates = {44100, 48000, 96000},
                                   .format_count = 2,
                                   .volume = true,
                                   .lowest = -64};
    const AudioFormatFlags flags = kAudioFormatFlagIsSignedInteger | kAudioFormatFlagIsPacked;
    info.formats[0] =
        (AudioStreamBasicDescription){0, kAudioFormatLinearPCM, flags, 4, 1, 4, 2, 16, 0};
    info.formats[1] = (AudioStreamBasicDescription){0,
                                                    kAudioFormatLinearPCM,
                                                    kAudioFormatFlagIsSignedInteger |
                                                        kAudioFormatFlagIsAlignedHigh,
                                                    8,
                                                    1,
                                                    8,
                                                    2,
                                                    24,
                                                    0};
    strncpy(info.uid, uid, sizeof info.uid - 1);
    strcpy(info.model_uid, "model");
    strcpy(info.name, "Lautsprecher \xc3\xa4");
    strcpy(info.maker, "Nobody");
    return info;
}

#endif
