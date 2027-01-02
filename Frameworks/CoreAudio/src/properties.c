// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Objects and their properties. The service knows them; here its values get the form that programs
// expect: strings of CoreFoundation, lists of buffers, sizes in bytes. A few properties belong to
// the program itself, and the service never hears of them.

#include <CoreAudio/CoreAudio.h>
#include <CoreFoundation/CFString.h>
#include <stdatomic.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef __BLOCKS__
#include <Block.h>
#endif

#include "client.h"
#include "io.h"
#include "listeners.h"

#define TEXT 4096u // bytes of a string that goes to or comes from the service
#define STREAMS 64u

// ---- strings

static bool is_string(AudioObjectPropertySelector selector)
{
    switch (selector) {
    case kAudioObjectPropertyName:
    case kAudioObjectPropertyModelName:
    case kAudioObjectPropertyManufacturer:
    case kAudioObjectPropertyElementName:
    case kAudioObjectPropertyElementCategoryName:
    case kAudioObjectPropertyElementNumberName:
    case kAudioObjectPropertySerialNumber:
    case kAudioObjectPropertyFirmwareVersion:
    case kAudioDevicePropertyDeviceUID:
    case kAudioDevicePropertyModelUID:
    case kAudioDevicePropertyConfigurationApplication:
        return true;
    default:
        return false;
    }
}

// The names from before CFString: bytes with a 0 behind them.
static bool is_old_string(AudioObjectPropertySelector selector)
{
    return selector == kAudioDevicePropertyDeviceName ||
           selector == kAudioDevicePropertyDeviceManufacturer;
}

// Whether the qualifier is a string.
static bool is_by_string(AudioObjectPropertySelector selector)
{
    switch (selector) {
    case kAudioHardwarePropertyTranslateUIDToDevice:
    case kAudioHardwarePropertyTranslateBundleIDToPlugIn:
    case kAudioHardwarePropertyTranslateBundleIDToTransportManager:
    case kAudioHardwarePropertyTranslateUIDToBox:
    case kAudioHardwarePropertyTranslateUIDToClockDevice:
    case kAudioHardwarePropertyTranslateUIDToTap:
        return true;
    default:
        return false;
    }
}

// Whether what the program gives with the question is a value to convert.
static bool is_conversion(AudioObjectPropertySelector selector)
{
    switch (selector) {
    case kAudioDevicePropertyVolumeScalarToDecibels:
    case kAudioDevicePropertyVolumeDecibelsToScalar:
    case kAudioLevelControlPropertyConvertScalarToDecibels:
    case kAudioLevelControlPropertyConvertDecibelsToScalar:
        return true;
    default:
        return false;
    }
}

static OSStatus bytes_of_string(CFStringRef string, char bytes[TEXT], UInt32 *size)
{
    if (string == NULL || CFGetTypeID(string) != CFStringGetTypeID()) {
        return kAudioHardwareIllegalOperationError;
    }
    if (!CFStringGetCString(string, bytes, TEXT, kCFStringEncodingUTF8)) {
        return kAudioHardwareBadPropertySizeError;
    }
    *size = (UInt32)strlen(bytes);
    return kAudioHardwareNoError;
}

static OSStatus get_string(AudioObjectID object, const AudioObjectPropertyAddress *address,
                           UInt32 *size, void *data)
{
    char bytes[TEXT];
    UInt32 length = sizeof bytes;
    if (*size < sizeof(CFStringRef)) {
        return kAudioHardwareBadPropertySizeError;
    }
    const OSStatus status =
        client_ask(AUDIO_MESSAGE_GET, object, address, 0, NULL, 0, NULL, &length, bytes);
    if (status != kAudioHardwareNoError) {
        return status;
    }
    // The program releases it.
    const CFStringRef string =
        CFStringCreateWithBytes(NULL, (const UInt8 *)bytes, length, kCFStringEncodingUTF8, false);
    if (string == NULL) {
        return kAudioHardwareUnspecifiedError;
    }
    memcpy(data, &string, sizeof string);
    *size = sizeof string;
    return status;
}

static OSStatus get_old_string(AudioObjectID object, const AudioObjectPropertyAddress *address,
                               UInt32 *size, char *data)
{
    char bytes[TEXT];
    UInt32 length = sizeof bytes - 1;
    const OSStatus status =
        client_ask(AUDIO_MESSAGE_GET, object, address, 0, NULL, 0, NULL, &length, bytes);
    if (status != kAudioHardwareNoError) {
        return status;
    }
    bytes[length++] = 0;
    if (*size < length) {
        return kAudioHardwareBadPropertySizeError;
    }
    memcpy(data, bytes, length);
    *size = length;
    return status;
}

// ---- buffers

static OSStatus channels_of(AudioObjectID object, AudioObjectPropertyScope scope,
                            uint32_t channels[STREAMS], UInt32 *count)
{
    UInt32 size = STREAMS * sizeof *channels;
    const OSStatus status =
        client_get(object, kAudioDevicePropertyStreamConfiguration, scope, &size, channels);
    *count = status == kAudioHardwareNoError ? size / (UInt32)sizeof *channels : 0;
    return status;
}

static OSStatus get_configuration(AudioObjectID object, const AudioObjectPropertyAddress *address,
                                  UInt32 *size, AudioBufferList *list)
{
    uint32_t channels[STREAMS];
    UInt32 count, frames = 0, frames_size = sizeof frames;
    OSStatus status = channels_of(object, address->mScope, channels, &count);
    if (status != kAudioHardwareNoError) {
        return status;
    }
    const UInt32 needed =
        (UInt32)(offsetof(AudioBufferList, mBuffers) + count * sizeof(AudioBuffer));
    if (list == NULL) {
        *size = needed;
        return status;
    }
    if (*size < needed) {
        return kAudioHardwareBadPropertySizeError;
    }
    status = client_get(object, kAudioDevicePropertyBufferFrameSize,
                        kAudioObjectPropertyScopeGlobal, &frames_size, &frames);
    list->mNumberBuffers = count;
    for (UInt32 s = 0; s < count; s++) {
        list->mBuffers[s] =
            (AudioBuffer){.mNumberChannels = channels[s],
                          .mDataByteSize = channels[s] * frames * (UInt32)sizeof(float)};
    }
    *size = needed;
    return status;
}

// The size of a buffer in bytes means the first stream.
static OSStatus frame_bytes(AudioObjectID object, AudioObjectPropertyScope scope, UInt32 *bytes)
{
    uint32_t channels[STREAMS];
    UInt32 count;
    const OSStatus status = channels_of(object, scope, channels, &count);
    if (status != kAudioHardwareNoError) {
        return status;
    }
    *bytes = count > 0 ? channels[0] * (UInt32)sizeof(float) : 0;
    return count > 0 ? status : kAudioHardwareUnknownPropertyError;
}

static OSStatus get_buffer_size(AudioObjectID object, const AudioObjectPropertyAddress *address,
                                void *value)
{
    UInt32 bytes;
    OSStatus status = frame_bytes(object, address->mScope, &bytes);
    if (status != kAudioHardwareNoError) {
        return status;
    }
    if (address->mSelector == kAudioDevicePropertyBufferSize) {
        UInt32 frames = 0, size = sizeof frames;
        status = client_get(object, kAudioDevicePropertyBufferFrameSize,
                            kAudioObjectPropertyScopeGlobal, &size, &frames);
        frames *= bytes;
        memcpy(value, &frames, sizeof frames);
        return status;
    }
    AudioValueRange range = {0, 0};
    UInt32 size = sizeof range;
    status = client_get(object, kAudioDevicePropertyBufferFrameSizeRange,
                        kAudioObjectPropertyScopeGlobal, &size, &range);
    range.mMinimum *= bytes;
    range.mMaximum *= bytes;
    memcpy(value, &range, sizeof range);
    return status;
}

// ---- properties of the program itself

// Set by programs and read again; they change nothing. By their place in the two lists below.
static _Atomic uint32_t kept[3] = {1, 0, 0};
static const AudioObjectPropertySelector kept_selectors[3] = {
    kAudioHardwarePropertySleepingIsAllowed, kAudioHardwarePropertyUnloadingIsAllowed,
    kAudioHardwarePropertyPowerHint};

static int place_of_kept(AudioObjectPropertySelector selector)
{
    for (int k = 0; k < 3; k++) {
        if (kept_selectors[k] == selector) {
            return k;
        }
    }
    return -1;
}

// How large its value is, when the property is made here; 0 when it is not.
static UInt32 own_size(AudioObjectID object, AudioObjectPropertySelector selector, bool *settable)
{
    *settable = false;
    if (object == kAudioObjectSystemObject) {
        switch (selector) {
        case kAudioHardwarePropertyRunLoop:
            *settable = true;
            return sizeof(void *);
        case kAudioHardwarePropertyDeviceForUID:
            return sizeof(AudioValueTranslation);
        case kAudioHardwarePropertyProcessIsAudible:
        case kAudioHardwarePropertySleepingIsAllowed:
        case kAudioHardwarePropertyUnloadingIsAllowed:
        case kAudioHardwarePropertyPowerHint:
            *settable = true;
            return sizeof(UInt32);
        case kAudioHardwarePropertyProcessIsMain:
        case kAudioHardwarePropertyProcessIsMaster:
        case kAudioHardwarePropertyIsInitingOrExiting:
            return sizeof(UInt32);
        default:
            return 0;
        }
    }
    switch (selector) {
    case kAudioDevicePropertyBufferSize:
        *settable = true;
        return sizeof(UInt32);
    case kAudioDevicePropertyBufferSizeRange:
        return sizeof(AudioValueRange);
    default:
        return 0;
    }
}

static OSStatus device_for_uid(AudioValueTranslation *translation)
{
    if (translation->mInputDataSize != sizeof(CFStringRef) || translation->mInputData == NULL ||
        translation->mOutputDataSize < sizeof(AudioObjectID) || translation->mOutputData == NULL) {
        return kAudioHardwareBadPropertySizeError;
    }
    const AudioObjectPropertyAddress address = {kAudioHardwarePropertyTranslateUIDToDevice,
                                                kAudioObjectPropertyScopeGlobal,
                                                kAudioObjectPropertyElementMain};
    translation->mOutputDataSize = sizeof(AudioObjectID);
    return AudioObjectGetPropertyData(kAudioObjectSystemObject, &address, sizeof(CFStringRef),
                                      translation->mInputData, &translation->mOutputDataSize,
                                      translation->mOutputData);
}

static OSStatus get_own(AudioObjectID object, const AudioObjectPropertyAddress *address, void *data)
{
    UInt32 value = 0;
    switch (address->mSelector) {
    case kAudioHardwarePropertyRunLoop: {
        const void *loop = notices_run_loop();
        memcpy(data, &loop, sizeof loop);
        return kAudioHardwareNoError;
    }
    case kAudioHardwarePropertyDeviceForUID: {
        AudioValueTranslation translation;
        memcpy(&translation, data, sizeof translation);
        const OSStatus status = device_for_uid(&translation);
        memcpy(data, &translation, sizeof translation);
        return status;
    }
    case kAudioDevicePropertyBufferSize:
    case kAudioDevicePropertyBufferSizeRange:
        return get_buffer_size(object, address, data);
    case kAudioHardwarePropertyProcessIsAudible:
        value = io_audible();
        break;
    case kAudioHardwarePropertyProcessIsMain:
    case kAudioHardwarePropertyProcessIsMaster:
        value = 1;
        break;
    case kAudioHardwarePropertyIsInitingOrExiting:
        break;
    default:
        value = atomic_load(&kept[place_of_kept(address->mSelector)]);
        break;
    }
    memcpy(data, &value, sizeof value);
    return kAudioHardwareNoError;
}

static OSStatus set_own(AudioObjectID object, const AudioObjectPropertyAddress *address,
                        const void *data)
{
    if (address->mSelector == kAudioHardwarePropertyRunLoop) {
        const void *loop;
        memcpy(&loop, data, sizeof loop);
        return notices_set_run_loop(loop);
    }
    UInt32 value;
    memcpy(&value, data, sizeof value);
    if (address->mSelector == kAudioDevicePropertyBufferSize) {
        UInt32 bytes;
        const OSStatus status = frame_bytes(object, address->mScope, &bytes);
        if (status != kAudioHardwareNoError) {
            return status;
        }
        const AudioObjectPropertyAddress frames = {kAudioDevicePropertyBufferFrameSize,
                                                   address->mScope, address->mElement};
        value /= bytes;
        return AudioObjectSetPropertyData(object, &frames, 0, NULL, sizeof value, &value);
    }
    if (address->mSelector == kAudioHardwarePropertyProcessIsAudible) {
        io_set_audible(value != 0);
    }
    else {
        atomic_store(&kept[place_of_kept(address->mSelector)], value);
    }
    return kAudioHardwareNoError;
}

// Which streams a callback uses. The structure says itself how many there are.
static OSStatus stream_usage(AudioObjectID object, const AudioObjectPropertyAddress *address,
                             bool set, UInt32 *size, void *data)
{
    uint32_t channels[STREAMS];
    UInt32 count;
    const OSStatus status = channels_of(object, address->mScope, channels, &count);
    if (status != kAudioHardwareNoError) {
        return status;
    }
    const size_t head = offsetof(AudioHardwareIOProcStreamUsage, mStreamIsOn);
    const UInt32 needed = (UInt32)(head + count * sizeof(UInt32));
    if (data == NULL || (!set && *size < needed)) {
        *size = needed;
        return data == NULL ? status : kAudioHardwareBadPropertySizeError;
    }
    AudioHardwareIOProcStreamUsage usage;
    if (*size < head) {
        return kAudioHardwareBadPropertySizeError;
    }
    memcpy(&usage, data, head);
    if (set &&
        (usage.mNumberStreams > count || *size < head + usage.mNumberStreams * sizeof(UInt32))) {
        return kAudioHardwareBadPropertySizeError;
    }
    usage.mNumberStreams = set ? usage.mNumberStreams : count;
    UInt32 on[STREAMS] = {0};
    if (set) {
        memcpy(on, (const uint8_t *)data + head, usage.mNumberStreams * sizeof(UInt32));
    }
    const OSStatus done =
        io_usage(object, (AudioDeviceIOProcID)(uintptr_t)usage.mIOProc,
                 address->mScope == kAudioObjectPropertyScopeInput, set, usage.mNumberStreams, on);
    if (done == kAudioHardwareNoError && !set) {
        memcpy(data, &usage, head);
        memcpy((uint8_t *)data + head, on, count * sizeof(UInt32));
        *size = needed;
    }
    return done;
}

// ---- what programs call

Boolean AudioObjectHasProperty(AudioObjectID inObjectID,
                               const AudioObjectPropertyAddress *inAddress)
{
    Boolean settable;
    return AudioObjectIsPropertySettable(inObjectID, inAddress, &settable) == kAudioHardwareNoError;
}

OSStatus AudioObjectIsPropertySettable(AudioObjectID inObjectID,
                                       const AudioObjectPropertyAddress *inAddress,
                                       Boolean *outIsSettable)
{
    if (inAddress == NULL || outIsSettable == NULL) {
        return kAudioHardwareIllegalOperationError;
    }
    bool settable;
    const AudioObjectPropertySelector selector = inAddress->mSelector;
    if (own_size(inObjectID, selector, &settable) != 0) {
        *outIsSettable = settable;
        UInt32 bytes;
        return inObjectID == kAudioObjectSystemObject
                   ? kAudioHardwareNoError
                   : frame_bytes(inObjectID, inAddress->mScope, &bytes);
    }
    if (selector == kAudioDevicePropertyIOProcStreamUsage) {
        UInt32 size = 0;
        *outIsSettable = true;
        return stream_usage(inObjectID, inAddress, false, &size, NULL);
    }
    UInt32 value = 0, size = sizeof value;
    const OSStatus status =
        client_ask(AUDIO_MESSAGE_SETTABLE, inObjectID, inAddress, 0, NULL, 0, NULL, &size, &value);
    *outIsSettable = status == kAudioHardwareNoError && value != 0;
    return status;
}

OSStatus AudioObjectGetPropertyDataSize(AudioObjectID inObjectID,
                                        const AudioObjectPropertyAddress *inAddress,
                                        UInt32 inQualifierDataSize, const void *inQualifierData,
                                        UInt32 *outDataSize)
{
    if (inAddress == NULL || outDataSize == NULL) {
        return kAudioHardwareIllegalOperationError;
    }
    *outDataSize = 0;
    bool settable;
    const AudioObjectPropertySelector selector = inAddress->mSelector;
    const UInt32 own = own_size(inObjectID, selector, &settable);
    if (own != 0) {
        Boolean nothing;
        const OSStatus status = AudioObjectIsPropertySettable(inObjectID, inAddress, &nothing);
        *outDataSize = status == kAudioHardwareNoError ? own : 0;
        return status;
    }
    if (selector == kAudioDevicePropertyStreamConfiguration) {
        return get_configuration(inObjectID, inAddress, outDataSize, NULL);
    }
    if (selector == kAudioDevicePropertyIOProcStreamUsage) {
        return stream_usage(inObjectID, inAddress, false, outDataSize, NULL);
    }
    // A qualifier that is a string does not change the size.
    const bool by_string = is_by_string(selector);
    UInt32 value = 0, size = sizeof value;
    const OSStatus status =
        client_ask(AUDIO_MESSAGE_SIZE, inObjectID, inAddress, by_string ? 0 : inQualifierDataSize,
                   by_string ? NULL : inQualifierData, 0, NULL, &size, &value);
    if (status == kAudioHardwareNoError) {
        *outDataSize = is_string(selector) ? (UInt32)sizeof(CFStringRef)
                                           : value + (is_old_string(selector) ? 1 : 0);
    }
    return status;
}

OSStatus AudioObjectGetPropertyData(AudioObjectID inObjectID,
                                    const AudioObjectPropertyAddress *inAddress,
                                    UInt32 inQualifierDataSize, const void *inQualifierData,
                                    UInt32 *ioDataSize, void *outData)
{
    if (inAddress == NULL || ioDataSize == NULL || (outData == NULL && *ioDataSize > 0) ||
        (inQualifierData == NULL && inQualifierDataSize > 0)) {
        return kAudioHardwareIllegalOperationError;
    }
    bool settable;
    const AudioObjectPropertySelector selector = inAddress->mSelector;
    const UInt32 own = own_size(inObjectID, selector, &settable);
    if (own != 0) {
        if (*ioDataSize < own) {
            return kAudioHardwareBadPropertySizeError;
        }
        *ioDataSize = own;
        return get_own(inObjectID, inAddress, outData);
    }
    if (selector == kAudioDevicePropertyStreamConfiguration && outData != NULL) {
        return get_configuration(inObjectID, inAddress, ioDataSize, outData);
    }
    if (selector == kAudioDevicePropertyIOProcStreamUsage && outData != NULL) {
        return stream_usage(inObjectID, inAddress, false, ioDataSize, outData);
    }
    if (is_string(selector)) {
        return get_string(inObjectID, inAddress, ioDataSize, outData);
    }
    if (is_old_string(selector)) {
        return get_old_string(inObjectID, inAddress, ioDataSize, outData);
    }
    char bytes[TEXT];
    if (is_by_string(selector)) {
        if (inQualifierDataSize != sizeof(CFStringRef)) {
            return kAudioHardwareBadPropertySizeError;
        }
        CFStringRef string;
        memcpy(&string, inQualifierData, sizeof string);
        const OSStatus status = bytes_of_string(string, bytes, &inQualifierDataSize);
        if (status != kAudioHardwareNoError) {
            return status;
        }
        inQualifierData = bytes;
    }
    const bool conversion = is_conversion(selector);
    return client_ask(AUDIO_MESSAGE_GET, inObjectID, inAddress, inQualifierDataSize,
                      inQualifierData, conversion ? *ioDataSize : 0, conversion ? outData : NULL,
                      ioDataSize, outData);
}

OSStatus AudioObjectSetPropertyData(AudioObjectID inObjectID,
                                    const AudioObjectPropertyAddress *inAddress,
                                    UInt32 inQualifierDataSize, const void *inQualifierData,
                                    UInt32 inDataSize, const void *inData)
{
    if (inAddress == NULL || (inData == NULL && inDataSize > 0) ||
        (inQualifierData == NULL && inQualifierDataSize > 0)) {
        return kAudioHardwareIllegalOperationError;
    }
    bool settable;
    const AudioObjectPropertySelector selector = inAddress->mSelector;
    const UInt32 own = own_size(inObjectID, selector, &settable);
    if (own != 0) {
        if (!settable) {
            return kAudioHardwareIllegalOperationError;
        }
        return inDataSize == own ? set_own(inObjectID, inAddress, inData)
                                 : kAudioHardwareBadPropertySizeError;
    }
    if (selector == kAudioDevicePropertyIOProcStreamUsage) {
        // Only read, as it is set.
        return stream_usage(inObjectID, inAddress, true, &inDataSize, (void *)(uintptr_t)inData);
    }
    UInt32 size = 0;
    const OSStatus status =
        client_ask(AUDIO_MESSAGE_SET, inObjectID, inAddress, inQualifierDataSize, inQualifierData,
                   inDataSize, inData, &size, NULL);
    if (status == kAudioHardwareNoError && selector == kAudioDevicePropertyBufferFrameSize) {
        io_frames_changed(inObjectID);
    }
    return status;
}

// There are properties that come later, so only the object has to be there.
static OSStatus check_listening(AudioObjectID object, const AudioObjectPropertyAddress *address,
                                const void *listener)
{
    if (address == NULL || listener == NULL) {
        return kAudioHardwareIllegalOperationError;
    }
    if (object == kAudioObjectSystemObject) {
        // Also before the service runs: then they hear when it does.
        return notices_begin() ? kAudioHardwareNoError : kAudioHardwareUnspecifiedError;
    }
    UInt32 value, size = sizeof value;
    return client_get(object, kAudioObjectPropertyClass, kAudioObjectPropertyScopeGlobal, &size,
                      &value);
}

OSStatus AudioObjectAddPropertyListener(AudioObjectID inObjectID,
                                        const AudioObjectPropertyAddress *inAddress,
                                        AudioObjectPropertyListenerProc inListener,
                                        void *inClientData)
{
    const OSStatus status = check_listening(inObjectID, inAddress, (const void *)inListener);
    return status != kAudioHardwareNoError
               ? status
               : listeners_add(&(struct listener){.kind = LISTENER_PROC,
                                                  .object = inObjectID,
                                                  .address = *inAddress,
                                                  .proc = (const void *)inListener,
                                                  .data = inClientData});
}

OSStatus AudioObjectRemovePropertyListener(AudioObjectID inObjectID,
                                           const AudioObjectPropertyAddress *inAddress,
                                           AudioObjectPropertyListenerProc inListener,
                                           void *inClientData)
{
    if (inAddress == NULL || inListener == NULL) {
        return kAudioHardwareIllegalOperationError;
    }
    return listeners_remove(&(struct listener){.kind = LISTENER_PROC,
                                               .object = inObjectID,
                                               .address = *inAddress,
                                               .proc = (const void *)inListener,
                                               .data = inClientData},
                            false);
}

#ifdef __BLOCKS__
OSStatus AudioObjectAddPropertyListenerBlock(AudioObjectID inObjectID,
                                             const AudioObjectPropertyAddress *inAddress,
                                             dispatch_queue_t inDispatchQueue,
                                             AudioObjectPropertyListenerBlock inListener)
{
    OSStatus status = check_listening(inObjectID, inAddress, (const void *)inListener);
    if (status != kAudioHardwareNoError) {
        return status;
    }
    // The same block, copied twice, is the same when it is on the heap. Programs that want to
    // remove it have to keep such a copy.
    const AudioObjectPropertyListenerBlock block = Block_copy(inListener);
    status = listeners_add(&(struct listener){.kind = LISTENER_BLOCK,
                                              .object = inObjectID,
                                              .address = *inAddress,
                                              .proc = (const void *)block,
                                              .queue = inDispatchQueue});
    Block_release(block);
    return status;
}

OSStatus AudioObjectRemovePropertyListenerBlock(AudioObjectID inObjectID,
                                                const AudioObjectPropertyAddress *inAddress,
                                                dispatch_queue_t inDispatchQueue,
                                                AudioObjectPropertyListenerBlock inListener)
{
    if (inAddress == NULL || inListener == NULL) {
        return kAudioHardwareIllegalOperationError;
    }
    return listeners_remove(&(struct listener){.kind = LISTENER_BLOCK,
                                               .object = inObjectID,
                                               .address = *inAddress,
                                               .proc = (const void *)inListener,
                                               .queue = inDispatchQueue},
                            false);
}
#endif

static void show_code(const char *what, UInt32 code)
{
    char letters[5] = {0};
    for (int i = 0; i < 4; i++) {
        const char letter = (char)(code >> (24 - 8 * i));
        letters[i] = letter >= ' ' && letter <= '~' ? letter : '?';
    }
    printf("%s: '%s'\n", what, letters);
}

void AudioObjectShow(AudioObjectID inObjectID)
{
    printf("AudioObject %u\n", (unsigned)inObjectID);
    UInt32 value, size = sizeof value;
    const AudioObjectPropertyScope global = kAudioObjectPropertyScopeGlobal;
    if (client_get(inObjectID, kAudioObjectPropertyClass, global, &size, &value) !=
        kAudioHardwareNoError) {
        printf("  there is none\n");
        return;
    }
    show_code("  class", value);
    size = sizeof value;
    if (client_get(inObjectID, kAudioObjectPropertyOwner, global, &size, &value) ==
        kAudioHardwareNoError) {
        printf("  owner: %u\n", (unsigned)value);
    }
    char text[TEXT];
    size = sizeof text;
    if (client_get(inObjectID, kAudioObjectPropertyName, global, &size, text) ==
        kAudioHardwareNoError) {
        printf("  name: %.*s\n", (int)size, text);
    }
}

OSStatus AudioHardwareUnload(void)
{
    io_unload();
    listeners_remove_all();
    return kAudioHardwareNoError;
}

OSStatus AudioHardwareCreateAggregateDevice(CFDictionaryRef inDescription,
                                            AudioObjectID *outDeviceID)
{
    (void)inDescription;
    if (outDeviceID != NULL) {
        *outDeviceID = kAudioObjectUnknown;
    }
    return kAudioHardwareUnsupportedOperationError;
}

OSStatus AudioHardwareDestroyAggregateDevice(AudioObjectID inDeviceID)
{
    (void)inDeviceID;
    return kAudioHardwareUnsupportedOperationError; // none can have been made
}
