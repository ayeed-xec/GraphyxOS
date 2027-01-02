// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The functions from before there were objects. A channel is an element, and input or output is a
// scope.

#include <CoreAudio/CoreAudio.h>

#include "listeners.h"

static AudioObjectPropertyAddress address_of(AudioObjectPropertySelector selector, UInt32 channel,
                                             Boolean input)
{
    AudioObjectPropertyScope scope =
        input ? kAudioObjectPropertyScopeInput : kAudioObjectPropertyScopeOutput;
    if (input == kAudioPropertyWildcardSection) {
        scope = kAudioObjectPropertyScopeWildcard;
    }
    return (AudioObjectPropertyAddress){selector, scope, channel};
}

static OSStatus info(AudioObjectID object, const AudioObjectPropertyAddress *address, UInt32 *size,
                     Boolean *writable)
{
    Boolean settable;
    OSStatus status = AudioObjectIsPropertySettable(object, address, &settable);
    if (status == kAudioHardwareNoError && size != NULL) {
        status = AudioObjectGetPropertyDataSize(object, address, 0, NULL, size);
    }
    if (status == kAudioHardwareNoError && writable != NULL) {
        *writable = settable;
    }
    return status;
}

// Changes of these properties are told for the whole device, and who listens for one section of
// it hears of them.
static AudioObjectPropertyAddress listening_address(AudioObjectPropertySelector selector,
                                                    UInt32 channel, Boolean input)
{
    AudioObjectPropertyAddress address = address_of(selector, channel, input);
    switch (selector) {
    case kAudioDevicePropertyVolumeScalar:
    case kAudioDevicePropertyVolumeDecibels:
    case kAudioDevicePropertyMute:
        break;
    default:
        address.mScope = kAudioObjectPropertyScopeWildcard;
        break;
    }
    return address;
}

// ---- the system

static AudioObjectPropertyAddress system_address(AudioHardwarePropertyID property)
{
    return (AudioObjectPropertyAddress){property, kAudioObjectPropertyScopeGlobal,
                                        kAudioObjectPropertyElementMain};
}

OSStatus AudioHardwareGetPropertyInfo(AudioHardwarePropertyID inPropertyID,
                                      UInt32 *outPropertyDataSize, Boolean *outWritable)
{
    const AudioObjectPropertyAddress address = system_address(inPropertyID);
    return info(kAudioObjectSystemObject, &address, outPropertyDataSize, outWritable);
}

OSStatus AudioHardwareGetProperty(AudioHardwarePropertyID inPropertyID, UInt32 *ioPropertyDataSize,
                                  void *outPropertyData)
{
    const AudioObjectPropertyAddress address = system_address(inPropertyID);
    return AudioObjectGetPropertyData(kAudioObjectSystemObject, &address, 0, NULL,
                                      ioPropertyDataSize, outPropertyData);
}

OSStatus AudioHardwareSetProperty(AudioHardwarePropertyID inPropertyID, UInt32 inPropertyDataSize,
                                  const void *inPropertyData)
{
    const AudioObjectPropertyAddress address = system_address(inPropertyID);
    return AudioObjectSetPropertyData(kAudioObjectSystemObject, &address, 0, NULL,
                                      inPropertyDataSize, inPropertyData);
}

static struct listener hardware_listener(AudioHardwarePropertyID property,
                                         AudioHardwarePropertyListenerProc proc, void *data)
{
    return (struct listener){.kind = LISTENER_HARDWARE,
                             .object = kAudioObjectSystemObject,
                             .address = system_address(property),
                             .proc = (const void *)proc,
                             .data = data};
}

OSStatus AudioHardwareAddPropertyListener(AudioHardwarePropertyID inPropertyID,
                                          AudioHardwarePropertyListenerProc inProc,
                                          void *inClientData)
{
    if (inProc == NULL) {
        return kAudioHardwareIllegalOperationError;
    }
    const struct listener listener = hardware_listener(inPropertyID, inProc, inClientData);
    return notices_begin() ? listeners_add(&listener) : kAudioHardwareUnspecifiedError;
}

OSStatus AudioHardwareRemovePropertyListener(AudioHardwarePropertyID inPropertyID,
                                             AudioHardwarePropertyListenerProc inProc)
{
    const struct listener listener = hardware_listener(inPropertyID, inProc, NULL);
    return listeners_remove(&listener, true);
}

// ---- devices

OSStatus AudioDeviceGetPropertyInfo(AudioDeviceID inDevice, UInt32 inChannel, Boolean isInput,
                                    AudioDevicePropertyID inPropertyID, UInt32 *outPropertyDataSize,
                                    Boolean *outWritable)
{
    const AudioObjectPropertyAddress address = address_of(inPropertyID, inChannel, isInput);
    return info(inDevice, &address, outPropertyDataSize, outWritable);
}

OSStatus AudioDeviceGetProperty(AudioDeviceID inDevice, UInt32 inChannel, Boolean isInput,
                                AudioDevicePropertyID inPropertyID, UInt32 *ioPropertyDataSize,
                                void *outPropertyData)
{
    const AudioObjectPropertyAddress address = address_of(inPropertyID, inChannel, isInput);
    return AudioObjectGetPropertyData(inDevice, &address, 0, NULL, ioPropertyDataSize,
                                      outPropertyData);
}

// The time was for changes in the future, which no device ever had to support: it is now.
OSStatus AudioDeviceSetProperty(AudioDeviceID inDevice, const AudioTimeStamp *inWhen,
                                UInt32 inChannel, Boolean isInput,
                                AudioDevicePropertyID inPropertyID, UInt32 inPropertyDataSize,
                                const void *inPropertyData)
{
    (void)inWhen;
    const AudioObjectPropertyAddress address = address_of(inPropertyID, inChannel, isInput);
    return AudioObjectSetPropertyData(inDevice, &address, 0, NULL, inPropertyDataSize,
                                      inPropertyData);
}

static OSStatus listen(enum listener_kind kind, AudioObjectID object, UInt32 channel, Boolean input,
                       AudioObjectPropertySelector property, const void *proc, void *data, bool add)
{
    if (proc == NULL) {
        return kAudioHardwareIllegalOperationError;
    }
    const struct listener listener = {.kind = kind,
                                      .object = object,
                                      .address = listening_address(property, channel, input),
                                      .proc = proc,
                                      .data = data};
    if (!add) {
        return listeners_remove(&listener, true);
    }
    UInt32 value, size = sizeof value;
    const AudioObjectPropertyAddress class = system_address(kAudioObjectPropertyClass);
    const OSStatus status = AudioObjectGetPropertyData(object, &class, 0, NULL, &size, &value);
    return status == kAudioHardwareNoError ? listeners_add(&listener) : status;
}

OSStatus AudioDeviceAddPropertyListener(AudioDeviceID inDevice, UInt32 inChannel, Boolean isInput,
                                        AudioDevicePropertyID inPropertyID,
                                        AudioDevicePropertyListenerProc inProc, void *inClientData)
{
    return listen(LISTENER_DEVICE, inDevice, inChannel, isInput, inPropertyID, (const void *)inProc,
                  inClientData, true);
}

OSStatus AudioDeviceRemovePropertyListener(AudioDeviceID inDevice, UInt32 inChannel,
                                           Boolean isInput, AudioDevicePropertyID inPropertyID,
                                           AudioDevicePropertyListenerProc inProc)
{
    return listen(LISTENER_DEVICE, inDevice, inChannel, isInput, inPropertyID, (const void *)inProc,
                  NULL, false);
}

// ---- streams, which have one scope

static AudioObjectPropertyAddress stream_address(AudioDevicePropertyID property, UInt32 channel)
{
    return (AudioObjectPropertyAddress){property, kAudioObjectPropertyScopeGlobal, channel};
}

OSStatus AudioStreamGetPropertyInfo(AudioStreamID inStream, UInt32 inChannel,
                                    AudioDevicePropertyID inPropertyID, UInt32 *outPropertyDataSize,
                                    Boolean *outWritable)
{
    const AudioObjectPropertyAddress address = stream_address(inPropertyID, inChannel);
    return info(inStream, &address, outPropertyDataSize, outWritable);
}

OSStatus AudioStreamGetProperty(AudioStreamID inStream, UInt32 inChannel,
                                AudioDevicePropertyID inPropertyID, UInt32 *ioPropertyDataSize,
                                void *outPropertyData)
{
    const AudioObjectPropertyAddress address = stream_address(inPropertyID, inChannel);
    return AudioObjectGetPropertyData(inStream, &address, 0, NULL, ioPropertyDataSize,
                                      outPropertyData);
}

OSStatus AudioStreamSetProperty(AudioStreamID inStream, const AudioTimeStamp *inWhen,
                                UInt32 inChannel, AudioDevicePropertyID inPropertyID,
                                UInt32 inPropertyDataSize, const void *inPropertyData)
{
    (void)inWhen;
    const AudioObjectPropertyAddress address = stream_address(inPropertyID, inChannel);
    return AudioObjectSetPropertyData(inStream, &address, 0, NULL, inPropertyDataSize,
                                      inPropertyData);
}

OSStatus AudioStreamAddPropertyListener(AudioStreamID inStream, UInt32 inChannel,
                                        AudioDevicePropertyID inPropertyID,
                                        AudioStreamPropertyListenerProc inProc, void *inClientData)
{
    return listen(LISTENER_STREAM, inStream, inChannel, kAudioPropertyWildcardSection, inPropertyID,
                  (const void *)inProc, inClientData, true);
}

OSStatus AudioStreamRemovePropertyListener(AudioStreamID inStream, UInt32 inChannel,
                                           AudioDevicePropertyID inPropertyID,
                                           AudioStreamPropertyListenerProc inProc)
{
    return listen(LISTENER_STREAM, inStream, inChannel, kAudioPropertyWildcardSection, inPropertyID,
                  (const void *)inProc, NULL, false);
}
