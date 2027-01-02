// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include "hub.h"

#include <CoreAudio/AudioHardware.h>
#include <CoreAudio/AudioHardwareDeprecated.h>
#include <math.h>
#include <string.h>

// The numbers of a device's own objects, counted from its own number.
enum { STREAM = 1, VOLUME = STREAM + HUB_STREAMS, MUTE, NUMBERS };
#define PLACES (1u << 27) // for the numbers of devices

_Static_assert(AUDIO_MESSAGE_MOST_VALUE >=
                   HUB_FORMATS * HUB_RATES * sizeof(AudioStreamRangedDescription),
               "the longest list fits into an answer");

// ---- finding things

void hub_init(struct hub *hub, const struct hub_calls *calls)
{
    memset(hub, 0, sizeof *hub);
    hub->calls = *calls;
}

static struct hub_device *device_of_key(struct hub *hub, uint32_t key)
{
    for (size_t d = 0; d < HUB_DEVICES; d++) {
        if (hub->devices[d].there && hub->devices[d].key == key) {
            return &hub->devices[d];
        }
    }
    return NULL;
}

// The device that an object is or belongs to, and which of its objects it is.
static struct hub_device *device_of_object(struct hub *hub, AudioObjectID object, uint32_t *which)
{
    for (size_t d = 0; d < HUB_DEVICES; d++) {
        struct hub_device *device = &hub->devices[d];
        if (!device->there || object < device->id || object - device->id >= NUMBERS) {
            continue;
        }
        *which = object - device->id;
        const bool exists =
            *which == 0 ||
            (*which < VOLUME ? *which - STREAM < device->info.stream_count : device->info.volume);
        return exists ? device : NULL;
    }
    return NULL;
}

static size_t place_of(const struct hub *hub, const struct hub_device *device)
{
    return (size_t)(device - hub->devices);
}

static uint32_t channels_of(const struct hub_device *device, uint32_t way)
{
    uint32_t channels = 0;
    for (uint32_t s = 0; s < device->info.stream_count; s++) {
        channels += device->info.streams[s].way == way ? device->info.streams[s].channels : 0;
    }
    return channels;
}

// ---- telling

// Changes that belong together, for everybody.
struct news {
    struct audio_address list[16];
    uint32_t count;
};

static void add_news(struct news *news, uint32_t object, uint32_t selector, uint32_t scope)
{
    if (news->count < sizeof news->list / sizeof *news->list) {
        news->list[news->count++] = (struct audio_address){object, selector, scope, 0};
    }
}

static void tell_one(struct hub *hub, uint32_t client, const struct news *news)
{
    if (hub->clients[client].there && hub->clients[client].hello && news->count > 0) {
        hub->calls.notice(hub->calls.context, client, news->list, news->count);
    }
}

static void tell_all(struct hub *hub, const struct news *news)
{
    for (uint32_t c = 0; c < HUB_CLIENTS; c++) {
        tell_one(hub, c, news);
    }
}

// ---- default devices

static const uint32_t default_ways[3] = {HUB_OUTPUT, HUB_INPUT, HUB_OUTPUT};
static const AudioObjectPropertySelector default_selectors[3] = {
    kAudioHardwarePropertyDefaultOutputDevice, kAudioHardwarePropertyDefaultInputDevice,
    kAudioHardwarePropertyDefaultSystemOutputDevice};

static bool can_be_default(const struct hub_device *device, uint32_t way)
{
    return device->there && !device->info.hidden && channels_of(device, way) > 0;
}

// The one that the user chose when it is there, or the first that can be.
static void choose_defaults(struct hub *hub, struct news *news)
{
    for (size_t k = 0; k < 3; k++) {
        AudioObjectID found = kAudioObjectUnknown, first = kAudioObjectUnknown;
        uint64_t oldest = UINT64_MAX;
        for (size_t d = 0; d < HUB_DEVICES; d++) {
            const struct hub_device *device = &hub->devices[d];
            if (!can_be_default(device, default_ways[k])) {
                continue;
            }
            if (strcmp(device->info.uid, hub->wished[k]) == 0) {
                found = device->id;
            }
            if (device->turn < oldest) {
                oldest = device->turn;
                first = device->id;
            }
        }
        found = found != kAudioObjectUnknown ? found : first;
        if (found != hub->defaults[k]) {
            hub->defaults[k] = found;
            add_news(news, kAudioObjectSystemObject, default_selectors[k],
                     kAudioObjectPropertyScopeGlobal);
        }
    }
}

// ---- devices that come and go

static bool is_text(const char text[HUB_TEXT])
{
    return memchr(text, 0, HUB_TEXT) != NULL;
}

// The driver is ours, but what it says comes from the card.
static bool is_sound(const struct hub_device_info *info, double rate, uint32_t format)
{
    if (!is_text(info->uid) || info->uid[0] == 0 || !is_text(info->model_uid) ||
        !is_text(info->name) || !is_text(info->maker) || info->stream_count > HUB_STREAMS ||
        info->rate_count == 0 || info->rate_count > HUB_RATES || info->format_count > HUB_FORMATS ||
        format >= info->format_count || !(info->lowest < 0 && info->lowest > -200)) {
        return false;
    }
    bool has_rate = false;
    for (uint32_t r = 0; r < info->rate_count; r++) {
        if (!(info->rates[r] >= 1000 && info->rates[r] <= 1e6)) {
            return false;
        }
        has_rate |= info->rates[r] == rate;
    }
    for (uint32_t s = 0; s < info->stream_count; s++) {
        if (info->streams[s].way > HUB_INPUT || info->streams[s].channels == 0 ||
            info->streams[s].channels > 64) {
            return false;
        }
    }
    return has_rate;
}

// The numbers of a device come from its UID, so that a program still has the right ones when the
// service was restarted (ADR-1261). A device that comes back while the service runs gets others, as
// programs were told that the old ones are gone.
static AudioObjectID new_numbers(struct hub *hub, const char *uid)
{
    uint32_t hash = 2166136261u; // FNV-1a
    for (; *uid != 0; uid++) {
        hash = (hash ^ (uint8_t)*uid) * 16777619u;
    }
    for (uint32_t try = 0;; try++) {
        const AudioObjectID id = kAudioObjectSystemObject + 1 + (hash + try) % PLACES * NUMBERS;
        bool free = true;
        for (size_t d = 0; d < HUB_DEVICES; d++) {
            const struct hub_device *device = &hub->devices[d];
            free &= !device->there || id != device->id;
        }
        for (size_t i = 0; i < HUB_GONE; i++) {
            free &= hub->gone[i] != id;
        }
        if (free) {
            return id;
        }
    }
}

AudioObjectID hub_device_add(struct hub *hub, uint32_t key, const struct hub_device_info *info,
                             double rate, uint32_t format)
{
    if (!is_sound(info, rate, format) || device_of_key(hub, key) != NULL) {
        return kAudioObjectUnknown;
    }
    struct hub_device *free = NULL;
    for (size_t d = HUB_DEVICES; d-- > 0;) {
        if (!hub->devices[d].there) {
            free = &hub->devices[d];
        }
        else if (strcmp(hub->devices[d].info.uid, info->uid) == 0) {
            return kAudioObjectUnknown; // a UID belongs to one device
        }
    }
    if (free == NULL) {
        return kAudioObjectUnknown;
    }
    *free = (struct hub_device){.there = true,
                                .key = key,
                                .id = new_numbers(hub, info->uid),
                                .turn = ++hub->turns,
                                .info = *info,
                                .rate = rate,
                                .actual_rate = rate,
                                .format = format,
                                .scalar = 1};
    struct news news = {0};
    add_news(&news, kAudioObjectSystemObject, kAudioHardwarePropertyDevices,
             kAudioObjectPropertyScopeGlobal);
    choose_defaults(hub, &news);
    tell_all(hub, &news);
    return free->id;
}

void hub_device_remove(struct hub *hub, uint32_t key)
{
    struct hub_device *device = device_of_key(hub, key);
    if (device == NULL) {
        return;
    }
    const size_t d = place_of(hub, device);
    for (uint32_t c = 0; c < HUB_CLIENTS; c++) {
        struct hub_client *client = &hub->clients[c];
        if (client->running[d]) {
            hub->calls.stop(hub->calls.context, c, key);
        }
        if (client->open[d]) {
            hub->calls.close(hub->calls.context, c, key);
        }
        client->running[d] = client->open[d] = false;
        client->frames[d] = 0;
    }
    const AudioObjectID id = device->id;
    device->there = false;
    hub->gone[hub->gone_count++ % HUB_GONE] = id;
    struct news news = {0};
    add_news(&news, id, kAudioDevicePropertyDeviceIsAlive, kAudioObjectPropertyScopeGlobal);
    add_news(&news, kAudioObjectSystemObject, kAudioHardwarePropertyDevices,
             kAudioObjectPropertyScopeGlobal);
    choose_defaults(hub, &news);
    tell_all(hub, &news);
}

void hub_device_rate(struct hub *hub, uint32_t key, double rate)
{
    struct hub_device *device = device_of_key(hub, key);
    if (device == NULL || device->rate == rate) {
        return;
    }
    device->rate = device->actual_rate = rate;
    struct news news = {0};
    add_news(&news, device->id, kAudioDevicePropertyNominalSampleRate,
             kAudioObjectPropertyScopeGlobal);
    for (uint32_t s = 0; s < device->info.stream_count; s++) {
        const AudioObjectID stream = device->id + STREAM + s;
        add_news(&news, stream, kAudioStreamPropertyVirtualFormat, kAudioObjectPropertyScopeGlobal);
    }
    tell_all(hub, &news);
    news.count = 0;
    for (uint32_t s = 0; s < device->info.stream_count; s++) {
        const AudioObjectID stream = device->id + STREAM + s;
        add_news(&news, stream, kAudioStreamPropertyPhysicalFormat,
                 kAudioObjectPropertyScopeGlobal);
    }
    tell_all(hub, &news);
    hub->calls.settings(hub->calls.context);
}

void hub_device_format(struct hub *hub, uint32_t key, uint32_t format)
{
    struct hub_device *device = device_of_key(hub, key);
    if (device == NULL || device->format == format || format >= device->info.format_count) {
        return;
    }
    device->format = format;
    struct news news = {0};
    for (uint32_t s = 0; s < device->info.stream_count; s++) {
        add_news(&news, device->id + STREAM + s, kAudioStreamPropertyPhysicalFormat,
                 kAudioObjectPropertyScopeGlobal);
    }
    tell_all(hub, &news);
    hub->calls.settings(hub->calls.context);
}

void hub_device_actual_rate(struct hub *hub, uint32_t key, double rate)
{
    struct hub_device *device = device_of_key(hub, key);
    if (device != NULL) {
        device->actual_rate = rate;
    }
}

// ---- volume

// Decibels go in a straight line with the slider.
static float decibels_of(const struct hub_device *device, float scalar)
{
    return device->info.lowest * (1 - scalar);
}

static float scalar_of(const struct hub_device *device, float decibels)
{
    const float scalar = 1 - decibels / device->info.lowest;
    return scalar > 0 ? (scalar < 1 ? scalar : 1) : 0;
}

float hub_gain(const struct hub_device *device)
{
    if (device->mute || device->scalar <= 0) {
        return 0;
    }
    return powf(10, decibels_of(device, device->scalar) / 20);
}

void hub_device_volume(struct hub *hub, uint32_t key, float scalar, bool mute)
{
    struct hub_device *device = device_of_key(hub, key);
    if (device != NULL && device->info.volume) {
        device->scalar = scalar > 0 ? (scalar < 1 ? scalar : 1) : 0;
        device->mute = mute;
        hub->calls.set_gain(hub->calls.context, key, hub_gain(device));
    }
}

static void new_gain(struct hub *hub, struct hub_device *device, bool mute)
{
    hub->calls.set_gain(hub->calls.context, device->key, hub_gain(device));
    struct news news = {0};
    if (mute) {
        add_news(&news, device->id + MUTE, kAudioBooleanControlPropertyValue,
                 kAudioObjectPropertyScopeGlobal);
        add_news(&news, device->id, kAudioDevicePropertyMute, kAudioObjectPropertyScopeOutput);
    }
    else {
        add_news(&news, device->id + VOLUME, kAudioLevelControlPropertyScalarValue,
                 kAudioObjectPropertyScopeGlobal);
        add_news(&news, device->id + VOLUME, kAudioLevelControlPropertyDecibelValue,
                 kAudioObjectPropertyScopeGlobal);
        add_news(&news, device->id, kAudioDevicePropertyVolumeScalar,
                 kAudioObjectPropertyScopeOutput);
        add_news(&news, device->id, kAudioDevicePropertyVolumeDecibels,
                 kAudioObjectPropertyScopeOutput);
    }
    tell_all(hub, &news);
    hub->calls.settings(hub->calls.context);
}

// ---- programs

uint32_t hub_client_add(struct hub *hub, int32_t pid, bool trusted)
{
    for (uint32_t c = 0; c < HUB_CLIENTS; c++) {
        if (!hub->clients[c].there) {
            hub->clients[c] = (struct hub_client){.there = true, .trusted = trusted, .pid = pid};
            return c;
        }
    }
    return HUB_CLIENTS;
}

void hub_client_trust(struct hub *hub, uint32_t client, bool trusted)
{
    hub->clients[client].trusted = trusted;
}

static void set_running(struct hub *hub, uint32_t client, struct hub_device *device, bool running)
{
    const size_t d = place_of(hub, device);
    if (hub->clients[client].running[d] == running) {
        return;
    }
    hub->clients[client].running[d] = running;
    device->running += running ? 1 : UINT32_MAX;
    struct news own = {0}, news = {0};
    add_news(&own, device->id, kAudioDevicePropertyDeviceIsRunning,
             kAudioObjectPropertyScopeGlobal);
    tell_one(hub, client, &own);
    if (device->running == (running ? 1 : 0)) {
        add_news(&news, device->id, kAudioDevicePropertyDeviceIsRunningSomewhere,
                 kAudioObjectPropertyScopeGlobal);
        tell_all(hub, &news);
    }
}

static void stop(struct hub *hub, uint32_t client, struct hub_device *device)
{
    if (hub->clients[client].running[place_of(hub, device)]) {
        hub->calls.stop(hub->calls.context, client, device->key);
        set_running(hub, client, device, false);
    }
}

static void set_hog(struct hub *hub, struct hub_device *device, uint32_t hog)
{
    device->hog = hog;
    struct news news = {0};
    add_news(&news, device->id, kAudioDevicePropertyHogMode, kAudioObjectPropertyScopeGlobal);
    tell_all(hub, &news);
}

void hub_client_remove(struct hub *hub, uint32_t client)
{
    struct hub_client *gone = &hub->clients[client];
    gone->hello = false; // it is told nothing any more
    for (size_t d = 0; d < HUB_DEVICES; d++) {
        struct hub_device *device = &hub->devices[d];
        if (!device->there) {
            continue;
        }
        stop(hub, client, device);
        if (gone->open[d]) {
            hub->calls.close(hub->calls.context, client, device->key);
            gone->open[d] = false;
        }
        if (device->hog == client + 1) {
            set_hog(hub, device, 0);
        }
    }
    gone->there = false;
}

// Somebody else has the device for itself.
static bool is_taken(const struct hub_device *device, uint32_t client)
{
    return device->hog != 0 && device->hog != client + 1;
}

// ---- properties

// One question for a property: what came with it, and the value that grows as the answer.
struct asked {
    struct hub *hub;
    uint32_t client;
    struct audio_address address;
    const uint8_t *qualifier;
    uint32_t qualifier_size;
    const uint8_t *given; // the value to set, or one to convert
    uint32_t given_size;
    bool settable;
    uint32_t item; // how large one item of a list is; the whole when it is none
    uint32_t size;
    uint8_t value[AUDIO_MESSAGE_MOST_VALUE];
};

static OSStatus add(struct asked *asked, const void *bytes, size_t size)
{
    if (size > sizeof asked->value - asked->size) {
        return kAudioHardwareUnspecifiedError;
    }
    memcpy(asked->value + asked->size, bytes, size);
    asked->size += (uint32_t)size;
    asked->item = (uint32_t)size;
    return kAudioHardwareNoError;
}

static OSStatus number(struct asked *asked, uint32_t value)
{
    return add(asked, &value, sizeof value);
}

static OSStatus real(struct asked *asked, float value)
{
    return add(asked, &value, sizeof value);
}

static OSStatus text(struct asked *asked, const char *value)
{
    return add(asked, value, strlen(value));
}

static OSStatus nothing(struct asked *asked, size_t item) // a list without items
{
    asked->item = (uint32_t)item;
    return kAudioHardwareNoError;
}

static bool in_scope(uint32_t scope, uint32_t way)
{
    return scope == kAudioObjectPropertyScopeGlobal ||
           scope == (way == HUB_OUTPUT ? kAudioObjectPropertyScopeOutput
                                       : kAudioObjectPropertyScopeInput);
}

static uint32_t way_of(uint32_t scope)
{
    return scope == kAudioObjectPropertyScopeInput ? HUB_INPUT : HUB_OUTPUT;
}

static OSStatus get_system(struct asked *asked)
{
    const struct hub *hub = asked->hub;
    switch (asked->address.selector) {
    case kAudioObjectPropertyBaseClass:
        return number(asked, kAudioObjectClassID);
    case kAudioObjectPropertyClass:
        return number(asked, kAudioSystemObjectClassID);
    case kAudioObjectPropertyOwner:
        return number(asked, kAudioObjectUnknown);
    case kAudioObjectPropertyOwnedObjects:
    case kAudioHardwarePropertyDevices: {
        // In the order in which they came.
        nothing(asked, sizeof(AudioObjectID));
        for (uint64_t after = 0;;) {
            const struct hub_device *next = NULL;
            for (size_t d = 0; d < HUB_DEVICES; d++) {
                const struct hub_device *device = &hub->devices[d];
                if (device->there && device->turn > after &&
                    (next == NULL || device->turn < next->turn)) {
                    next = device;
                }
            }
            if (next == NULL) {
                return kAudioHardwareNoError;
            }
            number(asked, next->id);
            after = next->turn;
        }
    }
    case kAudioHardwarePropertyPlugInList:
    case kAudioHardwarePropertyTransportManagerList:
    case kAudioHardwarePropertyBoxList:
    case kAudioHardwarePropertyClockDeviceList:
    case kAudioHardwarePropertyTapList:
        return nothing(asked, sizeof(AudioObjectID));
    case kAudioHardwarePropertyDefaultOutputDevice:
        asked->settable = true;
        return number(asked, hub->defaults[0]);
    case kAudioHardwarePropertyDefaultInputDevice:
        asked->settable = true;
        return number(asked, hub->defaults[1]);
    case kAudioHardwarePropertyDefaultSystemOutputDevice:
        asked->settable = true;
        return number(asked, hub->defaults[2]);
    case kAudioHardwarePropertyTranslateUIDToDevice: {
        AudioObjectID found = kAudioObjectUnknown;
        for (size_t d = 0; d < HUB_DEVICES; d++) {
            const struct hub_device *device = &hub->devices[d];
            if (device->there && strlen(device->info.uid) == asked->qualifier_size &&
                memcmp(device->info.uid, asked->qualifier, asked->qualifier_size) == 0) {
                found = device->id;
            }
        }
        return number(asked, found);
    }
    case kAudioHardwarePropertyMixStereoToMono:
        asked->settable = true;
        return number(asked, hub->mono);
    case kAudioHardwarePropertyUserSessionIsActiveOrHeadless:
        return number(asked, hub->clients[asked->client].trusted);
    case kAudioHardwarePropertyHogModeIsAllowed:
        return number(asked, 1);
    case kAudioHardwarePropertyServiceRestarted:
        return number(asked, 0);
    default:
        return kAudioHardwareUnknownPropertyError;
    }
}

// What programs see of a stream: floats, side by side.
static AudioStreamBasicDescription virtual_format(uint32_t channels, double rate)
{
    return (AudioStreamBasicDescription){.mSampleRate = rate,
                                         .mFormatID = kAudioFormatLinearPCM,
                                         .mFormatFlags = kAudioFormatFlagsNativeFloatPacked,
                                         .mBytesPerPacket = 4 * channels,
                                         .mFramesPerPacket = 1,
                                         .mBytesPerFrame = 4 * channels,
                                         .mChannelsPerFrame = channels,
                                         .mBitsPerChannel = 32};
}

// And what the card gets.
static AudioStreamBasicDescription physical_format(const struct hub_device *device, uint32_t format,
                                                   uint32_t channels, double rate)
{
    AudioStreamBasicDescription card = device->info.formats[format];
    const uint32_t bytes =
        card.mChannelsPerFrame ? card.mBytesPerFrame / card.mChannelsPerFrame : 0;
    card.mSampleRate = rate;
    card.mChannelsPerFrame = channels;
    card.mBytesPerFrame = card.mBytesPerPacket = bytes * channels;
    card.mFramesPerPacket = 1;
    return card;
}

static OSStatus formats(struct asked *asked, const struct hub_device *device, uint32_t channels,
                        bool physical, bool ranged)
{
    const uint32_t count = physical ? device->info.format_count : 1;
    for (uint32_t f = 0; f < count; f++) {
        for (uint32_t r = 0; r < device->info.rate_count; r++) {
            const double rate = device->info.rates[r];
            const AudioStreamRangedDescription one = {
                physical ? physical_format(device, f, channels, rate)
                         : virtual_format(channels, rate),
                {rate, rate}};
            add(asked, &one, ranged ? sizeof one : sizeof one.mFormat);
        }
    }
    return kAudioHardwareNoError;
}

static OSStatus get_stream(struct asked *asked, const struct hub_device *device, uint32_t s)
{
    const uint32_t channels = device->info.streams[s].channels;
    const uint32_t way = device->info.streams[s].way;
    switch (asked->address.selector) {
    case kAudioObjectPropertyBaseClass:
        return number(asked, kAudioObjectClassID);
    case kAudioObjectPropertyClass:
        return number(asked, kAudioStreamClassID);
    case kAudioObjectPropertyOwner:
        return number(asked, device->id);
    case kAudioObjectPropertyOwnedObjects:
        return nothing(asked, sizeof(AudioObjectID));
    case kAudioStreamPropertyIsActive:
        return number(asked, 1);
    case kAudioStreamPropertyDirection:
        return number(asked, way == HUB_INPUT);
    case kAudioStreamPropertyTerminalType:
        return number(asked, device->info.streams[s].terminal);
    case kAudioStreamPropertyStartingChannel: {
        uint32_t first = 1;
        for (uint32_t before = 0; before < s; before++) {
            const bool same = device->info.streams[before].way == way;
            first += same ? device->info.streams[before].channels : 0;
        }
        return number(asked, first);
    }
    case kAudioStreamPropertyLatency:
        return number(asked, 0); // the device has all of it
    case kAudioStreamPropertyVirtualFormat: {
        const AudioStreamBasicDescription now = virtual_format(channels, device->rate);
        asked->settable = true;
        return add(asked, &now, sizeof now);
    }
    case kAudioStreamPropertyPhysicalFormat: {
        const AudioStreamBasicDescription now =
            physical_format(device, device->format, channels, device->rate);
        asked->settable = true;
        return add(asked, &now, sizeof now);
    }
    case kAudioStreamPropertyAvailableVirtualFormats:
        return formats(asked, device, channels, false, true);
    case kAudioStreamPropertyAvailablePhysicalFormats:
        return formats(asked, device, channels, true, true);
    case kAudioStreamPropertyPhysicalFormats:
        return formats(asked, device, channels, true, false);
    default:
        return kAudioHardwareUnknownPropertyError;
    }
}

static OSStatus convert(struct asked *asked, const struct hub_device *device, bool to_scalar)
{
    float value;
    if (asked->given_size != sizeof value) {
        return kAudioHardwareBadPropertySizeError;
    }
    memcpy(&value, asked->given, sizeof value);
    if (to_scalar) {
        return real(asked, scalar_of(device, value));
    }
    return real(asked, decibels_of(device, value > 0 ? (value < 1 ? value : 1) : 0));
}

static OSStatus decibel_range(struct asked *asked, const struct hub_device *device)
{
    const AudioValueRange range = {device->info.lowest, 0};
    return add(asked, &range, sizeof range);
}

static OSStatus get_control(struct asked *asked, const struct hub_device *device, bool mute)
{
    switch (asked->address.selector) {
    case kAudioObjectPropertyBaseClass:
        return number(asked, mute ? kAudioBooleanControlClassID : kAudioLevelControlClassID);
    case kAudioObjectPropertyClass:
        return number(asked, mute ? kAudioMuteControlClassID : kAudioVolumeControlClassID);
    case kAudioObjectPropertyOwner:
        return number(asked, device->id);
    case kAudioObjectPropertyOwnedObjects:
        return nothing(asked, sizeof(AudioObjectID));
    case kAudioControlPropertyScope:
        return number(asked, kAudioObjectPropertyScopeOutput);
    case kAudioControlPropertyElement:
        return number(asked, kAudioObjectPropertyElementMain);
    default:
        break;
    }
    if (mute) {
        if (asked->address.selector != kAudioBooleanControlPropertyValue) {
            return kAudioHardwareUnknownPropertyError;
        }
        asked->settable = true;
        return number(asked, device->mute);
    }
    switch (asked->address.selector) {
    case kAudioLevelControlPropertyScalarValue:
        asked->settable = true;
        return real(asked, device->scalar);
    case kAudioLevelControlPropertyDecibelValue:
        asked->settable = true;
        return real(asked, decibels_of(device, device->scalar));
    case kAudioLevelControlPropertyDecibelRange:
        return decibel_range(asked, device);
    case kAudioLevelControlPropertyConvertScalarToDecibels:
        return convert(asked, device, false);
    case kAudioLevelControlPropertyConvertDecibelsToScalar:
        return convert(asked, device, true);
    default:
        return kAudioHardwareUnknownPropertyError;
    }
}

// The controls of a device as its own properties; 0 when it is none of them, or there is none.
static AudioObjectPropertySelector control_selector(const struct audio_address *address,
                                                    const struct hub_device *device, bool *mute)
{
    if (!device->info.volume || address->element != kAudioObjectPropertyElementMain ||
        address->scope != kAudioObjectPropertyScopeOutput) {
        return 0;
    }
    *mute = address->selector == kAudioDevicePropertyMute;
    switch (address->selector) {
    case kAudioDevicePropertyMute:
        return kAudioBooleanControlPropertyValue;
    case kAudioDevicePropertyVolumeScalar:
        return kAudioLevelControlPropertyScalarValue;
    case kAudioDevicePropertyVolumeDecibels:
        return kAudioLevelControlPropertyDecibelValue;
    case kAudioDevicePropertyVolumeRangeDecibels:
        return kAudioLevelControlPropertyDecibelRange;
    case kAudioDevicePropertyVolumeScalarToDecibels:
        return kAudioLevelControlPropertyConvertScalarToDecibels;
    case kAudioDevicePropertyVolumeDecibelsToScalar:
        return kAudioLevelControlPropertyConvertDecibelsToScalar;
    default:
        return 0;
    }
}

static uint32_t frames_of(const struct hub *hub, uint32_t client, const struct hub_device *device)
{
    const uint32_t frames = hub->clients[client].frames[place_of(hub, device)];
    return frames != 0 ? frames : HUB_USUAL_FRAMES;
}

static OSStatus preferred_layout(struct asked *asked, const struct hub_device *device, uint32_t way)
{
    // Of stereo and mono the places are known; the channels of more are only numbered.
    const uint32_t channels = channels_of(device, way);
    AudioChannelLayout head = {.mChannelLayoutTag = kAudioChannelLayoutTag_UseChannelDescriptions,
                               .mNumberChannelDescriptions = channels};
    add(asked, &head, offsetof(AudioChannelLayout, mChannelDescriptions));
    for (uint32_t c = 0; c < channels; c++) {
        AudioChannelDescription one = {.mChannelLabel = kAudioChannelLabel_Discrete_0 + c};
        if (channels <= 2) {
            one.mChannelLabel =
                channels == 1 ? kAudioChannelLabel_Mono : kAudioChannelLabel_Left + c;
        }
        add(asked, &one, sizeof one);
    }
    asked->item = asked->size;
    return kAudioHardwareNoError;
}

static OSStatus get_device(struct asked *asked, struct hub_device *device)
{
    const struct hub_device_info *info = &device->info;
    const struct hub *hub = asked->hub;
    const uint32_t scope = asked->address.scope;
    const uint32_t way = way_of(scope);

    switch (asked->address.selector) {
    case kAudioObjectPropertyBaseClass:
        return number(asked, kAudioObjectClassID);
    case kAudioObjectPropertyClass:
        return number(asked, kAudioDeviceClassID);
    case kAudioObjectPropertyOwner:
        return number(asked, kAudioObjectSystemObject);
    case kAudioObjectPropertyName:
    case kAudioDevicePropertyDeviceName:
        return text(asked, info->name);
    case kAudioObjectPropertyManufacturer:
    case kAudioDevicePropertyDeviceManufacturer:
        return text(asked, info->maker);
    case kAudioDevicePropertyDeviceUID:
        return text(asked, info->uid);
    case kAudioDevicePropertyModelUID:
        return text(asked, info->model_uid);
    case kAudioObjectPropertyOwnedObjects:
    case kAudioDevicePropertyStreams:
    case kAudioObjectPropertyControlList:
        nothing(asked, sizeof(AudioObjectID));
        if (asked->address.selector != kAudioObjectPropertyControlList) {
            for (uint32_t s = 0; s < info->stream_count; s++) {
                if (in_scope(scope, info->streams[s].way)) {
                    number(asked, device->id + STREAM + s);
                }
            }
        }
        if (asked->address.selector != kAudioDevicePropertyStreams && info->volume &&
            in_scope(scope, HUB_OUTPUT)) {
            number(asked, device->id + VOLUME);
            number(asked, device->id + MUTE);
        }
        return kAudioHardwareNoError;
    case kAudioDevicePropertyTransportType:
        return number(asked, info->transport);
    case kAudioDevicePropertyRelatedDevices:
        return number(asked, device->id);
    case kAudioDevicePropertyClockDomain:
        return number(asked, 0);
    case kAudioDevicePropertyDeviceIsAlive:
        return number(asked, 1);
    case kAudioDevicePropertyDeviceIsRunning:
        return number(asked, hub->clients[asked->client].running[place_of(hub, device)]);
    case kAudioDevicePropertyDeviceIsRunningSomewhere:
        return number(asked, device->running > 0);
    case kAudioDevicePropertyDeviceCanBeDefaultDevice:
    case kAudioDevicePropertyDeviceCanBeDefaultSystemDevice:
        return number(asked, can_be_default(device, way));
    case kAudioDevicePropertyLatency:
        return number(asked, info->latency[way]);
    case kAudioDevicePropertySafetyOffset:
        return number(asked, info->safety[way]);
    case kAudioDevicePropertyIsHidden:
        return number(asked, info->hidden);
    case kAudioDevicePropertyNominalSampleRate:
        asked->settable = true;
        return add(asked, &device->rate, sizeof device->rate);
    case kAudioDevicePropertyActualSampleRate:
        return add(asked, &device->actual_rate, sizeof device->actual_rate);
    case kAudioDevicePropertyAvailableNominalSampleRates:
        for (uint32_t r = 0; r < info->rate_count; r++) {
            const AudioValueRange range = {info->rates[r], info->rates[r]};
            add(asked, &range, sizeof range);
        }
        return kAudioHardwareNoError;
    case kAudioDevicePropertyHogMode: {
        const int32_t pid = device->hog ? hub->clients[device->hog - 1].pid : -1;
        asked->settable = true;
        return add(asked, &pid, sizeof pid);
    }
    case kAudioDevicePropertyBufferFrameSize:
        asked->settable = true;
        return number(asked, frames_of(hub, asked->client, device));
    case kAudioDevicePropertyBufferFrameSizeRange: {
        const AudioValueRange range = {HUB_LEAST_FRAMES, HUB_MOST_FRAMES};
        return add(asked, &range, sizeof range);
    }
    case kAudioDevicePropertyStreamConfiguration:
        // Only how many channels each stream has. The program makes a list of buffers of it.
        nothing(asked, sizeof(uint32_t));
        for (uint32_t s = 0; s < info->stream_count; s++) {
            if (info->streams[s].way == way) {
                number(asked, info->streams[s].channels);
            }
        }
        return kAudioHardwareNoError;
    case kAudioDevicePropertyPreferredChannelsForStereo: {
        const uint32_t pair[2] = {1, channels_of(device, way) > 1 ? 2 : 1};
        return channels_of(device, way) > 0 ? add(asked, pair, sizeof pair)
                                            : kAudioHardwareUnknownPropertyError;
    }
    case kAudioDevicePropertyPreferredChannelLayout:
        return channels_of(device, way) > 0 ? preferred_layout(asked, device, way)
                                            : kAudioHardwareUnknownPropertyError;
    case kAudioDevicePropertyStreamFormat:
    case kAudioDevicePropertyStreamFormats:
        for (uint32_t s = 0; s < info->stream_count; s++) {
            if (info->streams[s].way != way) {
                continue;
            }
            if (asked->address.selector == kAudioDevicePropertyStreamFormats) {
                return formats(asked, device, info->streams[s].channels, false, false);
            }
            asked->address.selector = kAudioStreamPropertyVirtualFormat;
            return get_stream(asked, device, s);
        }
        return kAudioHardwareUnknownPropertyError;
    default: {
        bool mute;
        const AudioObjectPropertySelector control =
            control_selector(&asked->address, device, &mute);
        if (control == 0) {
            return kAudioHardwareUnknownPropertyError;
        }
        asked->address.selector = control;
        return get_control(asked, device, mute);
    }
    }
}

// The value now, and whether it can be set. For everything that is asked about a property.
static OSStatus get(struct asked *asked)
{
    asked->size = asked->item = 0;
    asked->settable = false;
    if (asked->address.object == kAudioObjectSystemObject) {
        return get_system(asked);
    }
    uint32_t which;
    struct hub_device *device = device_of_object(asked->hub, asked->address.object, &which);
    if (device == NULL) {
        return kAudioHardwareBadObjectError;
    }
    if (which == 0) {
        return get_device(asked, device);
    }
    return which < VOLUME ? get_stream(asked, device, which - STREAM)
                          : get_control(asked, device, which == MUTE);
}

// ---- setting

static OSStatus set_rate(struct asked *asked, struct hub_device *device, double rate)
{
    for (uint32_t r = 0; r < device->info.rate_count; r++) {
        if (device->info.rates[r] == rate) {
            return rate == device->rate ||
                           asked->hub->calls.set_rate(asked->hub->calls.context, device->key, rate)
                       ? kAudioHardwareNoError
                       : kAudioHardwareNotReadyError;
        }
    }
    return kAudioDeviceUnsupportedFormatError;
}

static bool same_format(const AudioStreamBasicDescription *a, const AudioStreamBasicDescription *b)
{
    return a->mSampleRate == b->mSampleRate && a->mFormatID == b->mFormatID &&
           a->mFormatFlags == b->mFormatFlags && a->mBytesPerPacket == b->mBytesPerPacket &&
           a->mFramesPerPacket == b->mFramesPerPacket && a->mBytesPerFrame == b->mBytesPerFrame &&
           a->mChannelsPerFrame == b->mChannelsPerFrame && a->mBitsPerChannel == b->mBitsPerChannel;
}

static OSStatus set_stream(struct asked *asked, struct hub_device *device, uint32_t s)
{
    const uint32_t channels = device->info.streams[s].channels;
    AudioStreamBasicDescription wish;
    memcpy(&wish, asked->given, sizeof wish);
    if (asked->address.selector == kAudioStreamPropertyVirtualFormat) {
        const AudioStreamBasicDescription can = virtual_format(channels, wish.mSampleRate);
        return same_format(&wish, &can) ? set_rate(asked, device, wish.mSampleRate)
                                        : kAudioDeviceUnsupportedFormatError;
    }
    for (uint32_t f = 0; f < device->info.format_count; f++) {
        const AudioStreamBasicDescription can =
            physical_format(device, f, channels, wish.mSampleRate);
        if (same_format(&wish, &can)) {
            const OSStatus status = set_rate(asked, device, wish.mSampleRate);
            if (status != kAudioHardwareNoError || f == device->format) {
                return status;
            }
            return asked->hub->calls.set_format(asked->hub->calls.context, device->key, f)
                       ? kAudioHardwareNoError
                       : kAudioHardwareNotReadyError;
        }
    }
    return kAudioDeviceUnsupportedFormatError;
}

static OSStatus set_control(struct asked *asked, struct hub_device *device, bool mute)
{
    if (mute) {
        uint32_t value;
        memcpy(&value, asked->given, sizeof value);
        if (device->mute != (value != 0)) {
            device->mute = value != 0;
            new_gain(asked->hub, device, true);
        }
        return kAudioHardwareNoError;
    }
    float value;
    memcpy(&value, asked->given, sizeof value);
    if (!isfinite(value)) {
        return kAudioHardwareIllegalOperationError;
    }
    if (asked->address.selector == kAudioLevelControlPropertyDecibelValue) {
        value = scalar_of(device, value);
    }
    value = value > 0 ? (value < 1 ? value : 1) : 0;
    if (device->scalar != value) {
        device->scalar = value;
        new_gain(asked->hub, device, false);
    }
    return kAudioHardwareNoError;
}

static OSStatus set_frames(struct asked *asked, struct hub_device *device)
{
    struct hub *hub = asked->hub;
    uint32_t frames;
    memcpy(&frames, asked->given, sizeof frames);
    frames = frames > HUB_LEAST_FRAMES ? frames : HUB_LEAST_FRAMES;
    frames = frames < HUB_MOST_FRAMES ? frames : HUB_MOST_FRAMES;
    if (frames == frames_of(hub, asked->client, device)) {
        return kAudioHardwareNoError;
    }
    const size_t d = place_of(hub, device);
    hub->clients[asked->client].frames[d] = frames;
    if (hub->clients[asked->client].running[d]) { // from its next cycle on
        hub->calls.start(hub->calls.context, asked->client, device->key, frames);
    }
    struct news news = {0};
    add_news(&news, device->id, kAudioDevicePropertyBufferFrameSize,
             kAudioObjectPropertyScopeGlobal);
    tell_one(hub, asked->client, &news);
    return kAudioHardwareNoError;
}

static OSStatus set_device(struct asked *asked, struct hub_device *device)
{
    switch (asked->address.selector) {
    case kAudioDevicePropertyBufferFrameSize:
        return set_frames(asked, device);
    case kAudioDevicePropertyNominalSampleRate: {
        double rate;
        memcpy(&rate, asked->given, sizeof rate);
        return set_rate(asked, device, rate);
    }
    case kAudioDevicePropertyHogMode: // whatever is given, it takes the device or lets it go
        for (uint32_t c = 0; c < HUB_CLIENTS && device->hog == 0; c++) {
            if (c != asked->client) {
                stop(asked->hub, c, device);
            }
        }
        set_hog(asked->hub, device, device->hog == 0 ? asked->client + 1 : 0);
        return kAudioHardwareNoError;
    case kAudioDevicePropertyStreamFormat:
        for (uint32_t s = 0; s < device->info.stream_count; s++) {
            if (device->info.streams[s].way == way_of(asked->address.scope)) {
                asked->address.selector = kAudioStreamPropertyVirtualFormat;
                return set_stream(asked, device, s);
            }
        }
        return kAudioHardwareUnknownPropertyError;
    default: {
        bool mute = false;
        asked->address.selector = control_selector(&asked->address, device, &mute);
        return set_control(asked, device, mute);
    }
    }
}

static OSStatus set_default(struct asked *asked, size_t k)
{
    struct hub *hub = asked->hub;
    AudioObjectID id;
    memcpy(&id, asked->given, sizeof id);
    uint32_t which;
    const struct hub_device *device = device_of_object(hub, id, &which);
    if (device == NULL || which != 0) {
        return kAudioHardwareBadDeviceError;
    }
    if (!can_be_default(device, default_ways[k])) {
        return kAudioHardwareIllegalOperationError;
    }
    memcpy(hub->wished[k], device->info.uid, sizeof hub->wished[k]);
    struct news news = {0};
    choose_defaults(hub, &news);
    tell_all(hub, &news);
    hub->calls.settings(hub->calls.context);
    return kAudioHardwareNoError;
}

static OSStatus set_system(struct asked *asked)
{
    struct hub *hub = asked->hub;
    for (size_t k = 0; k < 3; k++) {
        if (asked->address.selector == default_selectors[k]) {
            return set_default(asked, k);
        }
    }
    uint32_t mono;
    memcpy(&mono, asked->given, sizeof mono);
    if (hub->mono != (mono != 0)) {
        hub->mono = mono != 0;
        struct news news = {0};
        add_news(&news, kAudioObjectSystemObject, kAudioHardwarePropertyMixStereoToMono,
                 kAudioObjectPropertyScopeGlobal);
        tell_all(hub, &news);
        hub->calls.settings(hub->calls.context);
    }
    return kAudioHardwareNoError;
}

static OSStatus set(struct asked *asked)
{
    const struct audio_address address = asked->address;
    const OSStatus status = get(asked);
    asked->address = address;
    if (status != kAudioHardwareNoError) {
        return status;
    }
    if (!asked->settable) {
        return kAudioHardwareIllegalOperationError;
    }
    // Every value that can be set has one size.
    if (asked->given_size != asked->size) {
        return kAudioHardwareBadPropertySizeError;
    }
    struct hub *hub = asked->hub;
    uint32_t which = 0;
    struct hub_device *device = NULL;
    if (address.object != kAudioObjectSystemObject) {
        device = device_of_object(hub, address.object, &which);
    }
    // The size of a program's own buffer is its own affair.
    const bool own =
        device != NULL && which == 0 && address.selector == kAudioDevicePropertyBufferFrameSize;
    if (!own && (!hub->clients[asked->client].trusted ||
                 (device != NULL && is_taken(device, asked->client)))) {
        return kAudioDevicePermissionsError;
    }
    if (device == NULL) {
        return set_system(asked);
    }
    if (which == 0) {
        return set_device(asked, device);
    }
    return which < VOLUME ? set_stream(asked, device, which - STREAM)
                          : set_control(asked, device, which == MUTE);
}

// ---- streams

static OSStatus move(struct asked *asked, uint16_t kind)
{
    struct hub *hub = asked->hub;
    uint32_t which;
    struct hub_device *device = device_of_object(hub, asked->address.object, &which);
    if (device == NULL || which != 0) {
        return kAudioHardwareBadDeviceError;
    }
    struct hub_client *client = &hub->clients[asked->client];
    const size_t d = place_of(hub, device);
    const uint32_t channels = channels_of(device, HUB_OUTPUT);
    const uint32_t frames = frames_of(hub, asked->client, device);

    switch (kind) {
    case AUDIO_MESSAGE_OPEN: {
        if (client->open[d]) {
            return kAudioHardwareIllegalOperationError;
        }
        if (channels == 0) { // nobody may record (ADR-1245)
            return kAudioHardwareUnsupportedOperationError;
        }
        if (!hub->calls.open(hub->calls.context, asked->client, device->key, channels,
                             HUB_RING_FRAMES)) {
            return kAudioHardwareUnspecifiedError;
        }
        client->open[d] = true;
        const struct audio_opened opened = {channels, HUB_RING_FRAMES};
        return add(asked, &opened, sizeof opened);
    }
    case AUDIO_MESSAGE_CLOSE:
        if (!client->open[d]) {
            return kAudioHardwareIllegalOperationError;
        }
        stop(hub, asked->client, device);
        hub->calls.close(hub->calls.context, asked->client, device->key);
        client->open[d] = false;
        return kAudioHardwareNoError;
    case AUDIO_MESSAGE_START:
        if (!client->open[d]) {
            return kAudioHardwareIllegalOperationError;
        }
        if (is_taken(device, asked->client)) {
            return kAudioDevicePermissionsError;
        }
        if (client->running[d]) {
            return kAudioHardwareNoError;
        }
        if (!hub->calls.start(hub->calls.context, asked->client, device->key, frames)) {
            return kAudioHardwareUnspecifiedError;
        }
        set_running(hub, asked->client, device, true);
        return kAudioHardwareNoError;
    default:
        stop(hub, asked->client, device);
        return kAudioHardwareNoError;
    }
}

// ---- messages

static OSStatus answer(struct asked *asked, const struct audio_message *question)
{
    OSStatus status;
    switch (question->kind) {
    case AUDIO_MESSAGE_HELLO:
        asked->hub->clients[asked->client].hello = true;
        return kAudioHardwareNoError;
    case AUDIO_MESSAGE_SETTABLE: {
        status = get(asked);
        // What is missing is the value to convert, not the property.
        status = status == kAudioHardwareBadPropertySizeError ? kAudioHardwareNoError : status;
        asked->size = 0;
        return status == kAudioHardwareNoError ? number(asked, asked->settable) : status;
    }
    case AUDIO_MESSAGE_SIZE: {
        status = get(asked);
        const uint32_t size = status == kAudioHardwareNoError ? asked->size : sizeof(float);
        status = status == kAudioHardwareBadPropertySizeError ? kAudioHardwareNoError : status;
        asked->size = 0;
        return status == kAudioHardwareNoError ? number(asked, size) : status;
    }
    case AUDIO_MESSAGE_GET:
        status = get(asked);
        if (status != kAudioHardwareNoError || asked->size <= question->room) {
            return status;
        }
        // Of a list, as many items as there is room for.
        if (asked->item == 0 || asked->item == asked->size) {
            return kAudioHardwareBadPropertySizeError;
        }
        asked->size = question->room - question->room % asked->item;
        return kAudioHardwareNoError;
    case AUDIO_MESSAGE_SET:
        status = set(asked);
        asked->size = 0;
        return status;
    default:
        return move(asked, question->kind);
    }
}

size_t hub_answer(struct hub *hub, uint32_t client, const void *question, size_t size, void *to)
{
    struct audio_message head;
    const void *qualifier, *value;
    if (!audio_message_read(question, size, &head, &qualifier, &value) ||
        head.kind == AUDIO_MESSAGE_NOTICE ||
        (head.kind != AUDIO_MESSAGE_HELLO && !hub->clients[client].hello)) {
        return 0;
    }
    struct asked asked;
    asked.hub = hub;
    asked.client = client;
    asked.address = head.address;
    asked.qualifier = qualifier;
    asked.qualifier_size = head.qualifier_size;
    asked.given = value;
    asked.given_size = head.value_size;
    asked.settable = false;
    asked.size = asked.item = 0;
    head.status = answer(&asked, &head);
    head.qualifier_size = 0;
    head.value_size = head.status == kAudioHardwareNoError ? asked.size : 0;
    return audio_message_write(to, &head, NULL, asked.value);
}
