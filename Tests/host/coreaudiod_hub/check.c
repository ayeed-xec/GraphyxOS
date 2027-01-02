// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The service's hub: messages, objects and their properties, default devices, who may change what,
// and what programs hear of it.

#include "world.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>

static unsigned long checks, failures;

#define CHECK(condition, ...)                                                                      \
    do {                                                                                           \
        checks++;                                                                                  \
        if (!(condition)) {                                                                        \
            failures++;                                                                            \
            if (failures <= 20) {                                                                  \
                printf("line %d: ", __LINE__);                                                     \
                printf(__VA_ARGS__);                                                               \
                printf("\n");                                                                      \
            }                                                                                      \
        }                                                                                          \
    } while (0)

enum {
    GLOBAL = kAudioObjectPropertyScopeGlobal,
    OUTPUT = kAudioObjectPropertyScopeOutput,
    INPUT = kAudioObjectPropertyScopeInput
};

static struct world world;
static uint32_t me; // who asks

// The last answer.
static union {
    uint8_t bytes[AUDIO_MESSAGE_MOST_VALUE];
    uint32_t number;
    int32_t pid;
    float real;
    double rate;
    AudioValueRange range;
    AudioStreamBasicDescription format;
    AudioStreamRangedDescription ranged;
    struct audio_opened opened;
} got;
static uint32_t got_size;

static OSStatus ask(uint16_t kind, AudioObjectID object, uint32_t selector, uint32_t scope,
                    const void *qualifier, size_t qualifier_size, const void *value, size_t size,
                    uint32_t room)
{
    static uint32_t turn;
    static uint64_t question[AUDIO_MESSAGE_MOST / 8], answer[AUDIO_MESSAGE_MOST / 8];
    const struct audio_message head = {.kind = kind,
                                       .turn = ++turn,
                                       .address = {object, selector, scope, 0},
                                       .room = room,
                                       .qualifier_size = (uint32_t)qualifier_size,
                                       .value_size = (uint32_t)size};
    const size_t sent = audio_message_write(question, &head, qualifier, value);
    const size_t came = hub_answer(&world.hub, me, question, sent, answer);
    struct audio_message back;
    const void *none, *bytes;
    if (came == 0) {
        return -1;
    }
    if (!audio_message_read(answer, came, &back, &none, &bytes) || back.turn != turn ||
        back.kind != kind || back.qualifier_size != 0) {
        return -2;
    }
    memset(&got, 0, sizeof got);
    memcpy(got.bytes, bytes, back.value_size);
    got_size = back.value_size;
    return back.status;
}

static OSStatus get(AudioObjectID object, uint32_t selector, uint32_t scope)
{
    return ask(AUDIO_MESSAGE_GET, object, selector, scope, NULL, 0, NULL, 0,
               AUDIO_MESSAGE_MOST_VALUE);
}
static uint32_t number(AudioObjectID object, uint32_t selector, uint32_t scope)
{
    return get(object, selector, scope) == 0 && got_size == 4 ? got.number : 0xdeadbeef;
}
static OSStatus set(AudioObjectID object, uint32_t selector, uint32_t scope, const void *value,
                    size_t size)
{
    return ask(AUDIO_MESSAGE_SET, object, selector, scope, NULL, 0, value, size, 0);
}
static OSStatus set_number(AudioObjectID object, uint32_t selector, uint32_t scope, uint32_t value)
{
    return set(object, selector, scope, &value, sizeof value);
}
static OSStatus set_real(AudioObjectID object, uint32_t selector, uint32_t scope, float value)
{
    return set(object, selector, scope, &value, sizeof value);
}
static OSStatus stream(uint16_t kind, AudioObjectID device)
{
    return ask(kind, device, 0, 0, NULL, 0, NULL, 0, 64);
}

static uint32_t client(int32_t pid, bool trusted)
{
    const uint32_t old = me;
    me = hub_client_add(&world.hub, pid, trusted);
    ask(AUDIO_MESSAGE_HELLO, 0, 0, 0, NULL, 0, NULL, 0, 0);
    const uint32_t new = me;
    me = old;
    return new;
}

// How often a program heard of this among the last things that it heard, and forgets all.
static unsigned heard(uint32_t who, AudioObjectID object, uint32_t selector)
{
    unsigned times = 0;
    for (unsigned i = 0; i < world.heard[who] && i < 64; i++) {
        times += world.last[who][i].object == object && world.last[who][i].selector == selector;
    }
    world.heard[who] = 0;
    return times;
}

static void check_messages(void)
{
    const struct audio_message head = {
        .kind = AUDIO_MESSAGE_GET, .qualifier_size = 3, .value_size = 9};
    uint64_t bytes[16] = {0};
    struct audio_message read;
    const void *qualifier, *value;
    const size_t size = audio_message_write(bytes, &head, "abc", "123456789");
    CHECK(size == sizeof head + 8 + 16, "its size");
    CHECK(audio_message_read(bytes, size, &read, &qualifier, &value), "a good one");
    CHECK(memcmp(qualifier, "abc", 4) == 0 && memcmp(value, "123456789", 10) == 0, "what is in it");
    for (size_t shorter = 0; shorter < size; shorter++) {
        CHECK(!audio_message_read(bytes, shorter, &read, &qualifier, &value), "cut to %zu",
              shorter);
    }
    CHECK(!audio_message_read(bytes, size + 8, &read, &qualifier, &value), "too long");
    static const size_t places[] = {
        offsetof(struct audio_message, size),       offsetof(struct audio_message, version),
        offsetof(struct audio_message, kind),       offsetof(struct audio_message, qualifier_size),
        offsetof(struct audio_message, value_size), offsetof(struct audio_message, reserved)};
    for (size_t p = 0; p < sizeof places / sizeof *places; p++) {
        uint8_t other[sizeof bytes];
        memcpy(other, bytes, sizeof other);
        other[places[p]] ^= 0x40;
        CHECK(!audio_message_read(other, size, &read, &qualifier, &value), "a wrong byte at %zu",
              places[p]);
        memcpy(other, bytes, sizeof other);
        other[places[p] + 1] ^= 0xff;
        CHECK(!audio_message_read(other, size, &read, &qualifier, &value), "and behind it");
    }
}

static void check_empty(void)
{
    world_init(&world);
    me = hub_client_add(&world.hub, 100, true);
    CHECK(get(1, kAudioHardwarePropertyDevices, GLOBAL) == -1, "who says nothing first is let go");
    CHECK(ask(AUDIO_MESSAGE_HELLO, 0, 0, 0, NULL, 0, NULL, 0, 0) == 0, "hello");
    CHECK(ask(AUDIO_MESSAGE_NOTICE, 0, 0, 0, NULL, 0, NULL, 0, 0) == -1, "a program tells nothing");
    CHECK(get(1, kAudioHardwarePropertyDevices, GLOBAL) == 0 && got_size == 0, "no devices");
    CHECK(number(1, kAudioHardwarePropertyDefaultOutputDevice, GLOBAL) == 0, "no default");
    CHECK(get(2, kAudioObjectPropertyClass, GLOBAL) == kAudioHardwareBadObjectError, "no object");
    CHECK(get(1, 'none', GLOBAL) == kAudioHardwareUnknownPropertyError, "no property");
}

static AudioObjectID one, two;

static void check_devices(void)
{
    struct hub_device_info info = world_card("one", true);
    one = hub_device_add(&world.hub, 1, &info, 48000, 0);
    CHECK(one != 0, "a device");
    CHECK(heard(me, 1, kAudioHardwarePropertyDevices) == 1, "is heard of");
    CHECK(number(1, kAudioHardwarePropertyDefaultOutputDevice, GLOBAL) == one,
          "and is the default");
    CHECK(number(1, kAudioHardwarePropertyDefaultInputDevice, GLOBAL) == one, "also of input");
    info = world_card("two", false);
    two = hub_device_add(&world.hub, 2, &info, 44100, 1);
    CHECK(number(1, kAudioHardwarePropertyDefaultOutputDevice, GLOBAL) == one, "the first stays");
    CHECK(hub_device_add(&world.hub, 3, &info, 44100, 1) == 0, "a UID twice");
    info = world_card("three", false);
    CHECK(hub_device_add(&world.hub, 2, &info, 44100, 1) == 0, "a key twice");
    CHECK(hub_device_add(&world.hub, 3, &info, 22050, 1) == 0, "a rate that it does not have");
    CHECK(hub_device_add(&world.hub, 3, &info, 44100, 2) == 0, "a format that it does not have");
    info.streams[0].channels = 65;
    CHECK(hub_device_add(&world.hub, 3, &info, 44100, 1) == 0, "too many channels");
    info = world_card("", false);
    CHECK(hub_device_add(&world.hub, 3, &info, 44100, 1) == 0, "no UID");
    memset(info.uid, 'x', sizeof info.uid);
    CHECK(hub_device_add(&world.hub, 3, &info, 44100, 1) == 0, "a UID without an end");

    const uint32_t both[2] = {one, two};
    CHECK(get(1, kAudioHardwarePropertyDevices, GLOBAL) == 0 && got_size == 8 &&
              memcmp(got.bytes, both, 8) == 0,
          "two devices");
    CHECK(ask(AUDIO_MESSAGE_GET, 1, kAudioHardwarePropertyDevices, GLOBAL, NULL, 0, NULL, 0, 7) ==
                  0 &&
              got_size == 4,
          "as many as there is room for");
    CHECK(ask(AUDIO_MESSAGE_GET, 1, kAudioHardwarePropertyDefaultOutputDevice, GLOBAL, NULL, 0,
              NULL, 0, 3) == kAudioHardwareBadPropertySizeError,
          "no room for the value");
    CHECK(ask(AUDIO_MESSAGE_GET, 1, kAudioHardwarePropertyTranslateUIDToDevice, GLOBAL, "two", 3,
              NULL, 0, 4) == 0 &&
              got.number == two,
          "by its UID");
    CHECK(ask(AUDIO_MESSAGE_GET, 1, kAudioHardwarePropertyTranslateUIDToDevice, GLOBAL, "tw", 2,
              NULL, 0, 4) == 0 &&
              got.number == 0,
          "and by a wrong one");

    CHECK(get(one, kAudioObjectPropertyName, GLOBAL) == 0 && got_size == 15 &&
              memcmp(got.bytes, "Lautsprecher \xc3\xa4", 15) == 0,
          "its name");
    CHECK(number(one, kAudioObjectPropertyOwner, GLOBAL) == 1, "its owner");
    CHECK(number(one, kAudioDevicePropertySafetyOffset, OUTPUT) == 80, "of output");
    CHECK(number(one, kAudioDevicePropertySafetyOffset, INPUT) == 64, "of input");
    CHECK(get(one, kAudioDevicePropertyStreams, GLOBAL) == 0 && got_size == 8, "both streams");
    CHECK(get(two, kAudioDevicePropertyStreams, INPUT) == 0 && got_size == 0, "no input");
    CHECK(number(one, kAudioDevicePropertyStreams, INPUT) == one + 2, "the input");
    CHECK(number(one + 2, kAudioStreamPropertyDirection, GLOBAL) == 1, "goes in");
    CHECK(number(one + 2, kAudioObjectPropertyOwner, GLOBAL) == one, "belongs to the device");
    CHECK(get(two + 2, kAudioObjectPropertyClass, GLOBAL) == kAudioHardwareBadObjectError,
          "a stream that is not there");
    CHECK(get(one, kAudioDevicePropertyStreamConfiguration, OUTPUT) == 0 && got_size == 4 &&
              got.number == 2,
          "two channels out");
    CHECK(get(one, kAudioDevicePropertyPreferredChannelLayout, OUTPUT) == 0 && got_size == 52,
          "the layout of stereo");
    CHECK(get(one, kAudioDevicePropertyAvailableNominalSampleRates, GLOBAL) == 0 &&
              got_size == 48 && got.range.mMinimum == 44100,
          "its rates");
}

static void check_formats(void)
{
    const AudioObjectID out = one + 1;
    CHECK(get(out, kAudioStreamPropertyVirtualFormat, GLOBAL) == 0 &&
              got.format.mSampleRate == 48000 &&
              got.format.mFormatFlags == kAudioFormatFlagsNativeFloatPacked &&
              got.format.mBytesPerFrame == 8,
          "floats");
    CHECK(get(out, kAudioStreamPropertyPhysicalFormat, GLOBAL) == 0 &&
              got.format.mBitsPerChannel == 16,
          "what the card gets");
    CHECK(get(out, kAudioStreamPropertyAvailablePhysicalFormats, GLOBAL) == 0 &&
              got_size == 6 * sizeof(AudioStreamRangedDescription),
          "two formats, three rates");
    AudioStreamBasicDescription wish =
        ((AudioStreamRangedDescription *)(void *)got.bytes)[5].mFormat;
    world.heard[me] = 0;
    CHECK(set(out, kAudioStreamPropertyPhysicalFormat, GLOBAL, &wish, sizeof wish) == 0,
          "the last");
    CHECK(get(out, kAudioStreamPropertyPhysicalFormat, GLOBAL) == 0 &&
              got.format.mBitsPerChannel == 24 && got.format.mSampleRate == 96000 &&
              got.format.mBytesPerFrame == 8,
          "is there");
    CHECK(heard(me, one, kAudioDevicePropertyNominalSampleRate) == 1, "the rate went with it");
    wish.mBitsPerChannel = 20;
    CHECK(set(out, kAudioStreamPropertyPhysicalFormat, GLOBAL, &wish, sizeof wish) ==
              kAudioDeviceUnsupportedFormatError,
          "one that it does not have");
    get(one, kAudioDevicePropertyStreamFormat, OUTPUT);
    wish = got.format;
    wish.mSampleRate = 48000;
    CHECK(set(one, kAudioDevicePropertyStreamFormat, OUTPUT, &wish, sizeof wish) == 0,
          "the old way");
    CHECK(get(one, kAudioDevicePropertyNominalSampleRate, GLOBAL) == 0 && got.rate == 48000,
          "the rate");
    const double rates[] = {44100, 50000, 48000};
    CHECK(set(one, kAudioDevicePropertyNominalSampleRate, GLOBAL, &rates[1], 8) ==
              kAudioDeviceUnsupportedFormatError,
          "no such rate");
    CHECK(set(one, kAudioDevicePropertyNominalSampleRate, GLOBAL, rates, 4) ==
              kAudioHardwareBadPropertySizeError,
          "half a number");
    world.refuse = true;
    CHECK(set(one, kAudioDevicePropertyNominalSampleRate, GLOBAL, rates, 8) ==
              kAudioHardwareNotReadyError,
          "a card that does not want to");
    world.refuse = false;
    CHECK(get(one, kAudioDevicePropertyNominalSampleRate, GLOBAL) == 0 && got.rate == 48000,
          "stays");
    hub_device_actual_rate(&world.hub, 1, 48001.5);
    CHECK(get(one, kAudioDevicePropertyActualSampleRate, GLOBAL) == 0 && got.rate == 48001.5,
          "what was measured");
}

static void check_volume(void)
{
    const AudioObjectID volume = one + 1 + HUB_STREAMS, mute = volume + 1;
    const uint32_t other = client(200, true);
    CHECK(get(one, kAudioObjectPropertyControlList, GLOBAL) == 0 && got_size == 8 &&
              got.number == volume,
          "its controls");
    CHECK(number(volume, kAudioObjectPropertyClass, GLOBAL) == kAudioVolumeControlClassID,
          "a volume");
    CHECK(number(mute, kAudioObjectPropertyBaseClass, GLOBAL) == kAudioBooleanControlClassID,
          "a mute");
    CHECK(get(volume, kAudioLevelControlPropertyScalarValue, GLOBAL) == 0 && got.real == 1, "full");
    const unsigned saved = world.saved;
    CHECK(set_real(one, kAudioDevicePropertyVolumeScalar, OUTPUT, 0.5f) == 0, "half");
    CHECK(get(volume, kAudioLevelControlPropertyDecibelValue, GLOBAL) == 0 && got.real == -32,
          "in dB");
    CHECK(fabsf(world.gain[1] - 0.025118864f) < 1e-7f, "the samples times %g",
          (double)world.gain[1]);
    CHECK(heard(other, volume, kAudioLevelControlPropertyScalarValue) == 1, "others hear of it");
    CHECK(world.saved == saved + 1, "it is kept");
    CHECK(set_real(volume, kAudioLevelControlPropertyDecibelValue, GLOBAL, -16) == 0 &&
              get(one, kAudioDevicePropertyVolumeScalar, OUTPUT) == 0 && got.real == 0.75f,
          "by dB");
    CHECK(set_real(volume, kAudioLevelControlPropertyScalarValue, GLOBAL, 7) == 0 &&
              world.gain[1] == 1,
          "no more than full");
    CHECK(set_real(volume, kAudioLevelControlPropertyScalarValue, GLOBAL, NAN) ==
              kAudioHardwareIllegalOperationError,
          "no number");
    CHECK(set_number(mute, kAudioBooleanControlPropertyValue, GLOBAL, 5) == 0 && world.gain[1] == 0,
          "nothing is heard");
    CHECK(number(one, kAudioDevicePropertyMute, OUTPUT) == 1, "it says so");
    CHECK(set_number(one, kAudioDevicePropertyMute, OUTPUT, 0) == 0 && world.gain[1] == 1, "again");
    CHECK(set_real(one, kAudioDevicePropertyVolumeScalar, OUTPUT, 0) == 0 && world.gain[1] == 0,
          "down to nothing");
    const float half = 0.5f, decibels = -48;
    CHECK(ask(AUDIO_MESSAGE_GET, one, kAudioDevicePropertyVolumeScalarToDecibels, OUTPUT, NULL, 0,
              &half, 4, 4) == 0 &&
              got.real == -32,
          "converted");
    CHECK(ask(AUDIO_MESSAGE_GET, volume, kAudioLevelControlPropertyConvertDecibelsToScalar, GLOBAL,
              NULL, 0, &decibels, 4, 4) == 0 &&
              got.real == 0.25f,
          "and back");
    CHECK(get(one, kAudioDevicePropertyVolumeScalar, INPUT) == kAudioHardwareUnknownPropertyError,
          "there is none of input");
    CHECK(set_number(volume, kAudioControlPropertyElement, GLOBAL, 1) ==
              kAudioHardwareIllegalOperationError,
          "what cannot be set");
    hub_client_remove(&world.hub, other);
}

static void check_defaults(void)
{
    world.heard[me] = 0;
    CHECK(set_number(1, kAudioHardwarePropertyDefaultOutputDevice, GLOBAL, two) == 0, "the other");
    CHECK(heard(me, 1, kAudioHardwarePropertyDefaultOutputDevice) == 1, "is heard of");
    CHECK(number(1, kAudioHardwarePropertyDefaultSystemOutputDevice, GLOBAL) == one,
          "only that one");
    CHECK(set_number(1, kAudioHardwarePropertyDefaultInputDevice, GLOBAL, two) ==
              kAudioHardwareIllegalOperationError,
          "it has no input");
    CHECK(set_number(1, kAudioHardwarePropertyDefaultOutputDevice, GLOBAL, two + 1) ==
              kAudioHardwareBadDeviceError,
          "a stream is no device");

    // The chosen one goes and comes back.
    CHECK(stream(AUDIO_MESSAGE_OPEN, two) == 0 && stream(AUDIO_MESSAGE_START, two) == 0,
          "it plays");
    world.heard[me] = 0;
    hub_device_remove(&world.hub, 2);
    CHECK(!world.running[me][2] && !world.open[me][2], "its streams are gone");
    CHECK(heard(me, two, kAudioDevicePropertyDeviceIsAlive) == 1, "a program hears that it died");
    CHECK(number(1, kAudioHardwarePropertyDefaultOutputDevice, GLOBAL) == one,
          "another takes over");
    CHECK(get(two, kAudioObjectPropertyClass, GLOBAL) == kAudioHardwareBadObjectError, "no object");
    struct hub_device_info info = world_card("two", false);
    const AudioObjectID again = hub_device_add(&world.hub, 2, &info, 44100, 1);
    CHECK(again != two, "with a new number");
    CHECK(number(1, kAudioHardwarePropertyDefaultOutputDevice, GLOBAL) == again, "as before");
    two = again;
}

static void check_streams(void)
{
    const uint32_t other = client(200, true);
    CHECK(stream(AUDIO_MESSAGE_START, one) == kAudioHardwareIllegalOperationError, "not open yet");
    CHECK(stream(AUDIO_MESSAGE_OPEN, one) == 0 && got.opened.channels == 2 &&
              got.opened.ring_frames == HUB_RING_FRAMES,
          "open");
    CHECK(stream(AUDIO_MESSAGE_OPEN, one) == kAudioHardwareIllegalOperationError, "twice");
    CHECK(number(one, kAudioDevicePropertyBufferFrameSize, GLOBAL) == 512, "the usual size");
    world.heard[me] = world.heard[other] = 0;
    CHECK(stream(AUDIO_MESSAGE_START, one) == 0 && world.frames[me][1] == 512, "it runs");
    CHECK(heard(me, one, kAudioDevicePropertyDeviceIsRunning) == 1, "a program hears of its own");
    CHECK(heard(other, one, kAudioDevicePropertyDeviceIsRunning) == 0, "others do not");
    CHECK(number(one, kAudioDevicePropertyDeviceIsRunning, GLOBAL) == 1, "it runs here");
    CHECK(set_number(one, kAudioDevicePropertyBufferFrameSize, GLOBAL, 1) == 0 &&
              world.frames[me][1] == 32,
          "the smallest");
    CHECK(set_number(one, kAudioDevicePropertyBufferFrameSize, GLOBAL, 100000) == 0 &&
              world.frames[me][1] == 4096,
          "the largest");
    const uint32_t old = me;
    me = other;
    CHECK(number(one, kAudioDevicePropertyDeviceIsRunning, GLOBAL) == 0, "not in this program");
    CHECK(number(one, kAudioDevicePropertyDeviceIsRunningSomewhere, GLOBAL) == 1, "but somewhere");
    CHECK(number(one, kAudioDevicePropertyBufferFrameSize, GLOBAL) == 512, "each has its own size");

    CHECK(set_number(one, kAudioDevicePropertyHogMode, GLOBAL, 0) == 0, "for itself");
    CHECK(get(one, kAudioDevicePropertyHogMode, GLOBAL) == 0 && got.pid == 200, "it is its");
    CHECK(!world.running[old][1], "others stop");
    me = old;
    CHECK(stream(AUDIO_MESSAGE_START, one) == kAudioDevicePermissionsError, "and do not start");
    CHECK(set_number(one, kAudioDevicePropertyMute, OUTPUT, 1) == kAudioDevicePermissionsError,
          "nor change it");
    CHECK(set_number(one, kAudioDevicePropertyHogMode, GLOBAL, 100) == kAudioDevicePermissionsError,
          "nor take it");
    hub_client_remove(&world.hub, other);
    CHECK(get(one, kAudioDevicePropertyHogMode, GLOBAL) == 0 && got.pid == -1, "free when it ends");
    CHECK(stream(AUDIO_MESSAGE_START, one) == 0, "again");

    // Another user's program: its time runs, and it changes nothing.
    hub_client_trust(&world.hub, me, false);
    CHECK(set_real(one, kAudioDevicePropertyVolumeScalar, OUTPUT, 1) ==
              kAudioDevicePermissionsError,
          "the volume");
    CHECK(set_number(1, kAudioHardwarePropertyDefaultOutputDevice, GLOBAL, one) ==
              kAudioDevicePermissionsError,
          "the default");
    CHECK(set_number(one, kAudioDevicePropertyHogMode, GLOBAL, 100) == kAudioDevicePermissionsError,
          "the device");
    CHECK(set_number(one, kAudioDevicePropertyBufferFrameSize, GLOBAL, 64) == 0, "its own buffer");
    CHECK(stream(AUDIO_MESSAGE_STOP, one) == 0 && stream(AUDIO_MESSAGE_START, one) == 0,
          "its stream");
    hub_client_trust(&world.hub, me, true);
    CHECK(stream(AUDIO_MESSAGE_CLOSE, one) == 0 && !world.running[me][1], "closed");

    struct hub_device_info ear = world_card("ear", true);
    ear.streams[0] = ear.streams[1];
    ear.stream_count = 1;
    const AudioObjectID device = hub_device_add(&world.hub, 4, &ear, 48000, 0);
    CHECK(stream(AUDIO_MESSAGE_OPEN, device) == kAudioHardwareUnsupportedOperationError,
          "nobody records");
    hub_device_remove(&world.hub, 4);

    // A program that ends while it plays, and then the device goes.
    const struct hub_device_info info = world_card("short", false);
    const AudioObjectID brief = hub_device_add(&world.hub, 4, &info, 48000, 0);
    const uint32_t mine = me, last = client(300, true);
    me = last;
    CHECK(stream(AUDIO_MESSAGE_OPEN, brief) == 0 && stream(AUDIO_MESSAGE_START, brief) == 0,
          "plays");
    me = mine;
    hub_client_remove(&world.hub, last);
    CHECK(!world.running[last][4] && !world.open[last][4], "its stream is closed");
    hub_device_remove(&world.hub, 4);
    CHECK(world.wrong == 0, "and not closed again");
}

// Each property of each object says the same of itself in all ways to ask.
static void check_all(void)
{
    static const uint32_t selectors[] = {
        'bcls', 'clas', 'stdv', 'lnam', 'lmod', 'lmak', 'lchn', 'ownd', 'iden', 'snum', 'fwvn',
        'dev#', 'dOut', 'dIn ', 'sOut', 'uidd', 'stmo', 'plg#', 'tmg#', 'box#', 'clk#', 'main',
        'user', 'hogr', 'srst', 'prs#', 'tps#', 'uid ', 'muid', 'tran', 'akin', 'clkd', 'livn',
        'goin', 'gone', 'dflt', 'sflt', 'ltnc', 'stm#', 'ctrl', 'saft', 'nsrt', 'nsr#', 'asrt',
        'icon', 'hidn', 'dch2', 'srnd', 'oink', 'fsiz', 'fsz#', 'vfsz', 'ncyc', 'slay', 'suse',
        'volm', 'vold', 'vdb#', 'v2db', 'db2v', 'mute', 'span', 'sact', 'sdir', 'term', 'schn',
        'sfmt', 'sfma', 'pft ', 'pfta', 'pft#', 'cscp', 'celm', 'lcsv', 'lcdv', 'lcdr', 'lcsd',
        'lcds', 'bcvl', 'name', 'makr', 'sfm#', '****'};
    static const uint32_t scopes[] = {GLOBAL, OUTPUT, INPUT, 'ptru', '****'};
    unsigned there = 0, settable = 0;
    for (AudioObjectID n = 0; n < 1 + 3 * 12; n++) {
        const AudioObjectID object = n == 0    ? 1
                                     : n <= 12 ? one + n - 1
                                     : n <= 24 ? two + n - 13
                                               : world.hub.gone[0] + n - 25;
        for (size_t s = 0; s < sizeof selectors / sizeof *selectors; s++) {
            for (size_t c = 0; c < 5; c++) {
                const float value = 0.25f;
                const uint32_t selector = selectors[s], scope = scopes[c];
                const OSStatus has =
                    ask(AUDIO_MESSAGE_SETTABLE, object, selector, scope, NULL, 0, NULL, 0, 4);
                const bool can = has == 0 && got.number == 1;
                const OSStatus sized =
                    ask(AUDIO_MESSAGE_SIZE, object, selector, scope, NULL, 0, NULL, 0, 4);
                const uint32_t size = got.number;
                const OSStatus given = ask(AUDIO_MESSAGE_GET, object, selector, scope, NULL, 0,
                                           &value, 4, AUDIO_MESSAGE_MOST_VALUE);
                bool same = has == sized && has == given && (has != 0 || size == got_size);
                if (has == 0) {
                    there++;
                    settable += can;
                    uint8_t now[AUDIO_MESSAGE_MOST_VALUE];
                    const uint32_t now_size = got_size;
                    memcpy(now, got.bytes, now_size);
                    if (selector != 'oink') { // to set that means to turn it
                        const OSStatus set_back = set(object, selector, scope, now, now_size);
                        same &= set_back == (can ? 0 : kAudioHardwareIllegalOperationError);
                    }
                }
                CHECK(same, "object %u, property %08x, scope %08x: %d %d %d", object, selector,
                      scope, has, sized, given);
            }
        }
    }
    CHECK(there > 500 && settable > 30, "%u properties, %u can be set", there, settable);
}

static void check_limits(void)
{
    uint32_t count = 0;
    while (hub_client_add(&world.hub, 1000, true) != HUB_CLIENTS) {
        count++;
    }
    CHECK(count == HUB_CLIENTS - 1, "%u more programs", count);
    for (uint32_t c = 0; c < HUB_CLIENTS; c++) {
        if (c != me) {
            hub_client_remove(&world.hub, c);
        }
    }
    unsigned devices = 0;
    for (uint32_t key = 5; key < HUB_DEVICES + 9; key++) {
        char uid[16];
        snprintf(uid, sizeof uid, "card %u", key);
        const struct hub_device_info info = world_card(uid, true);
        devices += hub_device_add(&world.hub, key % HUB_DEVICES + 100, &info, 48000, 0) != 0;
    }
    CHECK(devices == HUB_DEVICES - 2, "%u more devices", devices);
    for (uint32_t key = 0; key < HUB_DEVICES; key++) {
        hub_device_remove(&world.hub, key + 100);
    }
    // A device that comes back has other numbers, but the same ones after the service was
    // restarted.
    static struct hub next;
    const struct hub_device_info info = world_card("late", false);
    const AudioObjectID id = hub_device_add(&world.hub, 9, &info, 48000, 0);
    hub_device_remove(&world.hub, 9);
    const AudioObjectID again = hub_device_add(&world.hub, 9, &info, 48000, 0);
    hub_device_remove(&world.hub, 9);
    CHECK(id > 1 && id < INT32_MAX && again > 1 && (again > id + 10 || id > again + 10),
          "the numbers %u and %u", id, again);
    hub_init(&next, &world.hub.calls);
    CHECK(hub_device_add(&next, 9, &info, 48000, 0) == id, "the same number");
}

int main(void)
{
    check_messages();
    check_empty();
    check_devices();
    check_formats();
    check_volume();
    check_defaults();
    check_streams();
    check_all();
    check_limits();
    CHECK(world.wrong == 0, "%u calls to the world outside make no sense", world.wrong);
    printf("coreaudiod_hub: %lu checks, %lu failed\n", checks, failures);
    return failures != 0;
}
