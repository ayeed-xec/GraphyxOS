// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include "io.h"

#include <math.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

#ifdef __BLOCKS__
#include <Block.h>
#endif

#include "audio_clock.h"
#include "audio_format.h"
#include "audio_ring.h"
#include "client.h"
#include "listeners.h"
#include "service.h"
#include "system.h"

// The thread of a device takes no lock and no memory. So what it reads is never freed while the
// program runs: a device and the places for its callbacks stay once they are made, and are used
// again. Everything else happens under one lock, which is held while the service is asked.
//
// What belongs to one stream of the service is together in a struct stream. When the service was
// restarted, the thread finds another one there. It says which one it uses, and the others are
// given back by whoever has the lock.

#define STREAMS 32u // of a device and one way
#define MOST_FRAMES 4096u

struct callback {
    struct callback *next;
    enum { PLACE_FREE, PLACE_USED, PLACE_ENDED } place; // under the lock
    bool by_proc;                                       // made by AudioDeviceAddIOProc
    AudioDeviceIOProc proc;
    void *data;
    const void *block; // instead of the two
    dispatch_queue_t queue;
    _Atomic bool running;
    // It is first called for the cycle that begins at this frame or later, and not before this
    // time.
    _Atomic uint64_t first_frame;
    _Atomic uint64_t first_ticks;
    _Atomic uint32_t off[2]; // a bit for each stream that it does not use; input is 1
};

struct stream {
    struct stream *next; // of those that are not the device's any more
    uint32_t safety;
    uint32_t channels;
    uint32_t streams[2];
    uint32_t stream_channels[2][STREAMS];
    size_t ring_size;
    void *memory;
    const struct audio_clock_page *page;
    // Only the thread of the device:
    struct audio_ring ring;
    float *sum; // both for a cycle of the largest size
    float *one;
    AudioBufferList *lists[2];
};

struct io_device {
    struct io_device *next;
    AudioObjectID id;
    bool gone;       // under the lock
    uint32_t life;   // the connection in which its stream was opened, or 0; under the lock
    bool threaded;   // under the lock
    uint32_t active; // callbacks that run, under the lock
    bool bare;       // and a start without one

    _Atomic(struct callback *) callbacks;
    _Atomic(struct callback *) calling;
    _Atomic uint32_t waiting; // for the end of that call
    struct system_event done;
    struct system_event work; // the thread has something to do again
    _Atomic uint64_t thread;
    _Atomic bool ending;     // the thread gives the memory back and ends
    _Atomic uint32_t run;    // goes up by one with each start and stop: odd while the device runs
    _Atomic uint32_t frames; // of a cycle
    _Atomic bool overloaded;

    _Atomic(struct stream *) stream; // others read its clock under the lock
    _Atomic(struct stream *) in_use; // by the thread
    struct stream *old;              // under the lock

    // Only the thread's.
    struct audio_line line;
    uint32_t placed_run; // the run, line and size that `begin` belongs to
    uint32_t jumps;
    uint32_t cycle;
    bool placed;
    uint64_t begin; // the frame at which the next cycle begins
    uint64_t period;
};

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static _Atomic(struct io_device *) devices;
static _Atomic bool silent;

void io_set_audible(bool audible)
{
    atomic_store_explicit(&silent, !audible, memory_order_relaxed);
}

bool io_audible(void)
{
    return !atomic_load_explicit(&silent, memory_order_relaxed);
}

// ---- time stamps

static void stamp(AudioTimeStamp *time, const struct audio_line *line, double frame, uint64_t ticks)
{
    *time = (AudioTimeStamp){.mSampleTime = frame,
                             .mHostTime = ticks,
                             .mRateScalar = line->ticks_per_frame / line->nominal,
                             .mFlags = kAudioTimeStampSampleHostTimeValid |
                                       kAudioTimeStampRateScalarValid};
}

// ---- the thread of a device

static void clear(AudioBufferList *list, size_t frames)
{
    for (UInt32 s = 0; s < list->mNumberBuffers; s++) {
        if (list->mBuffers[s].mData != NULL) {
            memset(list->mBuffers[s].mData, 0,
                   frames * list->mBuffers[s].mNumberChannels * sizeof(float));
        }
    }
}

// The buffers that a callback is given: of its streams of output, each behind the other in
// `memory`. Nobody may record, so those of input have no data, as streams that are not used.
static void make_lists(struct stream *stream, const struct callback *callback, float *memory,
                       uint32_t frames)
{
    const uint32_t off = atomic_load_explicit(&callback->off[0], memory_order_relaxed);
    AudioBufferList *output = stream->lists[0], *input = stream->lists[1];
    output->mNumberBuffers = stream->streams[0];
    for (uint32_t s = 0; s < stream->streams[0]; s++) {
        const uint32_t channels = stream->stream_channels[0][s];
        const bool used = (off >> s & 1) == 0;
        output->mBuffers[s] =
            (AudioBuffer){.mNumberChannels = channels,
                          .mDataByteSize = used ? channels * frames * (uint32_t)sizeof(float) : 0,
                          .mData = used ? memory : NULL};
        memory += (size_t)channels * frames;
    }
    input->mNumberBuffers = stream->streams[1];
    for (uint32_t s = 0; s < stream->streams[1]; s++) {
        input->mBuffers[s] = (AudioBuffer){.mNumberChannels = stream->stream_channels[1][s]};
    }
}

static void run_callback(const struct io_device *device, struct stream *stream,
                         const struct callback *callback, const AudioTimeStamp *now,
                         const AudioTimeStamp *output)
{
    static const AudioTimeStamp never;
#ifdef __BLOCKS__
    if (callback->block != NULL) {
        const AudioDeviceIOBlock block = (AudioDeviceIOBlock)callback->block;
        if (callback->queue == NULL) {
            block(now, stream->lists[1], &never, stream->lists[0], output);
            return;
        }
        dispatch_sync(callback->queue, ^{
          block(now, stream->lists[1], &never, stream->lists[0], output);
        });
        return;
    }
#endif
    callback->proc(device->id, now, stream->lists[1], &never, stream->lists[0], output,
                   callback->data);
}

// Puts what a callback gave into the frames of the ring, where the streams lie side by side.
static void collect(struct stream *stream, uint32_t frames)
{
    uint32_t at = 0;
    for (uint32_t s = 0; s < stream->streams[0]; s++) {
        const AudioBuffer *buffer = &stream->lists[0]->mBuffers[s];
        const uint32_t channels = stream->stream_channels[0][s];
        // It may have less than there is room for, and says so.
        const uint32_t size = channels * (uint32_t)sizeof(float);
        uint32_t count = buffer->mData != NULL ? buffer->mDataByteSize / size : 0;
        count = count < frames ? count : frames;
        const float *from = buffer->mData;
        for (uint32_t f = 0; f < count; f++) {
            for (uint32_t c = 0; c < channels; c++) {
                const float value = from[f * channels + c];
                // What is not a number would take the other callbacks with it.
                stream->sum[f * stream->channels + at + c] += isfinite(value) ? value : 0;
            }
        }
        at += channels;
    }
}

static bool is_due(const struct callback *callback, const struct audio_line *line, uint64_t frame)
{
    return atomic_load_explicit(&callback->running, memory_order_seq_cst) &&
           frame >= atomic_load_explicit(&callback->first_frame, memory_order_relaxed) &&
           audio_line_ticks(line, (double)frame) >=
               atomic_load_explicit(&callback->first_ticks, memory_order_relaxed);
}

// One cycle: everybody is called, and what they gave goes into the ring.
static void work(struct io_device *device, struct stream *stream, uint32_t frames)
{
    const struct audio_line *line = &device->line;
    AudioTimeStamp output;
    stamp(&output, line, (double)device->begin, audio_line_ticks(line, (double)device->begin));

    memset(stream->sum, 0, (size_t)frames * stream->channels * sizeof(float));
    for (struct callback *one = atomic_load_explicit(&device->callbacks, memory_order_acquire);
         one != NULL; one = one->next) {
        // Who stops it writes `running` and then reads `calling`; here it is the other way round.
        atomic_store_explicit(&device->calling, one, memory_order_seq_cst);
        if (is_due(one, line, device->begin)) {
            make_lists(stream, one, stream->one, frames);
            clear(stream->lists[0], frames);
            const uint64_t ticks = system_now();
            AudioTimeStamp now;
            stamp(&now, line, floor(audio_line_frame(line, ticks)), ticks);
            const AudioTimeStamp its_output = output;
            run_callback(device, stream, one, &now, &its_output);
            collect(stream, frames);
        }
        atomic_store_explicit(&device->calling, NULL, memory_order_seq_cst);
        for (uint32_t n = atomic_exchange(&device->waiting, 0); n > 0; n--) {
            system_event_signal(&device->done);
        }
    }
    if (!io_audible()) {
        memset(stream->sum, 0, (size_t)frames * stream->channels * sizeof(float));
    }
    audio_ring_write(&stream->ring, device->begin, stream->sum, frames);
}

// Where the next cycle begins: at a multiple of its length, when there is time for it.
static bool place(struct io_device *device, struct stream *stream, uint32_t run, uint32_t frames,
                  uint64_t now)
{
    struct audio_line line;
    uint64_t from;
    if (!audio_clock_page_read(stream->page, &line) || !line.running ||
        !(line.ticks_per_frame > 0) || !audio_ring_taken(&stream->ring, &from)) {
        device->placed = false;
        return false;
    }
    device->line = line;
    const bool same_run = device->placed && device->placed_run == run;
    if (same_run && device->jumps == line.jumps && device->cycle == frames) {
        return true;
    }
    if (same_run && device->jumps == line.jumps) {
        from = device->begin; // only the size is another
    }
    else if (same_run) {
        from = 0; // the clock began anew
    }
    device->begin = audio_cycle_first(&line, now, from, frames, stream->safety);
    device->jumps = line.jumps;
    device->cycle = frames;
    device->placed_run = run;
    device->placed = true;
    const uint64_t period = (uint64_t)(frames * line.nominal);
    if (device->period != period) {
        device->period = period;
        system_real_time(period);
    }
    return true;
}

// The stream of the device, which nobody gives back until the next call.
static struct stream *use_stream(struct io_device *device)
{
    struct stream *stream = atomic_load(&device->stream);
    for (;;) {
        // Who gives one back takes it from `stream` and then reads `in_use`; here it is the other
        // way round.
        struct stream *before = atomic_exchange(&device->in_use, stream);
        device->placed = device->placed && before == stream;
        struct stream *now = atomic_load(&device->stream);
        if (now == stream) {
            return stream;
        }
        stream = now;
    }
}

uint64_t io_turn(struct io_device *device, uint64_t now)
{
    atomic_store_explicit(&device->thread, system_this_thread(), memory_order_relaxed);
    for (;;) {
        const uint32_t run = atomic_load(&device->run);
        const uint32_t frames = atomic_load(&device->frames);
        struct stream *stream = use_stream(device);
        if (!(run & 1) || stream == NULL) {
            return UINT64_MAX;
        }
        if (!place(device, stream, run, frames, now)) {
            // The card starts within some milliseconds, and nobody says when.
            return now + (uint64_t)(system_ticks_per_second() / 1000);
        }
        const uint64_t wake =
            audio_cycle_wake(&device->line, device->begin, frames, stream->safety);
        if (wake > now) {
            return wake;
        }
        work(device, stream, frames);
        now = system_now();
        if (now > audio_cycle_due(&device->line, device->begin, stream->safety)) {
            atomic_store(&device->overloaded, true);
            notices_wake();
        }
        device->begin += frames;
        if (now > audio_cycle_due(&device->line, device->begin, stream->safety)) {
            // That one cannot be there in time either.
            device->begin =
                audio_cycle_first(&device->line, now, device->begin, frames, stream->safety);
        }
    }
}

static void end_stream(AudioObjectID id, struct stream *stream)
{
    if (stream->memory != NULL) {
        service_unmap(id, stream->ring_size, stream->memory, stream->page);
    }
    free(stream->sum);
    free(stream->one);
    free(stream->lists[0]);
    free(stream->lists[1]);
    free(stream);
}

// Another stream, or none, and gives those back that the thread does not use. Under the lock.
static void set_stream(struct io_device *device, struct stream *stream)
{
    struct stream *before = atomic_exchange(&device->stream, stream);
    if (before != NULL) {
        before->next = device->old;
        device->old = before;
    }
    for (struct stream **place = &device->old; *place != NULL;) {
        struct stream *one = *place;
        if (atomic_load(&device->in_use) == one) {
            place = &one->next;
            continue;
        }
        *place = one->next;
        end_stream(device->id, one);
    }
}

static void body(void *context)
{
    struct io_device *device = context;
    while (!atomic_load(&device->ending)) {
        const uint64_t wake = io_turn(device, system_now());
        if (wake == UINT64_MAX) {
            system_event_wait(&device->work);
        }
        else {
            system_wait_until(wake);
        }
    }
    pthread_mutex_lock(&lock);
    atomic_store(&device->in_use, NULL);
    set_stream(device, NULL);
    pthread_mutex_unlock(&lock);
}

// ---- devices. All of this is under the lock.

static struct io_device *find(AudioObjectID id)
{
    struct io_device *one = atomic_load_explicit(&devices, memory_order_acquire);
    while (one != NULL && (one->id != id || one->gone)) {
        one = one->next;
    }
    return one;
}

struct io_device *io_device(AudioObjectID id)
{
    pthread_mutex_lock(&lock);
    struct io_device *device = find(id);
    pthread_mutex_unlock(&lock);
    return device;
}

static OSStatus find_or_make(AudioObjectID id, struct io_device **found)
{
    *found = find(id);
    if (*found != NULL) {
        return kAudioHardwareNoError;
    }
    UInt32 alive = 0, size = sizeof alive;
    const OSStatus status = client_get(id, kAudioDevicePropertyDeviceIsAlive,
                                       kAudioObjectPropertyScopeGlobal, &size, &alive);
    if (status != kAudioHardwareNoError || !alive) {
        return status == kAudioHardwareNotRunningError ? status : kAudioHardwareBadDeviceError;
    }
    struct io_device *new = calloc(1, sizeof *new);
    if (new == NULL) {
        return kAudioHardwareUnspecifiedError;
    }
    // A semaphore that is made and then not used stays until the program ends.
    if (!system_event_init(&new->done) || !system_event_init(&new->work)) {
        free(new);
        return kAudioHardwareUnspecifiedError;
    }
    new->id = id;
    new->next = atomic_load_explicit(&devices, memory_order_relaxed);
    atomic_store_explicit(&devices, new, memory_order_release);
    *found = new;
    return kAudioHardwareNoError;
}

static OSStatus read_frames(struct io_device *device)
{
    UInt32 frames = 0, size = sizeof frames;
    const OSStatus status = client_get(device->id, kAudioDevicePropertyBufferFrameSize,
                                       kAudioObjectPropertyScopeGlobal, &size, &frames);
    if (status != kAudioHardwareNoError) {
        return status;
    }
    if (size != sizeof frames || frames == 0 || frames > MOST_FRAMES) {
        return kAudioHardwareUnspecifiedError;
    }
    atomic_store(&device->frames, frames);
    return status;
}

void io_frames_changed(AudioObjectID id)
{
    pthread_mutex_lock(&lock);
    struct io_device *device = find(id);
    if (device != NULL && device->life != 0) {
        read_frames(device);
    }
    pthread_mutex_unlock(&lock);
}

static OSStatus simple(enum audio_message_kind kind, AudioObjectID id)
{
    const AudioObjectPropertyAddress none = {0, 0, 0};
    UInt32 size = 0;
    return client_ask(kind, id, &none, 0, NULL, 0, NULL, &size, NULL);
}

static OSStatus read_streams(AudioObjectID id, struct stream *stream)
{
    static const AudioObjectPropertyScope scopes[2] = {kAudioObjectPropertyScopeOutput,
                                                       kAudioObjectPropertyScopeInput};
    for (int way = 0; way < 2; way++) {
        UInt32 size = sizeof stream->stream_channels[way];
        const OSStatus status = client_get(id, kAudioDevicePropertyStreamConfiguration, scopes[way],
                                           &size, stream->stream_channels[way]);
        if (status != kAudioHardwareNoError) {
            return status;
        }
        stream->streams[way] = size / sizeof(uint32_t);
        for (uint32_t s = 0; s < stream->streams[way]; s++) {
            const uint32_t channels = stream->stream_channels[way][s];
            if (channels == 0 || channels > AUDIO_MAX_CHANNELS) {
                return kAudioHardwareUnspecifiedError;
            }
            stream->channels += way == 0 ? channels : 0;
        }
    }
    UInt32 size = sizeof stream->safety;
    return client_get(id, kAudioDevicePropertySafetyOffset, kAudioObjectPropertyScopeOutput, &size,
                      &stream->safety);
}

static OSStatus open_stream(AudioObjectID id, struct stream *stream)
{
    OSStatus status = read_streams(id, stream);
    if (status != kAudioHardwareNoError) {
        return status;
    }
    struct audio_opened opened;
    UInt32 size = sizeof opened;
    const AudioObjectPropertyAddress none = {0, 0, 0};
    status = client_ask(AUDIO_MESSAGE_OPEN, id, &none, 0, NULL, 0, NULL, &size, &opened);
    if (status != kAudioHardwareNoError) {
        return status;
    }
    const size_t cycle = (size_t)MOST_FRAMES * stream->channels;
    stream->sum = calloc(cycle, sizeof(float));
    stream->one = calloc(cycle, sizeof(float));
    for (int way = 0; way < 2; way++) {
        stream->lists[way] = calloc(1, offsetof(AudioBufferList, mBuffers) +
                                           (stream->streams[way] + 1) * sizeof(AudioBuffer));
    }
    stream->ring_size = size == sizeof opened && opened.channels == stream->channels
                            ? audio_ring_size(opened.channels, opened.ring_frames)
                            : 0;
    if (stream->sum == NULL || stream->one == NULL || stream->lists[0] == NULL ||
        stream->lists[1] == NULL || stream->ring_size == 0 ||
        opened.ring_frames < 2 * MOST_FRAMES ||
        !service_map(id, stream->ring_size, &stream->memory, &stream->page)) {
        simple(AUDIO_MESSAGE_CLOSE, id);
        return kAudioHardwareUnspecifiedError;
    }
    // Written once now, so that the thread does not have to wait for memory.
    memset(stream->sum, 0, cycle * sizeof(float));
    memset(stream->one, 0, cycle * sizeof(float));
    stream->ring = audio_ring_at(stream->memory, opened.channels, opened.ring_frames);
    return kAudioHardwareNoError;
}

static OSStatus open_device(struct io_device *device)
{
    const uint32_t life = client_life();
    if (life == 0) {
        return kAudioHardwareNotRunningError;
    }
    if (device->life == life) {
        return kAudioHardwareNoError;
    }
    // The next service does not know which size this program had asked for.
    const UInt32 frames = atomic_load(&device->frames);
    if (device->life != 0) {
        const AudioObjectPropertyAddress address = {kAudioDevicePropertyBufferFrameSize,
                                                    kAudioObjectPropertyScopeGlobal,
                                                    kAudioObjectPropertyElementMain};
        UInt32 none = 0;
        client_ask(AUDIO_MESSAGE_SET, device->id, &address, 0, NULL, sizeof frames, &frames, &none,
                   NULL);
    }
    struct stream *stream = calloc(1, sizeof *stream);
    if (stream == NULL) {
        return kAudioHardwareUnspecifiedError;
    }
    OSStatus status = read_frames(device);
    status = status == kAudioHardwareNoError ? open_stream(device->id, stream) : status;
    if (status != kAudioHardwareNoError) {
        end_stream(device->id, stream);
        return status;
    }
    const bool runs = device->life != 0 && (atomic_load(&device->run) & 1) != 0;
    status = runs ? simple(AUDIO_MESSAGE_START, device->id) : status;
    device->life = life;
    set_stream(device, stream);
    system_event_signal(&device->work);
    return status;
}

// The device plays for this program from now on, or not any more.
static OSStatus set_active(struct io_device *device, bool active)
{
    if (((atomic_load(&device->run) & 1) != 0) == active) {
        return kAudioHardwareNoError;
    }
    if (!active) {
        atomic_fetch_add(&device->run, 1);
        // In the next service it does not run unless this program says so.
        return device->life == client_life() ? simple(AUDIO_MESSAGE_STOP, device->id)
                                             : kAudioHardwareNoError;
    }
    OSStatus status = open_device(device);
    status = status == kAudioHardwareNoError ? simple(AUDIO_MESSAGE_START, device->id) : status;
    if (status != kAudioHardwareNoError) {
        return status;
    }
    atomic_fetch_add(&device->run, 1);
    if (!device->threaded) {
        device->threaded = system_thread("com.apple.audio.IOThread.client", body, device);
        if (!device->threaded) {
            atomic_fetch_add(&device->run, 1);
            simple(AUDIO_MESSAGE_STOP, device->id);
            return kAudioHardwareUnspecifiedError;
        }
    }
    system_event_signal(&device->work);
    return kAudioHardwareNoError;
}

// Nothing of it can be used any more. Its callbacks stay until the program gives them up.
static void end_device(struct io_device *device)
{
    device->gone = true;
    device->life = 0;
    device->bare = false;
    device->active = 0;
    for (struct callback *one = atomic_load(&device->callbacks); one != NULL; one = one->next) {
        atomic_store(&one->running, false);
    }
    atomic_store(&device->run, 0);
    if (device->threaded) {
        atomic_store(&device->ending, true);
        system_event_signal(&device->work);
    }
    else {
        set_stream(device, NULL);
    }
}

void io_look_after(AudioObjectID id)
{
    pthread_mutex_lock(&lock);
    for (struct io_device *one = atomic_load(&devices); one != NULL; one = one->next) {
        if (one->gone || (id != kAudioObjectUnknown && one->id != id)) {
            continue;
        }
        UInt32 alive = 0, size = sizeof alive;
        if (client_get(one->id, kAudioDevicePropertyDeviceIsAlive, kAudioObjectPropertyScopeGlobal,
                       &size, &alive) == kAudioHardwareBadObjectError) {
            end_device(one);
        }
    }
    pthread_mutex_unlock(&lock);
}

void io_renew(void)
{
    pthread_mutex_lock(&lock);
    for (struct io_device *one = atomic_load(&devices); one != NULL; one = one->next) {
        if (one->gone || one->life == 0) {
            continue;
        }
        const OSStatus status = open_device(one);
        if (status == kAudioHardwareBadObjectError || status == kAudioHardwareBadDeviceError) {
            end_device(one); // the card went with the service
        }
    }
    pthread_mutex_unlock(&lock);
}

AudioObjectID io_overloaded(void)
{
    for (struct io_device *one = atomic_load(&devices); one != NULL; one = one->next) {
        if (atomic_exchange(&one->overloaded, false)) {
            return one->id;
        }
    }
    return kAudioObjectUnknown;
}

void io_unload(void)
{
    pthread_mutex_lock(&lock);
    for (struct io_device *one = atomic_load(&devices); one != NULL; one = one->next) {
        if (!one->gone) {
            if (one->life != 0 && one->life == client_life()) {
                simple(AUDIO_MESSAGE_CLOSE, one->id); // and it stops
            }
            end_device(one);
        }
    }
    pthread_mutex_unlock(&lock);
}

// ---- callbacks. Under the lock too.

// The places that nobody uses any more, and that are not called at this moment.
static void sweep(struct io_device *device)
{
    for (struct callback *one = atomic_load(&device->callbacks); one != NULL; one = one->next) {
        if (one->place != PLACE_ENDED || atomic_load(&device->calling) == one) {
            continue;
        }
#ifdef __BLOCKS__
        if (one->block != NULL) {
            Block_release((AudioDeviceIOBlock)one->block);
        }
        if (one->queue != NULL) {
            dispatch_release(one->queue);
        }
#endif
        one->block = NULL;
        one->queue = NULL;
        one->place = PLACE_FREE;
    }
}

static struct callback *new_callback(struct io_device *device)
{
    sweep(device);
    struct callback *one = atomic_load(&device->callbacks);
    while (one != NULL && one->place != PLACE_FREE) {
        one = one->next;
    }
    if (one != NULL) {
        one->by_proc = false;
        one->proc = NULL;
        one->data = NULL;
        atomic_store(&one->off[0], 0);
        atomic_store(&one->off[1], 0);
        return one;
    }
    one = calloc(1, sizeof *one);
    if (one != NULL) {
        one->next = atomic_load(&device->callbacks);
        atomic_store_explicit(&device->callbacks, one, memory_order_release);
    }
    return one;
}

// By its number, which is its address, or by the function that AudioDeviceAddIOProc was given.
static struct callback *callback_of(const struct io_device *device, AudioDeviceIOProcID id)
{
    for (struct callback *one = atomic_load(&device->callbacks); one != NULL; one = one->next) {
        if (one->place == PLACE_USED &&
            (one->by_proc ? one->proc == id : (uintptr_t)one == (uintptr_t)id)) {
            return one;
        }
    }
    return NULL;
}

// Callbacks also outlive their device, and the program stops and ends them then as always.
static struct callback *callback_anywhere(AudioObjectID id, AudioDeviceIOProcID proc,
                                          struct io_device **device)
{
    for (*device = atomic_load(&devices); *device != NULL; *device = (*device)->next) {
        struct callback *one = (*device)->id == id ? callback_of(*device, proc) : NULL;
        if (one != NULL) {
            return one;
        }
    }
    return NULL;
}

static OSStatus make(AudioObjectID id, const struct callback *like, AudioDeviceIOProcID *made)
{
    pthread_mutex_lock(&lock);
    struct io_device *device;
    OSStatus status = find_or_make(id, &device);
    if (status == kAudioHardwareNoError && like->by_proc &&
        callback_of(device, like->proc) != NULL) {
        status = kAudioHardwareIllegalOperationError;
    }
    struct callback *new = status == kAudioHardwareNoError ? new_callback(device) : NULL;
    if (new != NULL) {
        new->by_proc = like->by_proc;
        new->proc = like->proc;
        new->data = like->data;
#ifdef __BLOCKS__
        new->block = like->block != NULL ? Block_copy((AudioDeviceIOBlock)like->block) : NULL;
        new->queue = like->queue;
        if (new->queue != NULL) {
            dispatch_retain(new->queue);
        }
#endif
        new->place = PLACE_USED;
        if (made != NULL) {
            *made = (AudioDeviceIOProcID)(uintptr_t) new;
        }
    }
    else if (status == kAudioHardwareNoError) {
        status = kAudioHardwareUnspecifiedError;
    }
    pthread_mutex_unlock(&lock);
    return status;
}

static OSStatus start(AudioObjectID id, AudioDeviceIOProcID proc, uint64_t frame, uint64_t ticks)
{
    pthread_mutex_lock(&lock);
    struct io_device *device;
    OSStatus status = find_or_make(id, &device);
    struct callback *one = NULL;
    if (status == kAudioHardwareNoError && proc != NULL) {
        one = callback_of(device, proc);
        status = one != NULL ? status : kAudioHardwareIllegalOperationError;
    }
    const bool runs = status == kAudioHardwareNoError &&
                      (one != NULL ? atomic_load(&one->running) : device->bare);
    if (status == kAudioHardwareNoError && !runs) {
        if (one != NULL) {
            atomic_store(&one->first_frame, frame);
            atomic_store(&one->first_ticks, ticks);
            atomic_store(&one->running, true);
        }
        status = set_active(device, true);
        if (status == kAudioHardwareNoError) {
            device->active += one != NULL;
            device->bare |= one == NULL;
        }
        else if (one != NULL) {
            atomic_store(&one->running, false);
        }
    }
    pthread_mutex_unlock(&lock);
    return status;
}

// When this returns, the callback does not run and is not called again. Two cannot wait for that:
// the callback itself, and who is on the queue on which it runs.
static void wait_for_end(struct io_device *device, const struct callback *one, bool queued)
{
    if (queued || system_same_thread(atomic_load(&device->thread))) {
        return;
    }
    while (atomic_load_explicit(&device->calling, memory_order_seq_cst) == one) {
        atomic_fetch_add(&device->waiting, 1);
        if (atomic_load_explicit(&device->calling, memory_order_seq_cst) == one) {
            system_event_wait(&device->done);
        }
    }
}

static OSStatus stop(AudioObjectID id, AudioDeviceIOProcID proc, bool end)
{
    pthread_mutex_lock(&lock);
    struct io_device *device = NULL;
    struct callback *one = NULL;
    if (proc != NULL) {
        one = callback_anywhere(id, proc, &device);
    }
    else {
        device = find(id);
    }
    if (device == NULL) {
        pthread_mutex_unlock(&lock);
        return proc != NULL ? kAudioHardwareIllegalOperationError : kAudioHardwareNoError;
    }
    const bool queued = one != NULL && one->queue != NULL;
    if (one != NULL && atomic_load(&one->running)) {
        atomic_store_explicit(&one->running, false, memory_order_seq_cst);
        device->active--;
    }
    if (one == NULL) {
        device->bare = false;
    }
    if (one != NULL && end) {
        one->place = PLACE_ENDED;
    }
    OSStatus status = kAudioHardwareNoError;
    if (device->active == 0 && !device->bare && !device->gone) {
        status = set_active(device, false);
        // The service went away by itself: the callback has stopped all the same.
        status = status == kAudioHardwareNotRunningError ? kAudioHardwareNoError : status;
    }
    pthread_mutex_unlock(&lock);
    if (one != NULL) {
        wait_for_end(device, one, queued);
    }
    if (end) {
        pthread_mutex_lock(&lock);
        sweep(device);
        pthread_mutex_unlock(&lock);
    }
    return status;
}

OSStatus io_usage(AudioObjectID id, AudioDeviceIOProcID proc, bool input, bool set, UInt32 count,
                  UInt32 *on)
{
    pthread_mutex_lock(&lock);
    struct io_device *device;
    struct callback *one = callback_anywhere(id, proc, &device);
    if (one != NULL) {
        uint32_t off = set ? 0 : atomic_load(&one->off[input]);
        for (UInt32 s = 0; s < count && s < STREAMS; s++) {
            if (set) {
                off |= (uint32_t)(on[s] == 0) << s;
            }
            else {
                on[s] = (off >> s & 1) == 0;
            }
        }
        atomic_store(&one->off[input], off);
    }
    pthread_mutex_unlock(&lock);
    return one != NULL ? kAudioHardwareNoError : kAudioHardwareIllegalOperationError;
}

// ---- what programs call

OSStatus AudioDeviceCreateIOProcID(AudioObjectID inDevice, AudioDeviceIOProc inProc,
                                   void *inClientData, AudioDeviceIOProcID *outIOProcID)
{
    if (inProc == NULL || outIOProcID == NULL) {
        return kAudioHardwareIllegalOperationError;
    }
    *outIOProcID = NULL;
    return make(inDevice, &(struct callback){.proc = inProc, .data = inClientData}, outIOProcID);
}

#ifdef __BLOCKS__
OSStatus AudioDeviceCreateIOProcIDWithBlock(AudioDeviceIOProcID *outIOProcID,
                                            AudioObjectID inDevice,
                                            dispatch_queue_t inDispatchQueue,
                                            AudioDeviceIOBlock inIOBlock)
{
    if (inIOBlock == NULL || outIOProcID == NULL) {
        return kAudioHardwareIllegalOperationError;
    }
    *outIOProcID = NULL;
    return make(inDevice,
                &(struct callback){.block = (const void *)inIOBlock, .queue = inDispatchQueue},
                outIOProcID);
}
#endif

OSStatus AudioDeviceDestroyIOProcID(AudioObjectID inDevice, AudioDeviceIOProcID inIOProcID)
{
    return inIOProcID != NULL ? stop(inDevice, inIOProcID, true)
                              : kAudioHardwareIllegalOperationError;
}

OSStatus AudioDeviceAddIOProc(AudioDeviceID inDevice, AudioDeviceIOProc inProc, void *inClientData)
{
    if (inProc == NULL) {
        return kAudioHardwareIllegalOperationError;
    }
    return make(inDevice, &(struct callback){.by_proc = true, .proc = inProc, .data = inClientData},
                NULL);
}

OSStatus AudioDeviceRemoveIOProc(AudioDeviceID inDevice, AudioDeviceIOProc inProc)
{
    return AudioDeviceDestroyIOProcID(inDevice, inProc);
}

OSStatus AudioDeviceStart(AudioObjectID inDevice, AudioDeviceIOProcID inProcID)
{
    return start(inDevice, inProcID, 0, 0);
}

OSStatus AudioDeviceStop(AudioObjectID inDevice, AudioDeviceIOProcID inProcID)
{
    return stop(inDevice, inProcID, false);
}

// ---- time

// The clock of a device that this program runs.
static OSStatus line_of(AudioObjectID id, struct audio_line *line, uint32_t *frames,
                        uint32_t *safety)
{
    pthread_mutex_lock(&lock);
    const struct io_device *device = find(id);
    OSStatus status = kAudioHardwareNotRunningError;
    if (device == NULL) {
        UInt32 alive = 0, size = sizeof alive;
        status = client_get(id, kAudioDevicePropertyDeviceIsAlive, kAudioObjectPropertyScopeGlobal,
                            &size, &alive);
        status = status == kAudioHardwareNoError || status == kAudioHardwareNotRunningError
                     ? kAudioHardwareNotRunningError
                     : kAudioHardwareBadDeviceError;
    }
    else if ((atomic_load(&device->run) & 1) && atomic_load(&device->stream) != NULL &&
             audio_clock_page_read(atomic_load(&device->stream)->page, line) && line->running &&
             line->ticks_per_frame > 0) {
        *frames = atomic_load(&device->frames);
        *safety = atomic_load(&device->stream)->safety;
        status = kAudioHardwareNoError;
    }
    pthread_mutex_unlock(&lock);
    return status;
}

OSStatus AudioDeviceGetCurrentTime(AudioObjectID inDevice, AudioTimeStamp *outTime)
{
    struct audio_line line;
    uint32_t frames, safety;
    if (outTime == NULL) {
        return kAudioHardwareIllegalOperationError;
    }
    const OSStatus status = line_of(inDevice, &line, &frames, &safety);
    if (status == kAudioHardwareNoError) {
        const uint64_t now = system_now();
        stamp(outTime, &line, floor(audio_line_frame(&line, now)), now);
    }
    return status;
}

OSStatus AudioDeviceTranslateTime(AudioObjectID inDevice, const AudioTimeStamp *inTime,
                                  AudioTimeStamp *outTime)
{
    struct audio_line line;
    uint32_t frames, safety;
    if (inTime == NULL || outTime == NULL ||
        !(inTime->mFlags & kAudioTimeStampSampleHostTimeValid)) {
        return kAudioHardwareIllegalOperationError;
    }
    const OSStatus status = line_of(inDevice, &line, &frames, &safety);
    if (status != kAudioHardwareNoError) {
        return status;
    }
    const bool has_sample = inTime->mFlags & kAudioTimeStampSampleTimeValid;
    const double sample =
        has_sample ? inTime->mSampleTime : audio_line_frame(&line, inTime->mHostTime);
    if (!isfinite(sample)) {
        return kAudioHardwareIllegalOperationError;
    }
    const AudioTimeStampFlags wanted = outTime->mFlags;
    if (wanted & kAudioTimeStampSampleTimeValid) {
        outTime->mSampleTime = sample;
    }
    if (wanted & kAudioTimeStampHostTimeValid) {
        outTime->mHostTime = inTime->mFlags & kAudioTimeStampHostTimeValid
                                 ? inTime->mHostTime
                                 : audio_line_ticks(&line, sample);
    }
    if (wanted & kAudioTimeStampRateScalarValid) {
        outTime->mRateScalar = line.ticks_per_frame / line.nominal;
    }
    outTime->mFlags =
        wanted & (kAudioTimeStampSampleHostTimeValid | kAudioTimeStampRateScalarValid);
    return status;
}

// Makes of the time one at which a callback can begin.
static OSStatus nearest(AudioObjectID id, AudioTimeStamp *time, UInt32 flags)
{
    if (time == NULL || !(time->mFlags & kAudioTimeStampSampleHostTimeValid)) {
        return kAudioHardwareIllegalOperationError;
    }
    if (flags & kAudioDeviceStartTimeIsInputFlag) {
        return kAudioHardwareUnsupportedOperationError; // nobody may record
    }
    struct audio_line line;
    uint32_t frames, safety;
    const OSStatus status = line_of(id, &line, &frames, &safety);
    if (status != kAudioHardwareNoError) {
        return status;
    }
    const double wish = time->mFlags & kAudioTimeStampSampleTimeValid
                            ? time->mSampleTime
                            : ceil(audio_line_frame(&line, time->mHostTime));
    if (!(wish < 0x1p62)) {
        return kAudioHardwareIllegalOperationError;
    }
    const uint64_t from = wish > 0 ? (uint64_t)wish : 0;
    const uint64_t first = audio_cycle_first(&line, system_now(), from, frames, safety);
    stamp(time, &line, (double)first, audio_line_ticks(&line, (double)first));
    return status;
}

OSStatus AudioDeviceGetNearestStartTime(AudioObjectID inDevice,
                                        AudioTimeStamp *ioRequestedStartTime, UInt32 inFlags)
{
    return nearest(inDevice, ioRequestedStartTime, inFlags);
}

OSStatus AudioDeviceStartAtTime(AudioObjectID inDevice, AudioDeviceIOProcID inProcID,
                                AudioTimeStamp *ioRequestedStartTime, UInt32 inFlags)
{
    const OSStatus status = nearest(inDevice, ioRequestedStartTime, inFlags);
    if (status == kAudioHardwareNoError) {
        return start(inDevice, inProcID, (uint64_t)ioRequestedStartTime->mSampleTime, 0);
    }
    // The device does not run yet, and has no frames that can be named; the computer's clock runs.
    if (status == kAudioHardwareNotRunningError &&
        (ioRequestedStartTime->mFlags & kAudioTimeStampHostTimeValid)) {
        return start(inDevice, inProcID, 0, ioRequestedStartTime->mHostTime);
    }
    return status;
}
