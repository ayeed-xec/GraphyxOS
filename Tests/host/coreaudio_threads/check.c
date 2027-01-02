// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// CoreAudio.framework with its threads, on the computer's clock: several threads start, stop, make
// and end callbacks and listeners, while cards are pulled out. How well it sounds is the matter of
// coreaudio_framework; here a callback must never run after it was stopped, nothing may wait for
// ever, and the thread sanitizer must have nothing to say.

#include <CoreAudio/CoreAudio.h>
#include <pthread.h>
#include <semaphore.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "../coreaudio/world.h"
#include "system.h"

// The service copies frames while the program may write others, and then looks whether it did
// (audio_ring.h). The sanitizer cannot know that the copy is thrown away then.
const char *__tsan_default_suppressions(void);
const char *__tsan_default_suppressions(void)
{
    return "race:audio_ring_read\nrace:audio_ring_write\n";
}

static _Atomic unsigned failures;
static _Atomic bool over;

static void fail(const char *what)
{
    atomic_fetch_add(&failures, 1);
    printf("%s\n", what);
}

// ---- the system

uint64_t system_now(void)
{
    struct timespec time;
    clock_gettime(CLOCK_MONOTONIC, &time);
    return (uint64_t)time.tv_sec * 1000000000 + (uint64_t)time.tv_nsec;
}
double system_ticks_per_second(void)
{
    return 1e9;
}
void system_wait_until(uint64_t ticks)
{
    const struct timespec time = {(time_t)(ticks / 1000000000), (long)(ticks % 1000000000)};
    clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &time, NULL);
}
bool system_event_init(struct system_event *event)
{
    sem_t *semaphore = malloc(sizeof *semaphore);
    sem_init(semaphore, 0, 0);
    event->handle = (uintptr_t)semaphore;
    return true;
}
void system_event_signal(struct system_event *event)
{
    sem_post((sem_t *)event->handle);
}
void system_event_wait(struct system_event *event)
{
    while (sem_wait((sem_t *)event->handle) != 0) {
    }
}
struct start {
    void (*body)(void *);
    void *context;
};
static void *begin(void *argument)
{
    const struct start start = *(struct start *)argument;
    free(argument);
    start.body(start.context);
    return NULL;
}
bool system_thread(const char *name, void (*body)(void *context), void *context)
{
    (void)name;
    struct start *start = malloc(sizeof *start);
    *start = (struct start){body, context};
    pthread_t thread;
    return pthread_create(&thread, NULL, begin, start) == 0 && pthread_detach(thread) == 0;
}
uint64_t system_this_thread(void)
{
    return (uint64_t)pthread_self();
}
bool system_same_thread(uint64_t thread)
{
    return thread == system_this_thread();
}
void system_real_time(uint64_t ticks)
{
    (void)ticks;
}

// ---- the service, and somebody who pulls out cards

static _Atomic AudioObjectID ids[CARDS];

static void *serve(void *nothing)
{
    (void)nothing;
    for (unsigned turn = 1; !atomic_load(&over); turn++) {
        for (unsigned k = 0; k < CARDS; k++) {
            world_turn(k, system_now());
        }
        if (turn % 1000 == 0) { // once in a second
            world_restart();
            for (unsigned k = 0; k < CARDS; k++) {
                atomic_store(&ids[k], world_cards[k].id);
            }
        }
        if (turn % 300 == 0) { // about three times in a second
            const unsigned k = turn / 300 % 2;
            atomic_store(&ids[k], 0);
            world_unplug(k);
            usleep(2000);
            world_plug(k);
            atomic_store(&ids[k], world_cards[k].id);
        }
        usleep(1000);
    }
    return NULL;
}

// ---- programs

struct player {
    _Atomic bool may; // be called
    _Atomic unsigned calls;
    uint32_t phase;
};

static OSStatus play(AudioObjectID device, const AudioTimeStamp *is, const AudioBufferList *in,
                     const AudioTimeStamp *in_time, AudioBufferList *out,
                     const AudioTimeStamp *when, void *data)
{
    (void)device;
    (void)is;
    (void)in;
    (void)in_time;
    (void)when;
    struct player *me = data;
    if (!atomic_load(&me->may)) {
        fail("called after it was stopped");
    }
    atomic_fetch_add(&me->calls, 1);
    for (UInt32 b = 0; b < out->mNumberBuffers; b++) {
        float *samples = out->mBuffers[b].mData;
        for (uint32_t i = 0; i < out->mBuffers[b].mDataByteSize / 4; i++) {
            samples[i] = (float)(me->phase++ % 64) / 256;
        }
    }
    usleep(me->phase % 5 * 200); // so that some are stopped in the middle
    if (!atomic_load(&me->may)) {
        fail("still running when the stop was over");
    }
    return 0;
}

static _Atomic unsigned told;
static OSStatus listen(AudioObjectID object, UInt32 count,
                       const AudioObjectPropertyAddress *changed, void *data)
{
    (void)count;
    (void)data;
    UInt32 value, size = sizeof value;
    AudioObjectGetPropertyData(object, changed, 0, NULL, &size, &value);
    atomic_fetch_add(&told, 1);
    return 0;
}

static _Atomic unsigned rounds, heard;
static void *program(void *argument)
{
    unsigned seed = *(unsigned *)argument;
    const AudioObjectPropertyAddress volume = {kAudioDevicePropertyVolumeScalar,
                                               kAudioObjectPropertyScopeOutput, 0};
    const AudioObjectPropertyAddress frames = {kAudioDevicePropertyBufferFrameSize,
                                               kAudioObjectPropertyScopeGlobal, 0};
    while (!atomic_load(&over)) {
        const AudioObjectID device = atomic_load(&ids[(unsigned)rand_r(&seed) % CARDS]);
        struct player player = {0};
        AudioDeviceIOProcID id;
        if (AudioDeviceCreateIOProcID(device, play, &player, &id) != 0) {
            usleep(500);
            continue;
        }
        AudioObjectAddPropertyListener(device, &volume, listen, &player);
        for (int turn = 0; turn < 3; turn++) {
            atomic_store(&player.may, true);
            const bool started = AudioDeviceStart(device, id) == 0;
            usleep((unsigned)rand_r(&seed) % 30000);
            const Float32 loud = (float)(rand_r(&seed) % 100) / 100;
            AudioObjectSetPropertyData(device, &volume, 0, NULL, sizeof loud, &loud);
            const UInt32 size = 32u << rand_r(&seed) % 5;
            AudioObjectSetPropertyData(device, &frames, 0, NULL, sizeof size, &size);
            AudioTimeStamp time;
            AudioDeviceGetCurrentTime(device, &time);
            usleep((unsigned)rand_r(&seed) % 30000);
            if (started && turn < 2) {
                AudioDeviceStop(device, id);
                atomic_store(&player.may, false);
            }
        }
        AudioObjectRemovePropertyListener(device, &volume, listen, &player);
        AudioDeviceDestroyIOProcID(device, id); // also while it runs
        atomic_store(&player.may, false);
        usleep(1000);
        atomic_fetch_add(&heard, atomic_load(&player.calls) > 0);
        atomic_fetch_add(&rounds, 1);
    }
    return NULL;
}

int main(void)
{
    alarm(100); // something waits for ever
    setvbuf(stdout, NULL, _IOLBF, 0);
    world_begin();
    for (unsigned k = 0; k < CARDS; k++) {
        world_plug(k);
        atomic_store(&ids[k], world_cards[k].id);
    }
    pthread_t service, programs[4];
    unsigned seeds[4] = {11, 22, 33, 44};
    pthread_create(&service, NULL, serve, NULL);
    for (int p = 0; p < 4; p++) {
        pthread_create(&programs[p], NULL, program, &seeds[p]);
    }
    for (int tenths = 0; tenths < 50; tenths++) {
        usleep(100000);
    }
    atomic_store(&over, true);
    for (int p = 0; p < 4; p++) {
        pthread_join(programs[p], NULL);
    }
    pthread_join(service, NULL);
    if (atomic_load(&rounds) < 8 || atomic_load(&heard) < 4 || atomic_load(&told) < 4) {
        fail("hardly anything happened");
    }
    fprintf(stderr, "%u rounds, %u with sound, %u changes told\n", atomic_load(&rounds),
            atomic_load(&heard), atomic_load(&told));
    AudioHardwareUnload();
    usleep(100000);
    printf(SUITE ": %u failed\n", atomic_load(&failures));
    return atomic_load(&failures) != 0;
}
