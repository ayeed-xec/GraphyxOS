// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include "audio_ring.h"

#include <string.h>

#include "audio_format.h"

size_t audio_ring_size(uint32_t channels, uint32_t frames)
{
    if (channels == 0 || channels > AUDIO_MAX_CHANNELS || frames == 0 ||
        frames > AUDIO_RING_MOST_FRAMES || (frames & (frames - 1)) != 0) {
        return 0;
    }
    return sizeof(struct audio_ring_head) + (size_t)frames * channels * sizeof(float);
}

struct audio_ring audio_ring_at(void *memory, uint32_t channels, uint32_t frames)
{
    struct audio_ring_head *head = memory;
    return (struct audio_ring){head, (float *)(head + 1), frames, channels};
}

// The samples of `frames` from number `at` are in one piece of memory, or in two.
struct pieces {
    float *first;
    size_t bytes;
    size_t rest; // from the start of the ring
};

static struct pieces pieces_of(const struct audio_ring *ring, uint64_t at, size_t frames)
{
    const size_t place = (size_t)(at & (ring->frames - 1));
    const size_t behind = ring->frames - place;
    const size_t here = frames < behind ? frames : behind;
    const size_t frame_bytes = ring->channels * sizeof(float);
    return (struct pieces){ring->samples + place * ring->channels, here * frame_bytes,
                           (frames - here) * frame_bytes};
}

void audio_ring_write(struct audio_ring *ring, uint64_t at, const float *samples, size_t frames)
{
    if (frames > ring->frames / 2) {
        return;
    }
    struct audio_ring_head *head = ring->head;
    if (atomic_load_explicit(&head->end, memory_order_relaxed) != at) {
        // First nothing is there, then the frames are, and only then they are said to be.
        atomic_store_explicit(&head->end, 0, memory_order_relaxed);
        atomic_store_explicit(&head->first, at, memory_order_relaxed);
        atomic_thread_fence(memory_order_release);
    }
    const struct pieces to = pieces_of(ring, at, frames);
    memcpy(to.first, samples, to.bytes);
    memcpy(ring->samples, (const char *)samples + to.bytes, to.rest);
    atomic_store_explicit(&head->end, at + frames, memory_order_release);
}

size_t audio_ring_read(const struct audio_ring *ring, uint64_t at, float *samples, size_t frames,
                       size_t *before)
{
    *before = frames;
    const uint32_t half = ring->frames / 2;
    if (frames > half) {
        return 0;
    }
    const uint64_t end = atomic_load_explicit(&ring->head->end, memory_order_acquire);
    const uint64_t first = atomic_load_explicit(&ring->head->first, memory_order_relaxed);
    const uint64_t oldest = end > half ? end - half : 0;
    uint64_t from = first > oldest ? first : oldest;
    from = from > at ? from : at;
    const uint64_t to = end < at + frames ? end : at + frames;
    if (from >= to) {
        return 0;
    }
    const size_t count = (size_t)(to - from);
    const struct pieces there = pieces_of(ring, from, count);
    memcpy(samples, there.first, there.bytes);
    memcpy((char *)samples + there.bytes, ring->samples, there.rest);

    // The program may have gone on meanwhile. It writes at most half a ring behind the end, so the
    // half before the end is whole for as long as the end that it says now is not further away.
    atomic_thread_fence(memory_order_acquire);
    const uint64_t now = atomic_load_explicit(&ring->head->end, memory_order_relaxed);
    if (now != end && (now < end || now - from > half)) {
        return 0;
    }
    *before = (size_t)(from - at);
    return count;
}

void audio_ring_miss(struct audio_ring *ring)
{
    atomic_fetch_add_explicit(&ring->head->missed, 1, memory_order_relaxed);
}

void audio_ring_take(struct audio_ring *ring, uint64_t first)
{
    atomic_store_explicit(&ring->head->taken, first + 1, memory_order_release);
}

void audio_ring_rest(struct audio_ring *ring)
{
    atomic_store_explicit(&ring->head->taken, 0, memory_order_release);
}

bool audio_ring_taken(const struct audio_ring *ring, uint64_t *first)
{
    const uint64_t taken = atomic_load_explicit(&ring->head->taken, memory_order_acquire);
    *first = taken - 1;
    return taken != 0;
}
