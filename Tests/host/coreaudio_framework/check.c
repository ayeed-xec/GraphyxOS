// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// CoreAudio.framework against the service's core in the same process, on a clock that the suite
// turns. No thread runs: the suite does what the threads of the framework would do, when they
// would.

#include <Block.h>
#include <CoreAudio/CoreAudio.h>
#include <CoreFoundation/CFRunLoop.h>
#include <CoreFoundation/CFString.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../coreaudio/world.h"
#include "io.h"
#include "listeners.h"
#include "system.h"

static unsigned long checks, failures;

#define CHECK(condition, ...)                                                                      \
    do {                                                                                           \
        checks++;                                                                                  \
        if (!(condition)) {                                                                        \
            failures++;                                                                            \
            printf("line %d: ", __LINE__);                                                         \
            printf(__VA_ARGS__);                                                                   \
            printf("\n");                                                                          \
        }                                                                                          \
    } while (0)
#define OK(call) CHECK((call) == kAudioHardwareNoError, "%s", #call)
#define IS(call, error)                                                                            \
    do {                                                                                           \
        const OSStatus got_ = (call);                                                              \
        CHECK(got_ == (error), "%s gives %d", #call, (int)got_);                                   \
    } while (0)

// ---- the system

static uint64_t now = 1000000000;

uint64_t system_now(void)
{
    return now;
}
double system_ticks_per_second(void)
{
    return 1e9;
}
void system_wait_until(uint64_t ticks)
{
    (void)ticks;
    abort(); // only threads wait
}

static unsigned events, signals[64];
bool system_event_init(struct system_event *event)
{
    event->handle = ++events;
    return events < 64;
}
void system_event_signal(struct system_event *event)
{
    signals[event->handle]++;
}
void system_event_wait(struct system_event *event)
{
    if (signals[event->handle] == 0) {
        printf("a wait without an end\n");
        abort();
    }
    signals[event->handle]--;
}

static struct {
    void (*body)(void *);
    void *context;
    bool ended;
} threads[16];
static unsigned thread_count;
static uint64_t this_thread = 1;
static uint64_t period;
bool system_thread(const char *name, void (*body)(void *context), void *context)
{
    (void)name;
    threads[thread_count].body = body;
    threads[thread_count++].context = context;
    return true;
}
uint64_t system_this_thread(void)
{
    return this_thread;
}
bool system_same_thread(uint64_t thread)
{
    return thread == this_thread;
}
void system_real_time(uint64_t ticks)
{
    period = ticks;
}

// The body of a device's thread that is told to end runs to its end.
static void end_threads(void)
{
    for (unsigned t = 1; t < thread_count; t++) { // the first tells of changes, and never ends
        if (!threads[t].ended && !world_cards[t - 1].there) {
            threads[t].body(threads[t].context);
            threads[t].ended = true;
        }
    }
}

// Turns the clock until a card has played this frame.
static void run(unsigned k, uint64_t frame)
{
    const uint64_t end = audio_line_ticks(&world_cards[k].line, (double)frame);
    while (now < end) {
        uint64_t next = end;
        for (unsigned c = 0; c < CARDS; c++) {
            struct card *card = &world_cards[c];
            if (!card->there) {
                continue;
            }
            struct io_device *device = io_device(card->id);
            if (device != NULL) {
                this_thread = 100 + c;
                const uint64_t wake = io_turn(device, now);
                this_thread = 1;
                next = wake < next ? wake : next;
            }
            if (card->line.running) {
                world_turn(c, now);
                next = card->service < next ? card->service : next;
            }
        }
        now = next > now ? next : now + 1;
    }
    for (unsigned c = 0; c < CARDS; c++) {
        world_turn(c, now);
    }
}

static uint64_t played(unsigned k)
{
    return world_cards[k].played;
}

// ---- properties

static const AudioObjectPropertyScope global = kAudioObjectPropertyScopeGlobal;
static const AudioObjectPropertyScope output = kAudioObjectPropertyScopeOutput;
static const AudioObjectPropertyScope input = kAudioObjectPropertyScopeInput;

static AudioObjectPropertyAddress at(AudioObjectPropertySelector selector,
                                     AudioObjectPropertyScope scope)
{
    return (AudioObjectPropertyAddress){selector, scope, kAudioObjectPropertyElementMain};
}

static OSStatus get(AudioObjectID object, AudioObjectPropertySelector selector,
                    AudioObjectPropertyScope scope, UInt32 *size, void *value)
{
    const AudioObjectPropertyAddress address = at(selector, scope);
    return AudioObjectGetPropertyData(object, &address, 0, NULL, size, value);
}

static UInt32 number(AudioObjectID object, AudioObjectPropertySelector selector,
                     AudioObjectPropertyScope scope)
{
    UInt32 value = 0xdeadbeef, size = sizeof value;
    OK(get(object, selector, scope, &size, &value));
    CHECK(size == sizeof value, "a number has %u bytes", (unsigned)size);
    return value;
}

static OSStatus set_number(AudioObjectID object, AudioObjectPropertySelector selector,
                           AudioObjectPropertyScope scope, UInt32 value)
{
    const AudioObjectPropertyAddress address = at(selector, scope);
    return AudioObjectSetPropertyData(object, &address, 0, NULL, sizeof value, &value);
}

static bool is_text(AudioObjectID object, AudioObjectPropertySelector selector, const char *wanted)
{
    CFStringRef string = NULL;
    UInt32 size = sizeof string;
    if (get(object, selector, global, &size, &string) != kAudioHardwareNoError ||
        size != sizeof string) {
        return false;
    }
    char bytes[200];
    const bool same = CFStringGetCString(string, bytes, sizeof bytes, kCFStringEncodingUTF8) &&
                      strcmp(bytes, wanted) == 0;
    CFRelease(string);
    return same;
}

static void check_no_service(void)
{
    world_off = true;
    AudioObjectPropertyAddress devices = at(kAudioHardwarePropertyDevices, global);
    UInt32 size = 0;
    IS(AudioObjectGetPropertyDataSize(kAudioObjectSystemObject, &devices, 0, NULL, &size),
       kAudioHardwareNotRunningError);
    IS(AudioDeviceStart(2, NULL), kAudioHardwareNotRunningError);
    CHECK(!AudioObjectHasProperty(kAudioObjectSystemObject, &devices), "no service, no devices");
    world_off = false;
    CHECK(AudioObjectHasProperty(kAudioObjectSystemObject, &devices), "and then it is there");
}

static void check_properties(void)
{
    const AudioObjectID system = kAudioObjectSystemObject, card = world_cards[0].id;
    AudioObjectPropertyAddress address = at(kAudioHardwarePropertyDevices, global);
    UInt32 size = 0;
    AudioObjectID list[4];
    OK(AudioObjectGetPropertyDataSize(system, &address, 0, NULL, &size));
    CHECK(size == CARDS * sizeof *list, "%u bytes of devices", (unsigned)size);
    size = sizeof list;
    OK(AudioObjectGetPropertyData(system, &address, 0, NULL, &size, list));
    CHECK(size == CARDS * sizeof *list && list[0] == card && list[2] == world_cards[2].id, "them");
    CHECK(number(system, kAudioHardwarePropertyDefaultOutputDevice, global) == card, "the default");

    CHECK(is_text(card, kAudioObjectPropertyName, "Lautsprecher \xc3\xa4"), "its name");
    CHECK(is_text(card, kAudioDevicePropertyDeviceUID, "card 0"), "its UID");
    char old[32];
    size = sizeof old;
    OK(get(card, kAudioDevicePropertyDeviceManufacturer, global, &size, old));
    CHECK(size == 7 && strcmp(old, "Nobody") == 0, "as bytes");
    size = 6;
    IS(get(card, kAudioDevicePropertyDeviceManufacturer, global, &size, old),
       kAudioHardwareBadPropertySizeError);
    address = at(kAudioDevicePropertyDeviceManufacturer, global);
    OK(AudioObjectGetPropertyDataSize(card, &address, 0, NULL, &size));
    CHECK(size == 7, "%u bytes", (unsigned)size);
    address = at(kAudioObjectPropertyName, global);
    OK(AudioObjectGetPropertyDataSize(card, &address, 0, NULL, &size));
    CHECK(size == sizeof(CFStringRef), "a string is a pointer");
    size = 4;
    IS(get(card, kAudioObjectPropertyName, global, &size, old), kAudioHardwareBadPropertySizeError);

    // From a UID to the device, in both ways.
    CFStringRef uid =
        CFStringCreateWithBytes(NULL, (const UInt8 *)"card 1", 6, kCFStringEncodingUTF8, false);
    AudioObjectID found = 0;
    address = at(kAudioHardwarePropertyTranslateUIDToDevice, global);
    OK(AudioObjectGetPropertyDataSize(system, &address, sizeof uid, &uid, &size));
    CHECK(size == sizeof found, "an object's size");
    OK(AudioObjectGetPropertyData(system, &address, sizeof uid, &uid, &size, &found));
    CHECK(found == world_cards[1].id, "by its UID");
    IS(AudioObjectGetPropertyData(system, &address, 6, "card 1", &size, &found),
       kAudioHardwareBadPropertySizeError);
    found = 0;
    AudioValueTranslation translation = {&uid, sizeof uid, &found, sizeof found};
    size = sizeof translation;
    OK(AudioHardwareGetProperty(kAudioHardwarePropertyDeviceForUID, &size, &translation));
    CHECK(found == world_cards[1].id, "the old way");
    CFRelease(uid);

    // Buffers.
    address = at(kAudioDevicePropertyStreamConfiguration, output);
    OK(AudioObjectGetPropertyDataSize(world_cards[2].id, &address, 0, NULL, &size));
    CHECK(size == offsetof(AudioBufferList, mBuffers) + 2 * sizeof(AudioBuffer), "two buffers");
    union {
        AudioBufferList list;
        char bytes[sizeof(AudioBufferList) + sizeof(AudioBuffer)];
    } buffers;
    OK(AudioObjectGetPropertyData(world_cards[2].id, &address, 0, NULL, &size, &buffers));
    CHECK(buffers.list.mNumberBuffers == 2 && buffers.list.mBuffers[0].mNumberChannels == 2 &&
              buffers.list.mBuffers[1].mNumberChannels == 1 &&
              buffers.list.mBuffers[0].mDataByteSize == 4096 &&
              buffers.list.mBuffers[0].mData == NULL,
          "how its streams are");
    size -= 1;
    IS(AudioObjectGetPropertyData(world_cards[2].id, &address, 0, NULL, &size, &buffers),
       kAudioHardwareBadPropertySizeError);
    address.mScope = input;
    OK(AudioObjectGetPropertyDataSize(world_cards[2].id, &address, 0, NULL, &size));
    CHECK(size == offsetof(AudioBufferList, mBuffers), "no buffers");

    CHECK(number(card, kAudioDevicePropertyBufferSize, output) == 4096, "512 frames in bytes");
    OK(set_number(card, kAudioDevicePropertyBufferSize, output, 2048));
    CHECK(number(card, kAudioDevicePropertyBufferFrameSize, global) == 256, "and back");
    OK(set_number(card, kAudioDevicePropertyBufferFrameSize, global, 512));
    AudioValueRange range = {0, 0};
    size = sizeof range;
    OK(get(card, kAudioDevicePropertyBufferSizeRange, output, &size, &range));
    CHECK(range.mMinimum == 256 && range.mMaximum == 32768, "the range");

    // The value to convert comes in the place of the answer.
    Float32 value = 0;
    size = sizeof value;
    OK(get(card, kAudioDevicePropertyVolumeScalarToDecibels, output, &size, &value));
    CHECK(value == -64, "%g dB", (double)value);
    OK(get(card, kAudioDevicePropertyVolumeDecibelsToScalar, output, &size, &value));
    CHECK(value == 0, "%g", (double)value);

    // Those of the program.
    CHECK(number(system, kAudioHardwarePropertyProcessIsMain, global) == 1, "one process");
    CHECK(number(system, kAudioHardwarePropertyIsInitingOrExiting, global) == 0, "neither");
    OK(set_number(system, kAudioHardwarePropertyPowerHint, global, 1));
    CHECK(number(system, kAudioHardwarePropertyPowerHint, global) == 1, "kept");
    CHECK(number(system, kAudioHardwarePropertySleepingIsAllowed, global) == 1, "the first value");
    IS(set_number(system, kAudioHardwarePropertyProcessIsMain, global, 0),
       kAudioHardwareIllegalOperationError);
    const void *loop = &size;
    size = sizeof loop;
    OK(AudioHardwareGetProperty(kAudioHardwarePropertyRunLoop, &size, &loop));
    CHECK(loop == NULL, "our own thread");

    // What cannot be.
    Boolean settable = true;
    address = at(kAudioDevicePropertyLatency, output);
    OK(AudioObjectIsPropertySettable(card, &address, &settable));
    CHECK(!settable, "the card has its latency");
    address = at(kAudioDevicePropertyNominalSampleRate, global);
    OK(AudioObjectIsPropertySettable(card, &address, &settable));
    CHECK(settable, "its rate can be set");
    address = at('none', global);
    CHECK(!AudioObjectHasProperty(card, &address), "no such property");
    IS(AudioObjectGetPropertyDataSize(card, &address, 0, NULL, &size),
       kAudioHardwareUnknownPropertyError);
    CHECK(!AudioObjectHasProperty(9999, &address), "no such object");
    address = at(kAudioDevicePropertyBufferSize, output);
    CHECK(!AudioObjectHasProperty(9999, &address) && AudioObjectHasProperty(card, &address) &&
              !AudioObjectHasProperty(world_cards[0].id + 1, &address),
          "only a device has buffers");
    IS(get(9999, kAudioDevicePropertyLatency, output, &size, &value), kAudioHardwareBadObjectError);
    size = 2;
    IS(get(card, kAudioDevicePropertyLatency, output, &size, &value),
       kAudioHardwareBadPropertySizeError);
    IS(AudioObjectGetPropertyData(card, NULL, 0, NULL, &size, &value),
       kAudioHardwareIllegalOperationError);
    IS(AudioObjectSetPropertyData(card, &address, 0, NULL, 3, &value),
       kAudioHardwareBadPropertySizeError);
    AudioObjectID none = 5;
    IS(AudioHardwareCreateAggregateDevice(NULL, &none), kAudioHardwareUnsupportedOperationError);
    CHECK(none == kAudioObjectUnknown, "nothing was made");

    // The names from before.
    Boolean writable;
    OK(AudioDeviceGetPropertyInfo(card, 0, false, kAudioDevicePropertyVolumeScalar, &size,
                                  &writable));
    CHECK(size == 4 && writable, "the volume");
    size = sizeof value;
    OK(AudioDeviceGetProperty(card, 0, false, kAudioDevicePropertyVolumeScalar, &size, &value));
    CHECK(value == 1, "full");
    AudioStreamBasicDescription format;
    size = sizeof format;
    OK(AudioStreamGetProperty(card + 1, 0, kAudioStreamPropertyVirtualFormat, &size, &format));
    CHECK(format.mSampleRate == 48000 && format.mChannelsPerFrame == 2, "a stream's format");
}

// ---- callbacks

struct player {
    AudioDeviceIOProcID id;
    AudioObjectID device;
    unsigned calls;
    uint64_t first, last; // frames of its output
    uint32_t frames;
    float factor;
    unsigned wrong;
    uint64_t work;      // ticks
    unsigned stop_at;   // the call in which it stops itself, 0: never
    bool destroys;      // and gives itself up
    unsigned no_stream; // streams without data
};

static float value_at(uint64_t frame, uint32_t channel)
{
    return (float)((int32_t)((frame * 2654435761u + channel * 7919u) % 4096) - 2048) * 0x1p-13f;
}

static OSStatus play(AudioObjectID device, const AudioTimeStamp *is, const AudioBufferList *in,
                     const AudioTimeStamp *in_time, AudioBufferList *out,
                     const AudioTimeStamp *when, void *data)
{
    struct player *me = data;
    const struct card *card = NULL;
    for (unsigned k = 0; k < CARDS; k++) {
        card = world_cards[k].id == device ? &world_cards[k] : card;
    }
    const uint64_t frame = (uint64_t)when->mSampleTime;
    const UInt32 flags = kAudioTimeStampSampleHostTimeValid | kAudioTimeStampRateScalarValid;
    me->frames = out->mBuffers[0].mDataByteSize / 4 / out->mBuffers[0].mNumberChannels;
    me->wrong += device != me->device || card == NULL || is->mFlags != flags ||
                 when->mFlags != flags || in_time->mFlags != 0 || is->mHostTime != now;
    me->wrong += when->mHostTime != audio_line_ticks(&card->line, when->mSampleTime) ||
                 fabs(when->mRateScalar - 1.0001) > 1e-9 || when->mHostTime <= is->mHostTime;
    me->wrong += in->mNumberBuffers != (card == &world_cards[0]);
    for (UInt32 b = 0; b < in->mNumberBuffers; b++) {
        me->wrong += in->mBuffers[b].mData != NULL || in->mBuffers[b].mDataByteSize != 0;
    }
    me->first = me->calls == 0 ? frame : me->first;
    me->wrong += me->calls > 0 && frame < me->last + me->frames;
    me->last = frame;
    me->calls++;
    uint32_t first = 0;
    for (UInt32 b = 0; b < out->mNumberBuffers; b++) {
        const AudioBuffer *buffer = &out->mBuffers[b];
        float *samples = buffer->mData;
        me->no_stream += samples == NULL;
        for (uint32_t i = 0; samples != NULL && i < me->frames * buffer->mNumberChannels; i++) {
            me->wrong += samples[i] != 0;
            samples[i] = me->factor * value_at(frame + i / buffer->mNumberChannels,
                                               first + i % buffer->mNumberChannels);
        }
        first += buffer->mNumberChannels;
    }
    now += me->work;
    if (me->stop_at != 0 && me->calls >= me->stop_at) {
        OK(me->destroys ? AudioDeviceDestroyIOProcID(device, me->id)
                        : AudioDeviceStop(device, me->id));
    }
    return kAudioHardwareNoError;
}

static struct player *new_player(unsigned k, float factor)
{
    struct player *new = calloc(1, sizeof *new);
    new->device = world_cards[k].id;
    new->factor = factor;
    OK(AudioDeviceCreateIOProcID(new->device, play, new, &new->id));
    CHECK(new->id != NULL, "a number for the callback");
    return new;
}

static void end_player(struct player *player)
{
    CHECK(player->wrong == 0, "%u things in the callback were wrong", player->wrong);
    OK(AudioDeviceDestroyIOProcID(player->device, player->id));
    free(player);
}

// Samples that are not `factor` times what the callbacks give, from frame to frame.
static unsigned wrong(unsigned k, uint64_t from, uint64_t to, float factor)
{
    const struct card *card = &world_cards[k];
    unsigned count = to > HEARD || from >= to;
    for (uint64_t frame = from; frame < to && frame < HEARD; frame++) {
        for (uint32_t c = 0; c < card->channels; c++) {
            count += card->heard[frame * card->channels + c] != factor * value_at(frame, c);
        }
    }
    return count;
}

static void check_playing(void)
{
    struct player *one = new_player(0, 1);
    run(0, 1); // the card does not run yet
    CHECK(one->calls == 0, "not started");
    AudioTimeStamp time = {0};
    IS(AudioDeviceGetCurrentTime(one->device, &time), kAudioHardwareNotRunningError);
    OK(AudioDeviceStart(one->device, one->id));
    OK(AudioDeviceStart(one->device, one->id)); // it runs already
    CHECK(number(one->device, kAudioDevicePropertyDeviceIsRunning, global) == 1, "it runs");
    run(0, 20000);
    CHECK(one->first < 1300 && one->frames == 512, "begins at %llu",
          (unsigned long long)one->first);
    CHECK(wrong(0, one->first, 20000, 1) == 0, "%u samples", wrong(0, one->first, 20000, 1));
    CHECK(one->last + 512 > 20000 && one->last <= 20000 + 512 + 80, "no earlier than it has to be");
    CHECK(period == (uint64_t)(512 * 1e9 / 48000), "its thread is as fast as its cycle");

    OK(AudioDeviceGetCurrentTime(one->device, &time));
    CHECK(time.mHostTime == now && fabs(time.mSampleTime - 20000) <= 1, "the time");
    AudioTimeStamp later = {.mSampleTime = 21000, .mFlags = kAudioTimeStampSampleTimeValid};
    AudioTimeStamp other = {.mFlags =
                                kAudioTimeStampHostTimeValid | kAudioTimeStampRateScalarValid};
    OK(AudioDeviceTranslateTime(one->device, &later, &other));
    CHECK(other.mHostTime == audio_line_ticks(&world_cards[0].line, 21000) &&
              fabs(other.mRateScalar - 1.0001) < 1e-9,
          "the time of a frame");
    AudioTimeStamp back = {.mFlags = kAudioTimeStampSampleTimeValid};
    other.mFlags = kAudioTimeStampHostTimeValid;
    OK(AudioDeviceTranslateTime(one->device, &other, &back));
    CHECK(fabs(back.mSampleTime - 21000) < 0.001, "and the frame of a time");

    // Another one joins, on the same device; then the first stops.
    struct player *two = new_player(0, 0.5f);
    CHECK(two->id != one->id, "two callbacks");
    OK(AudioDeviceStart(two->device, two->id));
    run(0, 30000);
    CHECK(wrong(0, one->first, two->first, 1) == 0 && wrong(0, two->first, 30000, 1.5f) == 0,
          "both are heard together");
    OK(AudioDeviceStop(one->device, one->id));
    const unsigned calls = one->calls;
    const uint64_t last = one->last + 512;
    run(0, 40000);
    CHECK(one->calls == calls, "it is not called again");
    CHECK(wrong(0, last, 40000, 0.5f) == 0, "the other goes on");

    // Nothing is heard of a program that wants so.
    OK(set_number(kAudioObjectSystemObject, kAudioHardwarePropertyProcessIsAudible, global, 0));
    run(0, 42000);
    CHECK(wrong(0, 41200, 42000, 0) == 0, "silence");
    OK(set_number(kAudioObjectSystemObject, kAudioHardwarePropertyProcessIsAudible, global, 1));
    run(0, 44000);
    CHECK(wrong(0, 43200, 44000, 0.5f) == 0, "and back");
    OK(AudioDeviceStop(two->device, two->id));
    CHECK(number(two->device, kAudioDevicePropertyDeviceIsRunning, global) == 0, "it is over");
    CHECK(!world_cards[0].plays, "the service knows");
    run(0, 50000);
    CHECK(wrong(0, 46000, 50000, 0) == 0, "silence after it");
    OK(AudioDeviceStart(one->device, one->id));
    const unsigned before = one->calls;
    run(0, 55000);
    CHECK(one->calls > before && wrong(0, 52000, 55000, 1) == 0, "and it starts again");
    OK(AudioDeviceStop(one->device, one->id));
    end_player(one);
    end_player(two);
    IS(AudioDeviceStart(world_cards[0].id, (AudioDeviceIOProcID)(uintptr_t)&now),
       kAudioHardwareIllegalOperationError);
}

static void check_sizes(void)
{
    struct player *one = new_player(1, 1);
    OK(set_number(one->device, kAudioDevicePropertyBufferFrameSize, global, 100));
    OK(AudioDeviceStart(one->device, one->id));
    run(1, 20000);
    CHECK(one->frames == 100 && wrong(1, one->first, 20000, 1) == 0, "a hundred frames");
    OK(set_number(one->device, kAudioDevicePropertyBufferFrameSize, global, 1024));
    run(1, 40000);
    CHECK(one->frames == 1024 && wrong(1, 24000, 40000, 1) == 0, "more, while it plays");
    OK(set_number(one->device, kAudioDevicePropertyBufferFrameSize, global, 32));
    run(1, 60000);
    CHECK(one->frames == 32 && wrong(1, 44000, 60000, 1) == 0, "and the least");

    // Another rate: the card begins anew.
    const Float64 rate = 44100;
    const AudioObjectPropertyAddress address = at(kAudioDevicePropertyNominalSampleRate, global);
    OK(AudioObjectSetPropertyData(one->device, &address, 0, NULL, sizeof rate, &rate));
    const uint64_t from = played(1);
    run(1, from + 20000);
    CHECK(wrong(1, from + 1500, from + 20000, 1) == 0, "another rate");
    CHECK(period == (uint64_t)(32 * 1e9 / 44100), "the thread has less time");

    // The system sends no more than 32 frames late; a callback needs longer, once.
    OK(set_number(one->device, kAudioDevicePropertyBufferFrameSize, global, 512));
    run(1, from + 30000);
    one->work = 30000000;
    run(1, played(1) + 1000);
    one->work = 1000;
    const uint64_t again = played(1) + 3000;
    run(1, again + 10000);
    CHECK(wrong(1, again, again + 10000, 1) == 0, "it goes on after that");
    OK(AudioDeviceStop(one->device, one->id));
    end_player(one);
}

static void check_streams(void)
{
    struct player *one = new_player(2, 1);
    union {
        AudioHardwareIOProcStreamUsage usage;
        UInt32 words[8];
    } use = {.usage = {.mIOProc = (void *)(uintptr_t)one->id, .mNumberStreams = 2}};
    const AudioObjectPropertyAddress address = at(kAudioDevicePropertyIOProcStreamUsage, output);
    UInt32 size = 0;
    OK(AudioObjectGetPropertyDataSize(one->device, &address, 0, NULL, &size));
    OK(AudioObjectGetPropertyData(one->device, &address, 0, NULL, &size, &use));
    CHECK(use.usage.mStreamIsOn[0] == 1 && (&use.usage.mStreamIsOn[0])[1] == 1, "it has both");
    OK(AudioDeviceStart(one->device, one->id));
    run(2, 10000);
    CHECK(one->no_stream == 0 && wrong(2, one->first, 10000, 1) == 0, "three channels");
    (&use.usage.mStreamIsOn[0])[1] = 0;
    OK(AudioObjectSetPropertyData(one->device, &address, 0, NULL, size, &use));
    run(2, 20000);
    const float *heard = world_cards[2].heard + 15000 * 3;
    CHECK(one->no_stream > 0 && heard[1] == value_at(15000, 1) && heard[2] == 0, "one is off");
    use.usage.mNumberStreams = 3;
    IS(AudioObjectSetPropertyData(one->device, &address, 0, NULL, size + 4, &use),
       kAudioHardwareBadPropertySizeError);
    OK(AudioDeviceStop(one->device, one->id));
    end_player(one);
}

static void check_start_times(void)
{
    struct player *one = new_player(0, 1), *two = new_player(0, 1);
    OK(AudioDeviceStart(one->device, NULL)); // the device alone
    const uint64_t begin = played(0);
    run(0, begin + 2000);
    CHECK(one->calls == 0, "nobody is called");
    AudioTimeStamp time = {.mSampleTime = (double)begin + 9000,
                           .mFlags = kAudioTimeStampSampleTimeValid};
    OK(AudioDeviceGetNearestStartTime(one->device, &time, 0));
    const uint64_t when = (uint64_t)time.mSampleTime;
    CHECK(when >= begin + 9000 && when < begin + 9512 && when % 512 == 0, "near it");
    OK(AudioDeviceStartAtTime(one->device, one->id, &time, 0));
    time = (AudioTimeStamp){.mSampleTime = 5, .mFlags = kAudioTimeStampSampleTimeValid};
    OK(AudioDeviceStartAtTime(two->device, two->id, &time, 0));
    CHECK(time.mSampleTime > (double)begin + 2000, "the past is over");
    run(0, begin + 15000);
    CHECK(one->first == when && two->first == (uint64_t)time.mSampleTime, "both when they said");
    time.mFlags = kAudioTimeStampSampleTimeValid;
    IS(AudioDeviceGetNearestStartTime(one->device, &time, kAudioDeviceStartTimeIsInputFlag),
       kAudioHardwareUnsupportedOperationError);
    IS(AudioDeviceGetNearestStartTime(one->device, &(AudioTimeStamp){0}, 0),
       kAudioHardwareIllegalOperationError);
    OK(AudioDeviceStop(one->device, one->id));
    OK(AudioDeviceStop(two->device, two->id));
    CHECK(number(one->device, kAudioDevicePropertyDeviceIsRunning, global) == 1, "still");
    OK(AudioDeviceStop(one->device, NULL));
    CHECK(number(one->device, kAudioDevicePropertyDeviceIsRunning, global) == 0, "not any more");

    // By the computer's clock, when the device does not run.
    one->calls = 0;
    time = (AudioTimeStamp){.mHostTime = now + 300000000, .mFlags = kAudioTimeStampHostTimeValid};
    OK(AudioDeviceStartAtTime(one->device, one->id, &time, 0));
    run(0, played(0) + 30000);
    const uint64_t ticks = audio_line_ticks(&world_cards[0].line, (double)one->first);
    CHECK(ticks >= time.mHostTime && ticks < time.mHostTime + 11000000, "then");
    OK(AudioDeviceStop(one->device, one->id));
    end_player(one);
    end_player(two);
}

static void check_ends(void)
{
    // It stops itself, and another ends itself; its place is used again.
    struct player *one = new_player(0, 1), *two = new_player(0, 1);
    one->stop_at = 3;
    two->stop_at = 5;
    two->destroys = true;
    OK(AudioDeviceStart(one->device, one->id));
    OK(AudioDeviceStart(two->device, two->id));
    run(0, played(0) + 10000);
    CHECK(one->calls == 3 && two->calls == 5, "%u and %u calls", one->calls, two->calls);
    IS(AudioDeviceStart(two->device, two->id), kAudioHardwareIllegalOperationError);
    struct player *three = new_player(0, 1);
    CHECK(three->id == two->id, "the place is used again");
    free(two);
    end_player(one);
    end_player(three);

    // The old way, by the function itself.
    struct player old = {.device = world_cards[0].id, .factor = 1};
    OK(AudioDeviceAddIOProc(old.device, play, &old));
    IS(AudioDeviceAddIOProc(old.device, play, &old), kAudioHardwareIllegalOperationError);
    OK(AudioDeviceStart(old.device, play));
    run(0, played(0) + 5000);
    CHECK(old.calls > 5 && old.wrong == 0, "by its function");
    OK(AudioDeviceStop(old.device, play));
    OK(AudioDeviceRemoveIOProc(old.device, play));
    IS(AudioDeviceRemoveIOProc(old.device, play), kAudioHardwareIllegalOperationError);
    IS(AudioDeviceCreateIOProcID(9999, play, NULL, &old.id), kAudioHardwareBadDeviceError);

    // Blocks, on the thread and on a queue.
    for (int queued = 0; queued < 2; queued++) {
        dispatch_queue_t queue = queued ? stand_in_queue() : NULL;
        unsigned *calls = calloc(1, sizeof *calls);
        AudioDeviceIOProcID id;
        OK(AudioDeviceCreateIOProcIDWithBlock(
            &id, old.device, queue,
            ^(const AudioTimeStamp *is, const AudioBufferList *in, const AudioTimeStamp *in_time,
              AudioBufferList *out, const AudioTimeStamp *when) {
              (void)in;
              (void)in_time;
              *calls += out->mNumberBuffers == 1 && when->mHostTime > is->mHostTime;
            }));
        OK(AudioDeviceStart(old.device, id));
        run(0, played(0) + 6000);
        CHECK(*calls >= 9, "a block was called %u times", *calls);
        OK(AudioDeviceStop(old.device, id));
        OK(AudioDeviceDestroyIOProcID(old.device, id));
        free(calls);
        if (queue != NULL) {
            dispatch_release(queue);
        }
    }
}

// ---- listeners

static struct {
    unsigned calls;
    AudioObjectID object;
    AudioObjectPropertyAddress last;
    UInt32 count;
    void *data;
} heard;

static OSStatus listen(AudioObjectID object, UInt32 count,
                       const AudioObjectPropertyAddress *changed, void *data)
{
    heard.calls++;
    heard.object = object;
    heard.count = count;
    heard.last = changed[0];
    heard.data = data;
    return kAudioHardwareNoError;
}

static OSStatus listen_once(AudioObjectID object, UInt32 count,
                            const AudioObjectPropertyAddress *changed, void *data)
{
    (void)count;
    ++*(unsigned *)data;
    return AudioObjectRemovePropertyListener(object, changed, listen_once, data);
}

static OSStatus listen_hardware(AudioHardwarePropertyID property, void *data)
{
    *(UInt32 *)data = property;
    return kAudioHardwareNoError;
}

static OSStatus listen_device(AudioDeviceID device, UInt32 channel, Boolean is_input,
                              AudioDevicePropertyID property, void *data)
{
    *(UInt32 *)data +=
        device != 0 && channel == 0 && !is_input && property == kAudioDevicePropertyVolumeScalar;
    return kAudioHardwareNoError;
}

static void set_volume(AudioObjectID device, Float32 volume)
{
    const AudioObjectPropertyAddress address = at(kAudioDevicePropertyVolumeScalar, output);
    OK(AudioObjectSetPropertyData(device, &address, 0, NULL, sizeof volume, &volume));
}

static void check_listeners(void)
{
    const AudioObjectID card = world_cards[0].id;
    const AudioObjectPropertyAddress volume = at(kAudioDevicePropertyVolumeScalar, output);
    notices_tell(); // what came before
    OK(AudioObjectAddPropertyListener(card, &volume, listen, &heard));
    OK(AudioObjectAddPropertyListener(card, &volume, listen, &heard));
    unsigned once = 0;
    OK(AudioObjectAddPropertyListener(card, &volume, listen_once, &once));
    UInt32 old = 0;
    OK(AudioDeviceAddPropertyListener(card, 0, false, kAudioDevicePropertyVolumeScalar,
                                      listen_device, &old));
    set_volume(card, 0.5f);
    CHECK(heard.calls == 0, "not on the thread that sets it");
    notices_tell();
    CHECK(heard.calls == 1 && heard.object == card && heard.count == 1 && heard.data == &heard &&
              heard.last.mSelector == volume.mSelector && heard.last.mScope == output,
          "told once");
    set_volume(card, 0.5f);
    notices_tell();
    CHECK(heard.calls == 1, "nothing changed");
    set_volume(card, 0.75f);
    notices_tell();
    CHECK(heard.calls == 2 && once == 1 && old == 2, "who is gone is not called");
    OK(AudioObjectRemovePropertyListener(card, &volume, listen, &heard));
    OK(AudioDeviceRemovePropertyListener(card, 0, false, kAudioDevicePropertyVolumeScalar,
                                         listen_device));
    set_volume(card, 1);
    notices_tell();
    CHECK(heard.calls == 2 && old == 2, "nobody");

    // Everything about an object.
    const AudioObjectPropertyAddress all = {kAudioObjectPropertySelectorWildcard,
                                            kAudioObjectPropertyScopeWildcard,
                                            kAudioObjectPropertyElementWildcard};
    OK(AudioObjectAddPropertyListener(card, &all, listen, NULL));
    set_volume(card, 0.25f);
    notices_tell();
    CHECK(heard.calls == 3 && heard.count == 2, "in one call, %u changes", (unsigned)heard.count);
    OK(AudioObjectRemovePropertyListener(card, &all, listen, NULL));

    // Blocks, at once and on a queue.
    dispatch_queue_t queue = stand_in_queue();
    unsigned *calls = calloc(1, sizeof *calls);
    AudioObjectPropertyListenerBlock block =
        Block_copy(^(UInt32 count, const AudioObjectPropertyAddress *changed) {
          *calls += count == 1 && changed->mSelector == kAudioDevicePropertyVolumeScalar;
        });
    OK(AudioObjectAddPropertyListenerBlock(card, &volume, NULL, block));
    OK(AudioObjectAddPropertyListenerBlock(card, &volume, queue, block));
    set_volume(card, 0.5f);
    notices_tell();
    CHECK(*calls == 1, "the one without a queue");
    CHECK(stand_in_queue_run(queue) == 1 && *calls == 2, "and the other on its queue");
    set_volume(card, 1);
    notices_tell();
    OK(AudioObjectRemovePropertyListenerBlock(card, &volume, queue, block));
    OK(AudioObjectRemovePropertyListenerBlock(card, &volume, NULL, block));
    stand_in_queue_run(queue);
    CHECK(*calls == 3, "who was removed is not called, also not late");
    Block_release(block);
    free(calls);
    dispatch_release(queue);

    // A run loop, and the old functions.
    UInt32 property = 0;
    OK(AudioHardwareAddPropertyListener(kAudioHardwarePropertyDefaultOutputDevice, listen_hardware,
                                        &property));
    CFRunLoopRef loop = stand_in_loop();
    OK(AudioHardwareSetProperty(kAudioHardwarePropertyRunLoop, sizeof loop, &loop));
    const AudioObjectID second = world_cards[1].id;
    OK(AudioHardwareSetProperty(kAudioHardwarePropertyDefaultOutputDevice, sizeof second, &second));
    CFRunLoopPerformBlock(loop, kCFRunLoopCommonModes, ^{
      notices_tell();
    });
    CHECK(property == 0 && stand_in_loop_run(loop) == 1 &&
              property == kAudioHardwarePropertyDefaultOutputDevice,
          "from the loop");
    const void *none = NULL;
    OK(AudioHardwareSetProperty(kAudioHardwarePropertyRunLoop, sizeof none, &none));
    CFRelease(loop);
    OK(AudioHardwareRemovePropertyListener(kAudioHardwarePropertyDefaultOutputDevice,
                                           listen_hardware));
    IS(AudioObjectAddPropertyListener(9999, &volume, listen, NULL), kAudioHardwareBadObjectError);

    // The service says that some were lost: everybody asks again.
    _Alignas(8) uint8_t bytes[AUDIO_MESSAGE_MOST];
    const struct audio_message lost = {.kind = AUDIO_MESSAGE_NOTICE};
    OK(AudioObjectAddPropertyListener(card, &volume, listen, NULL));
    const unsigned before = heard.calls;
    notices_take(bytes, audio_message_write(bytes, &lost, NULL, NULL));
    notices_take("nonsense", 8);
    notices_tell();
    CHECK(heard.calls == before + 1 && heard.last.mSelector == volume.mSelector, "all are told");
    OK(AudioObjectRemovePropertyListener(card, &volume, listen, NULL));
}

static void check_overload(void)
{
    struct player *one = new_player(0, 1);
    const AudioObjectPropertyAddress over = at(kAudioDeviceProcessorOverload, global);
    OK(AudioObjectAddPropertyListener(one->device, &over, listen, NULL));
    OK(AudioDeviceStart(one->device, one->id));
    run(0, played(0) + 5000);
    notices_tell();
    const unsigned before = heard.calls;
    one->work = 9000000; // of 10.7 that a cycle has
    run(0, played(0) + 5000);
    notices_tell();
    CHECK(heard.calls == before, "it has time enough");
    one->work = 20000000;
    run(0, played(0) + 2000);
    notices_tell();
    CHECK(heard.calls == before + 1 && heard.last.mSelector == kAudioDeviceProcessorOverload,
          "too long");
    OK(AudioDeviceStop(one->device, one->id));
    OK(AudioObjectRemovePropertyListener(one->device, &over, listen, NULL));
    end_player(one);
}

// ---- refusals and devices that go

static void check_refusals(void)
{
    struct player *one = new_player(0, 1);
    world_refuse = true;
    IS(AudioDeviceStart(one->device, one->id), kAudioHardwareUnspecifiedError);
    world_refuse = false;
    OK(AudioDeviceStart(one->device, one->id));
    CHECK(number(one->device, kAudioDevicePropertyHogMode, global) == UINT32_MAX, "nobody has it");
    OK(set_number(one->device, kAudioDevicePropertyHogMode, global, 42));
    CHECK(number(one->device, kAudioDevicePropertyHogMode, global) == 42, "this program has it");
    OK(set_number(one->device, kAudioDevicePropertyHogMode, global, UINT32_MAX));
    OK(AudioDeviceStop(one->device, one->id));
    end_player(one);
}

// The service ends while two cards play, and the next one has only one of them.
static void check_restarted(void)
{
    const AudioObjectPropertyAddress restarted = at(kAudioHardwarePropertyServiceRestarted, global);
    struct player *one = new_player(0, 1), *other = new_player(1, 1), *rests = new_player(2, 1);
    OK(set_number(one->device, kAudioDevicePropertyBufferFrameSize, global, 256));
    OK(AudioDeviceStart(one->device, one->id));
    OK(AudioDeviceStart(other->device, other->id));
    OK(AudioDeviceStart(rests->device, rests->id));
    OK(AudioDeviceStop(rests->device, rests->id));
    run(0, played(0) + 5000);
    CHECK(one->calls > 0 && one->frames == 256, "it plays");
    OK(AudioObjectAddPropertyListener(kAudioObjectSystemObject, &restarted, listen, NULL));
    notices_tell();
    const unsigned before = heard.calls;
    world_cards[1].there = false;
    const AudioObjectID first = world_cards[0].id;
    world_restart();
    CHECK(world_cards[0].id == first, "the same number");
    CHECK(heard.calls == before, "not on that thread");
    notices_tell();
    CHECK(heard.calls == before + 1 && heard.object == kAudioObjectSystemObject &&
              heard.last.mSelector == restarted.mSelector,
          "it is told once");
    CHECK(io_device(other->device) == NULL, "a device that is not there any more");

    // The time of the card began anew, and everything else is as before.
    one->calls = 0;
    one->last = 0;
    run(0, 12000);
    CHECK(one->calls > 30 && one->frames == 256, "%u calls of %u", one->calls, one->frames);
    CHECK(one->first < 2000 && wrong(0, one->first, 11000, 1) == 0, "it plays again");
    CHECK(number(first, kAudioDevicePropertyBufferFrameSize, global) == 256, "its size");
    CHECK(!world_cards[2].plays && rests->calls == 0, "what was stopped stays so");
    OK(AudioDeviceStart(rests->device, rests->id));
    run(2, 8000);
    CHECK(rests->calls > 0 && wrong(2, rests->first, 7000, 1) == 0, "and can be started");

    // Another end, in which the program stops its callback before it knows.
    world_restart();
    OK(AudioDeviceStop(one->device, one->id));
    notices_tell();
    CHECK(heard.calls == before + 2, "told again");
    CHECK(!world_cards[0].plays, "it has stopped");
    OK(AudioObjectRemovePropertyListener(kAudioObjectSystemObject, &restarted, listen, NULL));
    end_player(rests);
    end_player(other);
    end_player(one);
    world_plug(1);
}

static void check_unplugged(void)
{
    struct player *one = new_player(0, 1);
    OK(AudioDeviceStart(one->device, one->id));
    run(0, played(0) + 5000);
    const AudioObjectPropertyAddress alive = at(kAudioDevicePropertyDeviceIsAlive, global);
    OK(AudioObjectAddPropertyListener(one->device, &alive, listen, NULL));
    notices_tell();
    const unsigned before = heard.calls, calls = one->calls;
    world_unplug(0);
    notices_tell();
    end_threads();
    CHECK(heard.calls == before + 1 && heard.last.mSelector == alive.mSelector, "the listener");
    now += 1000000000;
    CHECK(one->calls == calls && io_device(one->device) == NULL, "it is called no more");
    IS(AudioDeviceStart(one->device, one->id), kAudioHardwareBadDeviceError);
    AudioTimeStamp time;
    IS(AudioDeviceGetCurrentTime(one->device, &time), kAudioHardwareBadDeviceError);
    OK(AudioDeviceStop(one->device, one->id));
    OK(AudioObjectRemovePropertyListener(one->device, &alive, listen, NULL));
    end_player(one);

    // It comes back under another number.
    world_plug(0);
    one = new_player(0, 1);
    OK(AudioDeviceStart(one->device, one->id));
    run(0, 10000);
    CHECK(wrong(0, one->first, 10000, 1) == 0, "a new one plays");
    OK(AudioHardwareUnload());
    CHECK(!world_cards[0].plays, "everything is given up");
    run(0, 12000);
    const unsigned last = one->calls;
    run(0, 20000);
    CHECK(one->calls == last, "nobody is called");
    CHECK(one->wrong == 0, "nothing was wrong");
    OK(AudioDeviceDestroyIOProcID(one->device, one->id));
    free(one);
}

int main(void)
{
    setvbuf(stdout, NULL, _IOLBF, 0);
    world_begin();
    for (unsigned k = 0; k < CARDS; k++) {
        world_plug(k);
    }
    check_no_service();
    check_properties();
    check_playing();
    check_sizes();
    check_streams();
    check_start_times();
    check_ends();
    check_listeners();
    check_overload();
    check_refusals();
    check_restarted();
    check_unplugged();
    AudioObjectShow(world_cards[1].id);
    world_end();
    printf("coreaudio_framework: %lu checks, %lu failed\n", checks, failures);
    return failures != 0;
}
