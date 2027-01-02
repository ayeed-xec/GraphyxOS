// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors
//
// The objects of CoreAudio and their properties: what every device, stream and control has. Names
// and types are those of Apple's documentation; where the numbers come from, Docs/spec/audio.md
// says (ADR-1257).

#ifndef COREAUDIO_AUDIOHARDWAREBASE_H
#define COREAUDIO_AUDIOHARDWAREBASE_H

#include <CoreAudioTypes/CoreAudioTypes.h>

CF_ASSUME_NONNULL_BEGIN

typedef UInt32 AudioObjectID;
typedef UInt32 AudioClassID; // four letters, as the selectors and scopes
typedef UInt32 AudioObjectPropertySelector;
typedef UInt32 AudioObjectPropertyScope;
typedef UInt32 AudioObjectPropertyElement; // 0: the whole. 1 and up: one channel

struct AudioObjectPropertyAddress {
    AudioObjectPropertySelector mSelector;
    AudioObjectPropertyScope mScope;
    AudioObjectPropertyElement mElement;
};
typedef struct AudioObjectPropertyAddress AudioObjectPropertyAddress;

CF_ENUM(OSStatus) {
    kAudioHardwareNoError = 0,
    kAudioHardwareNotRunningError = 'stop',
    kAudioHardwareUnspecifiedError = 'what',
    kAudioHardwareUnknownPropertyError = 'who?',
    kAudioHardwareBadPropertySizeError = '!siz',
    kAudioHardwareIllegalOperationError = 'nope',
    kAudioHardwareBadObjectError = '!obj',
    kAudioHardwareBadDeviceError = '!dev',
    kAudioHardwareBadStreamError = '!str',
    kAudioHardwareUnsupportedOperationError = 'unop',
    kAudioHardwareNotReadyError = 'nrdy',
    kAudioDeviceUnsupportedFormatError = '!dat',
    kAudioDevicePermissionsError = '!hog',
};

CF_ENUM(AudioObjectID) {
    kAudioObjectUnknown = 0,
};

CF_ENUM(AudioObjectPropertyScope) {
    kAudioObjectPropertyScopeGlobal = 'glob',
    kAudioObjectPropertyScopeInput = 'inpt',
    kAudioObjectPropertyScopeOutput = 'outp',
    kAudioObjectPropertyScopePlayThrough = 'ptru',
};

CF_ENUM(AudioObjectPropertyElement) {
    kAudioObjectPropertyElementMain = 0,
    kAudioObjectPropertyElementMaster = kAudioObjectPropertyElementMain,
};

// These stand for any, in what a listener asks for.
CF_ENUM(AudioObjectPropertySelector) {
    kAudioObjectPropertySelectorWildcard = '****',
};

CF_ENUM(AudioObjectPropertyScope) {
    kAudioObjectPropertyScopeWildcard = '****',
};

CF_ENUM(AudioObjectPropertyElement) {
    kAudioObjectPropertyElementWildcard = 0xffffffffU,
};

CF_ENUM(AudioClassID) {
    kAudioObjectClassIDWildcard = '****',
    kAudioObjectClassID = 'aobj',
};

// Of every object.
CF_ENUM(AudioObjectPropertySelector) {
    kAudioObjectPropertyBaseClass = 'bcls',
    kAudioObjectPropertyClass = 'clas',
    kAudioObjectPropertyOwner = 'stdv',
    kAudioObjectPropertyName = 'lnam',
    kAudioObjectPropertyModelName = 'lmod',
    kAudioObjectPropertyManufacturer = 'lmak',
    kAudioObjectPropertyElementName = 'lchn',
    kAudioObjectPropertyElementCategoryName = 'lccn',
    kAudioObjectPropertyElementNumberName = 'lcnn',
    kAudioObjectPropertyOwnedObjects = 'ownd',
    kAudioObjectPropertyIdentify = 'iden',
    kAudioObjectPropertySerialNumber = 'snum',
    kAudioObjectPropertyFirmwareVersion = 'fwvn',
};

CF_ENUM(AudioClassID) {
    kAudioPlugInClassID = 'aplg',
};

// Of a plug-in, which adds devices to the service.
CF_ENUM(AudioObjectPropertySelector) {
    kAudioPlugInPropertyBundleID = 'piid',
    kAudioPlugInPropertyDeviceList = 'dev#',
    kAudioPlugInPropertyTranslateUIDToDevice = 'uidd',
    kAudioPlugInPropertyBoxList = 'box#',
    kAudioPlugInPropertyTranslateUIDToBox = 'uidb',
    kAudioPlugInPropertyClockDeviceList = 'clk#',
    kAudioPlugInPropertyTranslateUIDToClockDevice = 'uidc',
};

CF_ENUM(AudioClassID) {
    kAudioTransportManagerClassID = 'trpm',
};

// Of a plug-in that looks after a way of transport.
CF_ENUM(AudioObjectPropertySelector) {
    kAudioTransportManagerPropertyEndPointList = 'end#',
    kAudioTransportManagerPropertyTranslateUIDToEndPoint = 'uide',
    kAudioTransportManagerPropertyTransportType = 'tran',
};

CF_ENUM(AudioClassID) {
    kAudioBoxClassID = 'abox',
};

// Of a box, which may hold several devices.
CF_ENUM(AudioObjectPropertySelector) {
    kAudioBoxPropertyBoxUID = 'buid',
    kAudioBoxPropertyTransportType = 'tran',
    kAudioBoxPropertyHasAudio = 'bhau',
    kAudioBoxPropertyHasVideo = 'bhvi',
    kAudioBoxPropertyHasMIDI = 'bhmi',
    kAudioBoxPropertyIsProtected = 'bpro',
    kAudioBoxPropertyAcquired = 'bxon',
    kAudioBoxPropertyAcquisitionFailed = 'bxof',
    kAudioBoxPropertyDeviceList = 'bdv#',
    kAudioBoxPropertyClockDeviceList = 'bcl#',
};

CF_ENUM(AudioClassID) {
    kAudioDeviceClassID = 'adev',
};

CF_ENUM(UInt32) {
    kAudioDeviceTransportTypeUnknown = 0,
    kAudioDeviceTransportTypeBuiltIn = 'bltn',
    kAudioDeviceTransportTypeAggregate = 'grup',
    kAudioDeviceTransportTypeVirtual = 'virt',
    kAudioDeviceTransportTypePCI = 'pci ',
    kAudioDeviceTransportTypeUSB = 'usb ',
    kAudioDeviceTransportTypeFireWire = '1394',
    kAudioDeviceTransportTypeBluetooth = 'blue',
    kAudioDeviceTransportTypeBluetoothLE = 'blea',
    kAudioDeviceTransportTypeHDMI = 'hdmi',
    kAudioDeviceTransportTypeDisplayPort = 'dprt',
    kAudioDeviceTransportTypeAirPlay = 'airp',
    kAudioDeviceTransportTypeAVB = 'eavb',
    kAudioDeviceTransportTypeThunderbolt = 'thun',
    kAudioDeviceTransportTypeContinuityCaptureWired = 'ccwd',
    kAudioDeviceTransportTypeContinuityCaptureWireless = 'ccwl',
    kAudioDeviceTransportTypeContinuityCapture = 'ccap',
};

// Of a device.
CF_ENUM(AudioObjectPropertySelector) {
    kAudioDevicePropertyConfigurationApplication = 'capp',
    kAudioDevicePropertyDeviceUID = 'uid ',
    kAudioDevicePropertyModelUID = 'muid',
    kAudioDevicePropertyTransportType = 'tran',
    kAudioDevicePropertyRelatedDevices = 'akin',
    kAudioDevicePropertyClockDomain = 'clkd',
    kAudioDevicePropertyDeviceIsAlive = 'livn',
    kAudioDevicePropertyDeviceIsRunning = 'goin',
    kAudioDevicePropertyDeviceCanBeDefaultDevice = 'dflt',
    kAudioDevicePropertyDeviceCanBeDefaultSystemDevice = 'sflt',
    kAudioDevicePropertyLatency = 'ltnc',
    kAudioDevicePropertyStreams = 'stm#',
    kAudioObjectPropertyControlList = 'ctrl',
    kAudioDevicePropertySafetyOffset = 'saft',
    kAudioDevicePropertyNominalSampleRate = 'nsrt',
    kAudioDevicePropertyAvailableNominalSampleRates = 'nsr#',
    kAudioDevicePropertyIcon = 'icon',
    kAudioDevicePropertyIsHidden = 'hidn',
    kAudioDevicePropertyPreferredChannelsForStereo = 'dch2',
    kAudioDevicePropertyPreferredChannelLayout = 'srnd',
};

CF_ENUM(AudioClassID) {
    kAudioClockDeviceClassID = 'aclk',
};

// Of a clock that devices can follow.
CF_ENUM(AudioObjectPropertySelector) {
    kAudioClockDevicePropertyDeviceUID = 'cuid',
    kAudioClockDevicePropertyTransportType = 'tran',
    kAudioClockDevicePropertyClockDomain = 'clkd',
    kAudioClockDevicePropertyDeviceIsAlive = 'livn',
    kAudioClockDevicePropertyDeviceIsRunning = 'goin',
    kAudioClockDevicePropertyLatency = 'ltnc',
    kAudioClockDevicePropertyControlList = 'ctrl',
    kAudioClockDevicePropertyNominalSampleRate = 'nsrt',
    kAudioClockDevicePropertyAvailableNominalSampleRates = 'nsr#',
};

CF_ENUM(AudioClassID) {
    kAudioEndPointDeviceClassID = 'edev',
};

// Of a device made of end points.
CF_ENUM(AudioObjectPropertySelector) {
    kAudioEndPointDevicePropertyComposition = 'acom',
    kAudioEndPointDevicePropertyEndPointList = 'agrp',
    kAudioEndPointDevicePropertyIsPrivate = 'priv',
};

CF_ENUM(AudioClassID) {
    kAudioEndPointClassID = 'endp',
    kAudioStreamClassID = 'astr',
};

// What a stream ends in.
CF_ENUM(UInt32) {
    kAudioStreamTerminalTypeUnknown = 0,
    kAudioStreamTerminalTypeLine = 'line',
    kAudioStreamTerminalTypeDigitalAudioInterface = 'spdf',
    kAudioStreamTerminalTypeSpeaker = 'spkr',
    kAudioStreamTerminalTypeHeadphones = 'hdph',
    kAudioStreamTerminalTypeLFESpeaker = 'lfes',
    kAudioStreamTerminalTypeReceiverSpeaker = 'rspk',
    kAudioStreamTerminalTypeMicrophone = 'micr',
    kAudioStreamTerminalTypeHeadsetMicrophone = 'hmic',
    kAudioStreamTerminalTypeReceiverMicrophone = 'rmic',
    kAudioStreamTerminalTypeTTY = 'tty_',
    kAudioStreamTerminalTypeHDMI = 'hdmi',
    kAudioStreamTerminalTypeDisplayPort = 'dprt',
};

// Of a stream. The virtual format is what programs see, the physical one what the card gets.
CF_ENUM(AudioObjectPropertySelector) {
    kAudioStreamPropertyIsActive = 'sact',
    kAudioStreamPropertyDirection = 'sdir',
    kAudioStreamPropertyTerminalType = 'term',
    kAudioStreamPropertyStartingChannel = 'schn',
    kAudioStreamPropertyLatency = kAudioDevicePropertyLatency,
    kAudioStreamPropertyVirtualFormat = 'sfmt',
    kAudioStreamPropertyAvailableVirtualFormats = 'sfma',
    kAudioStreamPropertyPhysicalFormat = 'pft ',
    kAudioStreamPropertyAvailablePhysicalFormats = 'pfta',
};

struct AudioStreamRangedDescription {
    AudioStreamBasicDescription mFormat;
    AudioValueRange mSampleRateRange;
};
typedef struct AudioStreamRangedDescription AudioStreamRangedDescription;

// Controls.
CF_ENUM(AudioClassID) {
    kAudioControlClassID = 'actl',
    kAudioSliderControlClassID = 'sldr',
    kAudioLevelControlClassID = 'levl',
    kAudioVolumeControlClassID = 'vlme',
    kAudioLFEVolumeControlClassID = 'subv',
    kAudioBooleanControlClassID = 'togl',
    kAudioMuteControlClassID = 'mute',
    kAudioSoloControlClassID = 'solo',
    kAudioJackControlClassID = 'jack',
    kAudioLFEMuteControlClassID = 'subm',
    kAudioPhantomPowerControlClassID = 'phan',
    kAudioPhaseInvertControlClassID = 'phsi',
    kAudioClipLightControlClassID = 'clip',
    kAudioTalkbackControlClassID = 'talb',
    kAudioListenbackControlClassID = 'lsnb',
    kAudioSelectorControlClassID = 'slct',
    kAudioDataSourceControlClassID = 'dsrc',
    kAudioDataDestinationControlClassID = 'dest',
    kAudioClockSourceControlClassID = 'clck',
    kAudioLineLevelControlClassID = 'nlvl',
    kAudioHighPassFilterControlClassID = 'hipf',
    kAudioStereoPanControlClassID = 'span',
};

CF_ENUM(AudioObjectPropertySelector) {
    kAudioControlPropertyScope = 'cscp',
    kAudioControlPropertyElement = 'celm',
};

CF_ENUM(AudioObjectPropertySelector) {
    kAudioSliderControlPropertyValue = 'sdrv',
    kAudioSliderControlPropertyRange = 'sdrr',
};

// The scalar runs from 0 to 1, as a slider on the screen.
CF_ENUM(AudioObjectPropertySelector) {
    kAudioLevelControlPropertyScalarValue = 'lcsv',
    kAudioLevelControlPropertyDecibelValue = 'lcdv',
    kAudioLevelControlPropertyDecibelRange = 'lcdr',
    kAudioLevelControlPropertyConvertScalarToDecibels = 'lcsd',
    kAudioLevelControlPropertyConvertDecibelsToScalar = 'lcds',
};

CF_ENUM(AudioObjectPropertySelector) {
    kAudioBooleanControlPropertyValue = 'bcvl',
};

CF_ENUM(AudioObjectPropertySelector) {
    kAudioSelectorControlPropertyCurrentItem = 'scci',
    kAudioSelectorControlPropertyAvailableItems = 'scai',
    kAudioSelectorControlPropertyItemName = 'scin',
    kAudioSelectorControlPropertyItemKind = 'clkk',
};

CF_ENUM(UInt32) {
    kAudioSelectorControlItemKindSpacer = 'spcr',
    kAudioClockSourceItemKindInternal = 'int ',
};

CF_ENUM(AudioObjectPropertySelector) {
    kAudioStereoPanControlPropertyValue = 'spcv',
    kAudioStereoPanControlPropertyPanningChannels = 'spcc',
};

CF_ASSUME_NONNULL_END

#endif
