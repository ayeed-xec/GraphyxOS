// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors
//
// The names that CoreAudio had before its objects, which old programs still use. Names and types
// are those of Apple's documentation; where the numbers come from, Docs/spec/audio.md says
// (ADR-1257).

#ifndef COREAUDIO_AUDIOHARDWAREDEPRECATED_H
#define COREAUDIO_AUDIOHARDWAREDEPRECATED_H

#include <CoreAudio/AudioHardware.h>
#include <CoreAudio/AudioHardwareBase.h>

CF_EXTERN_C_BEGIN
CF_ASSUME_NONNULL_BEGIN

typedef AudioObjectID AudioDeviceID;
typedef AudioObjectID AudioStreamID;
typedef AudioObjectPropertySelector AudioHardwarePropertyID;
typedef AudioObjectPropertySelector AudioDevicePropertyID;

CF_ENUM(AudioObjectID) {
    kAudioDeviceUnknown = kAudioObjectUnknown,
    kAudioStreamUnknown = kAudioObjectUnknown,
};

CF_ENUM(AudioObjectPropertyScope) {
    kAudioDevicePropertyScopeInput = kAudioObjectPropertyScopeInput,
    kAudioDevicePropertyScopeOutput = kAudioObjectPropertyScopeOutput,
    kAudioDevicePropertyScopePlayThrough = kAudioObjectPropertyScopePlayThrough,
};

// The section was one byte then: 0 for output, 1 for input.
CF_ENUM(AudioObjectPropertySelector) {
    kAudioPropertyWildcardPropertyID = kAudioObjectPropertySelectorWildcard,
    kAudioPropertyWildcardSection = 0xFF,
    kAudioPropertyWildcardChannel = kAudioObjectPropertyElementWildcard,
};

// The mode of the run loop in which listeners were called.
#define kAudioHardwareRunLoopMode "com.apple.audio.CoreAudio"

CF_ENUM(AudioObjectPropertySelector) {
    kAudioHardwarePropertyRunLoop = 'rnlp',
    kAudioHardwarePropertyDeviceForUID = 'duid',
    kAudioHardwarePropertyPlugInForBundleID = 'pibi',
    kAudioHardwarePropertyProcessIsMaster = 'mast',
    kAudioHardwarePropertyBootChimeVolumeScalar = 'bbvs',
    kAudioHardwarePropertyBootChimeVolumeDecibels = 'bbvd',
    kAudioHardwarePropertyBootChimeVolumeRangeDecibels = 'bbd#',
    kAudioHardwarePropertyBootChimeVolumeScalarToDecibels = 'bv2d',
    kAudioHardwarePropertyBootChimeVolumeDecibelsToScalar = 'bd2v',
};

CF_ENUM(UInt32) {
    kAudioDeviceTransportTypeAutoAggregate = 'fgrp',
};

CF_ENUM(AudioObjectPropertySelector) {
    kAudioDevicePropertyVolumeDecibelsToScalarTransferFunction = 'vctf',
    kAudioDevicePropertyDriverShouldOwniSub = 'isub',
    kAudioDevicePropertyDeviceName = 'name',
    kAudioDevicePropertyDeviceNameCFString = kAudioObjectPropertyName,
    kAudioDevicePropertyDeviceManufacturer = 'makr',
    kAudioDevicePropertyDeviceManufacturerCFString = kAudioObjectPropertyManufacturer,
    kAudioDevicePropertyRegisterBufferList = 'rbuf',
    kAudioDevicePropertyBufferSize = 'bsiz',
    kAudioDevicePropertyBufferSizeRange = 'bsz#',
    kAudioDevicePropertyChannelName = 'chnm',
    kAudioDevicePropertyChannelNameCFString = kAudioObjectPropertyElementName,
    kAudioDevicePropertyChannelCategoryName = 'ccnm',
    kAudioDevicePropertyChannelCategoryNameCFString = kAudioObjectPropertyElementCategoryName,
    kAudioDevicePropertyChannelNumberName = 'cnnm',
    kAudioDevicePropertyChannelNumberNameCFString = kAudioObjectPropertyElementNumberName,
    kAudioDevicePropertySupportsMixing = 'mix?',
    kAudioDevicePropertyStreamFormat = 'sfmt',
    kAudioDevicePropertyStreamFormats = 'sfm#',
    kAudioDevicePropertyStreamFormatSupported = 'sfm?',
    kAudioDevicePropertyStreamFormatMatch = 'sfmm',
    kAudioDevicePropertyDataSourceNameForID = 'sscn',
    kAudioDevicePropertyClockSourceNameForID = 'cscn',
    kAudioDevicePropertyPlayThruDestinationNameForID = 'mddn',
    kAudioDevicePropertyChannelNominalLineLevelNameForID = 'cnlv',
    kAudioDevicePropertyHighPassFilterSettingNameForID = 'chip',
};

CF_ENUM(AudioObjectPropertySelector) {
    kAudioAggregateDevicePropertyMasterSubDevice = kAudioAggregateDevicePropertyMainSubDevice,
};

CF_ENUM(AudioObjectPropertySelector) {
    kAudioStreamPropertyOwningDevice = kAudioObjectPropertyOwner,
    kAudioStreamPropertyPhysicalFormats = 'pft#',
    kAudioStreamPropertyPhysicalFormatSupported = 'pft?',
    kAudioStreamPropertyPhysicalFormatMatch = 'pftm',
};

CF_ENUM(AudioClassID) {
    kAudioISubOwnerControlClassID = 'atch',
    kAudioBootChimeVolumeControlClassID = 'pram',
};

CF_ENUM(AudioObjectPropertySelector) {
    kAudioLevelControlPropertyDecibelsToScalarTransferFunction = 'lctf',
    kAudioControlPropertyVariant = 'cvar',
    kAudioClockSourceControlPropertyItemKind = kAudioSelectorControlPropertyItemKind,
};

typedef CF_ENUM(UInt32, AudioLevelControlTransferFunction) {
    kAudioLevelControlTranferFunctionLinear = 0,
    kAudioLevelControlTranferFunction1Over3 = 1,
    kAudioLevelControlTranferFunction1Over2 = 2,
    kAudioLevelControlTranferFunction3Over4 = 3,
    kAudioLevelControlTranferFunction3Over2 = 4,
    kAudioLevelControlTranferFunction2Over1 = 5,
    kAudioLevelControlTranferFunction3Over1 = 6,
    kAudioLevelControlTranferFunction4Over1 = 7,
    kAudioLevelControlTranferFunction5Over1 = 8,
    kAudioLevelControlTranferFunction6Over1 = 9,
    kAudioLevelControlTranferFunction7Over1 = 10,
    kAudioLevelControlTranferFunction8Over1 = 11,
    kAudioLevelControlTranferFunction9Over1 = 12,
    kAudioLevelControlTranferFunction10Over1 = 13,
    kAudioLevelControlTranferFunction11Over1 = 14,
    kAudioLevelControlTranferFunction12Over1 = 15,
};

typedef OSStatus (*AudioHardwarePropertyListenerProc)(AudioHardwarePropertyID inPropertyID,
                                                      void *_Nullable inClientData);
typedef OSStatus (*AudioDevicePropertyListenerProc)(AudioDeviceID inDevice, UInt32 inChannel,
                                                    Boolean isInput,
                                                    AudioDevicePropertyID inPropertyID,
                                                    void *_Nullable inClientData);
typedef OSStatus (*AudioStreamPropertyListenerProc)(AudioStreamID inStream, UInt32 inChannel,
                                                    AudioDevicePropertyID inPropertyID,
                                                    void *_Nullable inClientData);

OSStatus AudioHardwareAddRunLoopSource(CFRunLoopSourceRef inRunLoopSource);
OSStatus AudioHardwareRemoveRunLoopSource(CFRunLoopSourceRef inRunLoopSource);

OSStatus AudioHardwareGetPropertyInfo(AudioHardwarePropertyID inPropertyID,
                                      UInt32 *_Nullable outPropertyDataSize,
                                      Boolean *_Nullable outWritable);
OSStatus AudioHardwareGetProperty(AudioHardwarePropertyID inPropertyID, UInt32 *ioPropertyDataSize,
                                  void *outPropertyData);
OSStatus AudioHardwareSetProperty(AudioHardwarePropertyID inPropertyID, UInt32 inPropertyDataSize,
                                  const void *inPropertyData);
OSStatus AudioHardwareAddPropertyListener(AudioHardwarePropertyID inPropertyID,
                                          AudioHardwarePropertyListenerProc inProc,
                                          void *_Nullable inClientData);
OSStatus AudioHardwareRemovePropertyListener(AudioHardwarePropertyID inPropertyID,
                                             AudioHardwarePropertyListenerProc inProc);

OSStatus AudioDeviceGetPropertyInfo(AudioDeviceID inDevice, UInt32 inChannel, Boolean isInput,
                                    AudioDevicePropertyID inPropertyID,
                                    UInt32 *_Nullable outPropertyDataSize,
                                    Boolean *_Nullable outWritable);
OSStatus AudioDeviceGetProperty(AudioDeviceID inDevice, UInt32 inChannel, Boolean isInput,
                                AudioDevicePropertyID inPropertyID, UInt32 *ioPropertyDataSize,
                                void *outPropertyData);
OSStatus AudioDeviceSetProperty(AudioDeviceID inDevice, const AudioTimeStamp *_Nullable inWhen,
                                UInt32 inChannel, Boolean isInput,
                                AudioDevicePropertyID inPropertyID, UInt32 inPropertyDataSize,
                                const void *inPropertyData);
OSStatus AudioDeviceAddPropertyListener(AudioDeviceID inDevice, UInt32 inChannel, Boolean isInput,
                                        AudioDevicePropertyID inPropertyID,
                                        AudioDevicePropertyListenerProc inProc,
                                        void *_Nullable inClientData);
OSStatus AudioDeviceRemovePropertyListener(AudioDeviceID inDevice, UInt32 inChannel,
                                           Boolean isInput, AudioDevicePropertyID inPropertyID,
                                           AudioDevicePropertyListenerProc inProc);

OSStatus AudioStreamGetPropertyInfo(AudioStreamID inStream, UInt32 inChannel,
                                    AudioDevicePropertyID inPropertyID,
                                    UInt32 *_Nullable outPropertyDataSize,
                                    Boolean *_Nullable outWritable);
OSStatus AudioStreamGetProperty(AudioStreamID inStream, UInt32 inChannel,
                                AudioDevicePropertyID inPropertyID, UInt32 *ioPropertyDataSize,
                                void *outPropertyData);
OSStatus AudioStreamSetProperty(AudioStreamID inStream, const AudioTimeStamp *_Nullable inWhen,
                                UInt32 inChannel, AudioDevicePropertyID inPropertyID,
                                UInt32 inPropertyDataSize, const void *inPropertyData);
OSStatus AudioStreamAddPropertyListener(AudioStreamID inStream, UInt32 inChannel,
                                        AudioDevicePropertyID inPropertyID,
                                        AudioStreamPropertyListenerProc inProc,
                                        void *_Nullable inClientData);
OSStatus AudioStreamRemovePropertyListener(AudioStreamID inStream, UInt32 inChannel,
                                           AudioDevicePropertyID inPropertyID,
                                           AudioStreamPropertyListenerProc inProc);

OSStatus AudioDeviceAddIOProc(AudioDeviceID inDevice, AudioDeviceIOProc inProc,
                              void *_Nullable inClientData);
OSStatus AudioDeviceRemoveIOProc(AudioDeviceID inDevice, AudioDeviceIOProc inProc);
OSStatus AudioDeviceRead(AudioDeviceID inDevice, const AudioTimeStamp *inStartTime,
                         AudioBufferList *outData);

CF_ASSUME_NONNULL_END
CF_EXTERN_C_END

#endif
