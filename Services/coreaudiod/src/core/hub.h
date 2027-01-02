// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// What the service knows: the devices with their streams and controls, the programs that are
// connected, and who may do what. It answers the messages of programs, and asks the world outside
// through a table of functions. It takes no memory, reads no clock and never waits.

#ifndef HUB_H
#define HUB_H

#include <CoreAudio/AudioHardwareBase.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "audio_message.h"

#define HUB_DEVICES 32u
#define HUB_STREAMS 8u // of a device
#define HUB_RATES 16u
#define HUB_FORMATS 8u
#define HUB_CLIENTS 256u
#define HUB_GONE 64u
#define HUB_TEXT 128u // bytes, with the 0
#define HUB_LEAST_FRAMES 32u
#define HUB_MOST_FRAMES 4096u
#define HUB_USUAL_FRAMES 512u
#define HUB_RING_FRAMES 16384u // of a program's ring

enum { HUB_OUTPUT, HUB_INPUT }; // which way

// What a driver says of its card.
struct hub_device_info {
    char uid[HUB_TEXT]; // UTF-8, as all of them
    char model_uid[HUB_TEXT];
    char name[HUB_TEXT];
    char maker[HUB_TEXT];
    uint32_t transport; // kAudioDeviceTransportType...
    uint32_t latency[2];
    uint32_t safety[2]; // frames that the service needs are in the one of output
    uint32_t stream_count;
    struct {
        uint32_t way;
        uint32_t channels;
        uint32_t terminal; // kAudioStreamTerminalType...
    } streams[HUB_STREAMS];
    uint32_t rate_count;
    double rates[HUB_RATES];
    uint32_t format_count; // that the card plays; their rates and channels do not count
    AudioStreamBasicDescription formats[HUB_FORMATS];
    bool hidden;
    bool volume;  // it has one, of the card or of ours
    float lowest; // of that, in decibels
};

struct hub_device {
    bool there;
    uint32_t key;     // what the world outside calls it
    uint64_t turn;    // devices are counted as they come
    AudioObjectID id; // its streams follow, then the volume, then the mute
    struct hub_device_info info;
    double rate;
    double actual_rate;
    uint32_t format;
    float scalar;
    bool mute;
    uint32_t hog;     // the program that has it for itself, + 1
    uint32_t running; // programs
};

struct hub_client {
    bool there;
    bool trusted; // the user at the screen, root and system accounts (ADR-1244)
    bool hello;
    int32_t pid;
    uint32_t frames[HUB_DEVICES]; // the size of its buffer; 0: the usual one
    bool open[HUB_DEVICES];
    bool running[HUB_DEVICES];
};

// The world outside. Those that give a bool may say no, and then nothing has changed.
struct hub_calls {
    void *context;
    // The program is told: `count` properties may have other values. Several calls may become one.
    void (*notice)(void *context, uint32_t client, const struct audio_address *changed,
                   uint32_t count);
    // When the card has the new rate or format, hub_device_rate and hub_device_format are called.
    bool (*set_rate)(void *context, uint32_t device_key, double rate);
    bool (*set_format)(void *context, uint32_t device_key, uint32_t format);
    void (*set_gain)(void *context, uint32_t device_key,
                     float gain); // what samples are multiplied by
    bool (*open)(void *context, uint32_t client, uint32_t device_key, uint32_t channels,
                 uint32_t frames);
    void (*close)(void *context, uint32_t client, uint32_t device_key);
    bool (*start)(void *context, uint32_t client, uint32_t device_key, uint32_t frames);
    void (*stop)(void *context, uint32_t client, uint32_t device_key);
    void (*settings)(void *context); // something changed that should be kept
};

struct hub {
    struct hub_calls calls;
    struct hub_device devices[HUB_DEVICES];
    struct hub_client clients[HUB_CLIENTS];
    AudioObjectID gone[HUB_GONE]; // the last ones, not used again
    uint32_t gone_count;
    uint64_t turns;
    char wished[3][HUB_TEXT]; // the UIDs of what the user chose: output, input, system sounds
    AudioObjectID defaults[3];
    bool mono;
};

void hub_init(struct hub *hub, const struct hub_calls *calls);

// 0 when there are too many, or the driver says what cannot be.
AudioObjectID hub_device_add(struct hub *hub, uint32_t key, const struct hub_device_info *info,
                             double rate, uint32_t format);
void hub_device_remove(struct hub *hub, uint32_t key);
void hub_device_rate(struct hub *hub, uint32_t key, double rate);
void hub_device_format(struct hub *hub, uint32_t key, uint32_t format);
// What was kept of it. It is not news that has to be kept again.
void hub_device_volume(struct hub *hub, uint32_t key, float scalar, bool mute);
// What the clock measured. Nobody is told, as it is never the same twice.
void hub_device_actual_rate(struct hub *hub, uint32_t key, double rate);

// The number of the program, or HUB_CLIENTS when there are too many.
uint32_t hub_client_add(struct hub *hub, int32_t pid, bool trusted);
void hub_client_trust(struct hub *hub, uint32_t client, bool trusted);
void hub_client_remove(struct hub *hub, uint32_t client);

// Answers a message. `answer` has room for AUDIO_MESSAGE_MOST. 0: it was not a question, and who
// sends such a thing is to be let go.
size_t hub_answer(struct hub *hub, uint32_t client, const void *question, size_t size,
                  void *answer);

// What samples are multiplied by for a volume from 0 to 1. At 0 nothing is heard.
float hub_gain(const struct hub_device *device);

#endif
