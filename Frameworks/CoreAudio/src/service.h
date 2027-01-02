// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// How the framework reaches the service. Phase 4 puts Mach messages behind it; the tests put the
// service's core there, in the same process.

#ifndef SERVICE_H
#define SERVICE_H

#include <CoreAudio/AudioHardwareBase.h>
#include <stdbool.h>
#include <stddef.h>

#include "audio_clock.h"

// Sends a question (audio_message.h) and waits for its answer, for which there is room for
// AUDIO_MESSAGE_MOST bytes. False when there is no service. Any thread may call it. Notices come
// to notices_take.
bool service_ask(const void *question, size_t size, void *answer, size_t *answer_size);

// The memory of a stream that was opened, and the clock of its device.
bool service_map(AudioObjectID device, size_t ring_size, void **ring,
                 const struct audio_clock_page **page);
void service_unmap(AudioObjectID device, size_t ring_size, void *ring,
                   const struct audio_clock_page *page);

#endif
