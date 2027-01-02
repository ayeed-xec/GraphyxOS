// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Asking the service, for the other files of the framework.

#ifndef CLIENT_H
#define CLIENT_H

#include <CoreAudio/CoreAudio.h>

#include "audio_message.h"

// One question about an object. `*size` is the room in `value` before, and what came after.
// kAudioHardwareNotRunningError when there is no service.
OSStatus client_ask(enum audio_message_kind kind, AudioObjectID object,
                    const AudioObjectPropertyAddress *address, UInt32 qualifier_size,
                    const void *qualifier, UInt32 given_size, const void *given, UInt32 *size,
                    void *value);

// The same for a property that is asked for as the service has it, without a qualifier.
OSStatus client_get(AudioObjectID object, AudioObjectPropertySelector selector,
                    AudioObjectPropertyScope scope, UInt32 *size, void *value);

#endif
