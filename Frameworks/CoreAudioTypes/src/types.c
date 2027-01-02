// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors
//
// The framework is its headers. What its library has is this check, made by the compiler for the
// system itself, that the structures lie as programs expect them.

#include <CoreAudioTypes/CoreAudioTypes.h>
#include <stddef.h>

_Static_assert(sizeof(AudioStreamBasicDescription) == 40, "AudioStreamBasicDescription");
_Static_assert(sizeof(AudioBufferList) == 24 && offsetof(AudioBufferList, mBuffers) == 8,
               "AudioBufferList");
_Static_assert(sizeof(AudioTimeStamp) == 64 && offsetof(AudioTimeStamp, mFlags) == 56,
               "AudioTimeStamp");
_Static_assert(sizeof(AudioChannelLayout) == 32, "AudioChannelLayout");
_Static_assert(sizeof(AudioStreamPacketDescription) == 16, "AudioStreamPacketDescription");
