// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The memory in which a program leaves its sound for the service. Each frame has its place by its
// number on the device's clock, so neither side asks the other for anything (ADR-1234). The
// service makes the memory and knows how long it is and how many channels it has; nothing in
// it says so, and nothing in it is believed more than once (ADR-1237).

#ifndef AUDIO_RING_H
#define AUDIO_RING_H

#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// What the memory begins with. Frames from `first` up to `end` are there, but no more of them than
// half the ring: the other half is where the program writes the next ones.
struct audio_ring_head {
    _Atomic uint64_t first;
    _Atomic uint64_t end;
    _Atomic uint64_t missed; // times that the service came for frames and did not find them
    _Atomic uint64_t taken;  // 0: nobody takes frames. Otherwise the first one that is taken, + 1
    uint64_t reserved[4];
};

// One side's view of it, which it keeps to itself.
struct audio_ring {
    struct audio_ring_head *head;
    float *samples;
    uint32_t frames; // a power of two
    uint32_t channels;
};

#define AUDIO_RING_MOST_FRAMES 65536u

// 0 when there cannot be such a ring.
size_t audio_ring_size(uint32_t channels, uint32_t frames);
// The memory has to be as large as that, and zeros when the ring is new.
struct audio_ring audio_ring_at(void *memory, uint32_t channels, uint32_t frames);

// The program: `frames` of them from number `at`, at most half a ring. When they do not
// follow the last ones, what was there before is gone.
void audio_ring_write(struct audio_ring *ring, uint64_t at, const float *samples, size_t frames);

// The service: what is there of `frames` from `at`, at most half a ring. It is a piece without a
// hole, written to `samples` from the start, and `*before` are the frames that are missing in front
// of it.
size_t audio_ring_read(const struct audio_ring *ring, uint64_t at, float *samples, size_t frames,
                       size_t *before);

void audio_ring_miss(struct audio_ring *ring);

// The service: from now on it takes frames, and this is the first one; or it takes none.
void audio_ring_take(struct audio_ring *ring, uint64_t first);
void audio_ring_rest(struct audio_ring *ring);
// The program: whether it does.
bool audio_ring_taken(const struct audio_ring *ring, uint64_t *first);

#endif
