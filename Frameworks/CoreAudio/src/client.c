// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include "client.h"

#include <pthread.h>
#include <stdatomic.h>
#include <string.h>

#include "listeners.h"
#include "service.h"

static OSStatus exchange(enum audio_message_kind kind, AudioObjectID object,
                         const AudioObjectPropertyAddress *address, UInt32 qualifier_size,
                         const void *qualifier, UInt32 given_size, const void *given, UInt32 *size,
                         void *value)
{
    static _Atomic uint32_t turns;
    if (qualifier_size > AUDIO_MESSAGE_MOST_QUALIFIER || given_size > AUDIO_MESSAGE_MOST_VALUE) {
        return kAudioHardwareBadPropertySizeError;
    }
    const struct audio_message head = {
        .kind = (uint16_t)kind,
        .turn = atomic_fetch_add_explicit(&turns, 1, memory_order_relaxed),
        .address = {object, address->mSelector, address->mScope, address->mElement},
        .room = *size < AUDIO_MESSAGE_MOST_VALUE ? *size : AUDIO_MESSAGE_MOST_VALUE,
        .qualifier_size = qualifier_size,
        .value_size = given_size};
    _Alignas(8) uint8_t bytes[AUDIO_MESSAGE_MOST];
    const size_t question = audio_message_write(bytes, &head, qualifier, given);
    size_t got;
    _Alignas(8) uint8_t back[AUDIO_MESSAGE_MOST];
    struct audio_message answer;
    const void *nothing, *result;
    if (!service_ask(bytes, question, back, &got) ||
        !audio_message_read(back, got, &answer, &nothing, &result) || answer.turn != head.turn ||
        answer.value_size > *size) {
        return kAudioHardwareNotRunningError;
    }
    *size = answer.value_size;
    if (answer.value_size > 0) {
        memcpy(value, result, answer.value_size);
    }
    return answer.status;
}

// The first question of a program says that it is there. Without a service it is asked again.
static bool is_connected(void)
{
    static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
    static _Atomic bool connected;
    if (atomic_load_explicit(&connected, memory_order_acquire)) {
        return true;
    }
    pthread_mutex_lock(&lock);
    bool done = atomic_load_explicit(&connected, memory_order_relaxed);
    if (!done && notices_begin()) {
        const AudioObjectPropertyAddress address = {0, 0, 0};
        UInt32 size = 0;
        done = exchange(AUDIO_MESSAGE_HELLO, 0, &address, 0, NULL, 0, NULL, &size, NULL) ==
               kAudioHardwareNoError;
        atomic_store_explicit(&connected, done, memory_order_release);
    }
    pthread_mutex_unlock(&lock);
    return done;
}

OSStatus client_ask(enum audio_message_kind kind, AudioObjectID object,
                    const AudioObjectPropertyAddress *address, UInt32 qualifier_size,
                    const void *qualifier, UInt32 given_size, const void *given, UInt32 *size,
                    void *value)
{
    if (!is_connected()) {
        return kAudioHardwareNotRunningError;
    }
    return exchange(kind, object, address, qualifier_size, qualifier, given_size, given, size,
                    value);
}

OSStatus client_get(AudioObjectID object, AudioObjectPropertySelector selector,
                    AudioObjectPropertyScope scope, UInt32 *size, void *value)
{
    const AudioObjectPropertyAddress address = {selector, scope, kAudioObjectPropertyElementMain};
    return client_ask(AUDIO_MESSAGE_GET, object, &address, 0, NULL, 0, NULL, size, value);
}
