// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors
//
// The public headers for sound: that C and C++ take them, what their structures look like in
// memory, and that their numbers are those of libaudiocore, which come from Apple's published Core
// Audio Format Specification and not from the same place.

#include <CoreAudio/CoreAudio.h>
#include <stddef.h>
#include <stdio.h>

#include "audio_format.h"
#include "audio_layout.h"

static unsigned checks, failed;

#define SAME(a, b)                                                                                 \
    do {                                                                                           \
        checks++;                                                                                  \
        if ((uint64_t)(a) != (uint64_t)(b)) {                                                      \
            failed++;                                                                              \
            printf("%s is %llu and not %s, %llu\n", #a, (unsigned long long)(a), #b,               \
                   (unsigned long long)(b));                                                       \
        }                                                                                          \
    } while (0)

#define AT(type, member, place) SAME(offsetof(struct type, member), place)

static void check_structures(void)
{
    SAME(sizeof(AudioValueRange), 16);
    SAME(sizeof(AudioValueTranslation), 32);
    SAME(sizeof(AudioBuffer), 16);
    AT(AudioBuffer, mData, 8);
    SAME(sizeof(AudioBufferList), 24);
    AT(AudioBufferList, mBuffers, 8);
    SAME(sizeof(AudioStreamBasicDescription), 40);
    AT(AudioStreamBasicDescription, mReserved, 36);
    SAME(sizeof(AudioStreamPacketDescription), 16);
    SAME(sizeof(AudioStreamPacketDependencyDescription), 16);
    SAME(sizeof(SMPTETime), 24);
    AT(SMPTETime, mType, 8);
    AT(SMPTETime, mHours, 16);
    SAME(sizeof(AudioTimeStamp), 64);
    AT(AudioTimeStamp, mSMPTETime, 32);
    AT(AudioTimeStamp, mFlags, 56);
    SAME(sizeof(AudioClassDescription), 12);
    SAME(sizeof(AudioChannelDescription), 20);
    SAME(sizeof(AudioChannelLayout), 32);
    AT(AudioChannelLayout, mChannelDescriptions, 12);
    SAME(sizeof(AudioFormatListItem), 48);
    SAME(sizeof(AudioObjectPropertyAddress), 12);
    SAME(sizeof(AudioStreamRangedDescription), 56);
    SAME(sizeof(AudioHardwareIOProcStreamUsage), 16);
    AT(AudioHardwareIOProcStreamUsage, mStreamIsOn, 12);
    SAME(sizeof(struct audio_description), sizeof(AudioStreamBasicDescription));
}

static void check_formats(void)
{
    SAME(kAudioFormatLinearPCM, AUDIO_ID_LINEAR_PCM);
    SAME(kAudioFormatULaw, AUDIO_ID_ULAW);
    SAME(kAudioFormatALaw, AUDIO_ID_ALAW);
    SAME(kAudioFormatFlagIsFloat, AUDIO_FLAG_FLOAT);
    SAME(kAudioFormatFlagIsBigEndian, AUDIO_FLAG_BIG_ENDIAN);
    SAME(kAudioFormatFlagIsSignedInteger, AUDIO_FLAG_SIGNED_INTEGER);
    SAME(kAudioFormatFlagIsPacked, AUDIO_FLAG_PACKED);
    SAME(kAudioFormatFlagIsAlignedHigh, AUDIO_FLAG_ALIGNED_HIGH);
    SAME(kAudioFormatFlagIsNonInterleaved, AUDIO_FLAG_NON_INTERLEAVED);
    SAME(kAudioFormatFlagIsNonMixable, AUDIO_FLAG_NON_MIXABLE);
    SAME(kLinearPCMFormatFlagsSampleFractionShift, AUDIO_FLAG_FRACTION_SHIFT);
    SAME(kLinearPCMFormatFlagsSampleFractionMask, AUDIO_FLAG_FRACTION_MASK);
}

static void check_layouts(void)
{
    SAME(kAudioChannelLabel_Unknown, AUDIO_LABEL_UNKNOWN);
    SAME(kAudioChannelLabel_Unused, AUDIO_LABEL_UNUSED);
    SAME(kAudioChannelLabel_Left, AUDIO_LABEL_LEFT);
    SAME(kAudioChannelLabel_Right, AUDIO_LABEL_RIGHT);
    SAME(kAudioChannelLabel_Center, AUDIO_LABEL_CENTER);
    SAME(kAudioChannelLabel_LFEScreen, AUDIO_LABEL_LFE);
    SAME(kAudioChannelLabel_LeftSurround, AUDIO_LABEL_LEFT_SURROUND);
    SAME(kAudioChannelLabel_RightSurround, AUDIO_LABEL_RIGHT_SURROUND);
    SAME(kAudioChannelLabel_LeftCenter, AUDIO_LABEL_LEFT_CENTER);
    SAME(kAudioChannelLabel_RightCenter, AUDIO_LABEL_RIGHT_CENTER);
    SAME(kAudioChannelLabel_CenterSurround, AUDIO_LABEL_CENTER_SURROUND);
    SAME(kAudioChannelLabel_LeftSurroundDirect, AUDIO_LABEL_LEFT_DIRECT);
    SAME(kAudioChannelLabel_RightSurroundDirect, AUDIO_LABEL_RIGHT_DIRECT);
    SAME(kAudioChannelLabel_TopCenterSurround, AUDIO_LABEL_TOP_CENTER);
    SAME(kAudioChannelLabel_VerticalHeightLeft, AUDIO_LABEL_TOP_FRONT_LEFT);
    SAME(kAudioChannelLabel_VerticalHeightCenter, AUDIO_LABEL_TOP_FRONT_CENTER);
    SAME(kAudioChannelLabel_VerticalHeightRight, AUDIO_LABEL_TOP_FRONT_RIGHT);
    SAME(kAudioChannelLabel_TopBackLeft, AUDIO_LABEL_TOP_BACK_LEFT);
    SAME(kAudioChannelLabel_TopBackCenter, AUDIO_LABEL_TOP_BACK_CENTER);
    SAME(kAudioChannelLabel_TopBackRight, AUDIO_LABEL_TOP_BACK_RIGHT);
    SAME(kAudioChannelLabel_RearSurroundLeft, AUDIO_LABEL_REAR_LEFT);
    SAME(kAudioChannelLabel_RearSurroundRight, AUDIO_LABEL_REAR_RIGHT);
    SAME(kAudioChannelLabel_LeftWide, AUDIO_LABEL_LEFT_WIDE);
    SAME(kAudioChannelLabel_RightWide, AUDIO_LABEL_RIGHT_WIDE);
    SAME(kAudioChannelLabel_LFE2, AUDIO_LABEL_LFE2);
    SAME(kAudioChannelLabel_LeftTotal, AUDIO_LABEL_LEFT_TOTAL);
    SAME(kAudioChannelLabel_RightTotal, AUDIO_LABEL_RIGHT_TOTAL);
    SAME(kAudioChannelLabel_HearingImpaired, AUDIO_LABEL_HEARING_IMPAIRED);
    SAME(kAudioChannelLabel_Narration, AUDIO_LABEL_NARRATION);
    SAME(kAudioChannelLabel_Mono, AUDIO_LABEL_MONO);
    SAME(kAudioChannelLabel_CenterSurroundDirect, AUDIO_LABEL_CENTER_DIRECT);
    SAME(kAudioChannelLabel_Haptic, AUDIO_LABEL_HAPTIC);
    SAME(kAudioChannelLabel_UseCoordinates, AUDIO_LABEL_USE_COORDINATES);
    SAME(kAudioChannelLabel_Ambisonic_W, AUDIO_LABEL_AMBISONIC_W);
    SAME(kAudioChannelLabel_Ambisonic_Z, AUDIO_LABEL_AMBISONIC_Z);
    SAME(kAudioChannelLabel_MS_Mid, AUDIO_LABEL_MID);
    SAME(kAudioChannelLabel_MS_Side, AUDIO_LABEL_SIDE);
    SAME(kAudioChannelLabel_XY_X, AUDIO_LABEL_X);
    SAME(kAudioChannelLabel_XY_Y, AUDIO_LABEL_Y);
    SAME(kAudioChannelLabel_HeadphonesLeft, AUDIO_LABEL_HEADPHONES_LEFT);
    SAME(kAudioChannelLabel_HeadphonesRight, AUDIO_LABEL_HEADPHONES_RIGHT);

    SAME(kAudioChannelLayoutTag_UseChannelDescriptions, AUDIO_TAG_USE_DESCRIPTIONS);
    SAME(kAudioChannelLayoutTag_UseChannelBitmap, AUDIO_TAG_USE_BITMAP);
    SAME(kAudioChannelLayoutTag_Mono, AUDIO_TAG_MONO);
    SAME(kAudioChannelLayoutTag_Stereo, AUDIO_TAG_STEREO);
    SAME(kAudioChannelLayoutTag_DiscreteInOrder, AUDIO_TAG_DISCRETE << 16);
    SAME(kAudioChannelLayoutTag_Unknown, AUDIO_TAG_UNKNOWN << 16);

    // A name and the layout that the published order of its channels gives.
    struct audio_layout layout;
    SAME(audio_layout_from_tag(&layout, kAudioChannelLayoutTag_MPEG_5_1_A), true);
    SAME(layout.channels, 6);
    SAME(layout.labels[3], kAudioChannelLabel_LFEScreen);
    SAME(audio_layout_from_tag(&layout, kAudioChannelLayoutTag_MPEG_5_1_C), true);
    SAME(layout.labels[1], kAudioChannelLabel_Center);
    SAME(audio_layout_from_bitmap(&layout, kAudioChannelBit_Left | kAudioChannelBit_TopBackRight),
         true);
    SAME(layout.labels[1], kAudioChannelLabel_TopBackRight);
    SAME(AudioChannelLayoutTag_GetNumberOfChannels(kAudioChannelLayoutTag_AAC_7_1), 8);
}

int main(void)
{
    check_structures();
    check_formats();
    check_layouts();
    printf("coreaudio_headers: %u checks, %u failed\n", checks, failed);
    return failed != 0;
}
