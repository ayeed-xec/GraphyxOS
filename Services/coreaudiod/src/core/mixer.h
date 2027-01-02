// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// What the real-time thread of one device does: at each wake it takes the frames that programs have
// left in their rings, adds them and writes them into the ring of the card, a little before the
// card plays them (ADR-1234, ADR-1235). It takes no memory and no lock and asks nobody; the time
// comes in as a number, and out comes the time of the next wake.

#ifndef MIXER_H
#define MIXER_H

#include <stdbool.h>
#include <stdint.h>

#include "audio_clock.h"
#include "audio_format.h"
#include "audio_mix.h"
#include "audio_ring.h"

#define MIXER_STREAMS 256u
#define MIXER_CHANNELS 64u
#define MIXER_GRID 32u   // frames: wakes lie on multiples of it
#define MIXER_BLOCK 256u // frames that are mixed at once
#define MIXER_REST 512u  // from wake to wake when nobody plays

struct mixer_stream {
    bool there;
    bool audible;
    bool began;     // the program has given a first frame
    bool sounding;  // and the frame before the next one
    uint32_t cycle; // frames of its buffer: its cycles begin at multiples of it
    struct audio_ring ring;
    struct audio_gain fade;     // in, after a gap
    float last[MIXER_CHANNELS]; // frame, as it was heard
    uint32_t tail;              // place in what is played instead, AUDIO_TAIL when it is over
    float from[MIXER_CHANNELS]; // where that begins
};

struct mixer {
    struct audio_format format; // of the card
    void *card;                 // its ring, `card_frames` long
    uint32_t card_frames;
    uint32_t margin;  // S: how many frames before the card plays them they are written
    uint64_t next;    // the first frame that is not written yet
    uint32_t jumps;   // the line that `next` belongs to
    uint64_t skipped; // frames that the card played before they were written
    bool mono;
    struct audio_gain gain;
    uint32_t noise; // place in the dither
    uint32_t streams_end;
    struct mixer_stream streams[MIXER_STREAMS];
    float sum[MIXER_BLOCK * MIXER_CHANNELS];
    float one[MIXER_BLOCK * MIXER_CHANNELS];
};

// False when there can be no such card. Its ring has a power of two of frames, and is interleaved.
bool mixer_init(struct mixer *mixer, const struct audio_format *format, void *card,
                uint32_t card_frames, uint32_t margin, float gain);

// Before the first wake, and after the format changed: nothing of the card's ring is written yet.
void mixer_restart(struct mixer *mixer);

// Returns the first frame that is not written yet: what the program gives for earlier ones comes
// too late. From here on no more is written at once than its cycles allow.
uint64_t mixer_add(struct mixer *mixer, uint32_t stream, const struct audio_ring *ring,
                   uint32_t cycle, bool audible);
void mixer_remove(struct mixer *mixer, uint32_t stream); // at once; what was played goes to 0
void mixer_set_cycle(struct mixer *mixer, uint32_t stream, uint32_t cycle);
void mixer_set_audible(struct mixer *mixer, uint32_t stream, bool audible);
void mixer_set_gain(struct mixer *mixer, float gain, uint32_t frames); // over so many frames

// Writes everything that is due at `now`. Returns when to call again, in ticks.
uint64_t mixer_cycle(struct mixer *mixer, const struct audio_line *line, uint64_t now);

// For a program: when its thread has to wake so that the cycle which begins at `frame` is there in
// time, with a whole cycle to work.
uint64_t mixer_program_wake(const struct audio_line *line, uint64_t frame, uint32_t cycle,
                            uint32_t margin);
// The first cycle for which that is not over yet, and that does not begin before `from`, which is
// what mixer_add returned.
uint64_t mixer_program_first(const struct audio_line *line, uint64_t now, uint64_t from,
                             uint32_t cycle, uint32_t margin);

#endif
