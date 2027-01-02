// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include "mixer.h"

#include <string.h>

#include "audio_convert.h"

static uint64_t on_grid(uint64_t frame) // not after it
{
    return frame - frame % MIXER_GRID;
}

bool mixer_init(struct mixer *mixer, const struct audio_format *format, void *card,
                uint32_t card_frames, uint32_t margin, float gain)
{
    if (format->channels == 0 || format->channels > MIXER_CHANNELS || !format->interleaved ||
        card_frames < 4 * MIXER_BLOCK || (card_frames & (card_frames - 1)) != 0 ||
        margin > card_frames / 4) {
        return false;
    }
    memset(mixer, 0, sizeof *mixer);
    mixer->format = *format;
    mixer->card = card;
    mixer->card_frames = card_frames;
    mixer->margin = margin;
    audio_gain_init(&mixer->gain, gain);
    return true;
}

void mixer_restart(struct mixer *mixer)
{
    mixer->jumps = 0; // no line has this number
}

uint64_t mixer_add(struct mixer *mixer, uint32_t stream, const struct audio_ring *ring,
                   uint32_t cycle, bool audible)
{
    struct mixer_stream *new = &mixer->streams[stream];
    *new = (struct mixer_stream){
        .there = true, .audible = audible, .cycle = cycle, .ring = *ring, .tail = AUDIO_TAIL};
    audio_gain_init(&new->fade, 1);
    if (stream >= mixer->streams_end) {
        mixer->streams_end = stream + 1;
    }
    return mixer->next;
}

// The program is not heard any more: from its last frame it goes to 0, and with it what is left of
// the tail before, so that nothing jumps.
static void begin_tail(struct mixer_stream *one, uint32_t channels)
{
    const float left = 1 - (float)one->tail / (float)AUDIO_TAIL;
    for (uint32_t c = 0; c < channels; c++) {
        one->from[c] = one->last[c] + (left > 0 ? one->from[c] * left : 0);
    }
    one->tail = 0;
}

void mixer_remove(struct mixer *mixer, uint32_t stream)
{
    // Its place stays taken by the tail until somebody else needs it. The ring may go now.
    struct mixer_stream *gone = &mixer->streams[stream];
    gone->there = false;
    if (gone->sounding && gone->audible) {
        begin_tail(gone, mixer->format.channels);
    }
    gone->sounding = false;
}

void mixer_set_cycle(struct mixer *mixer, uint32_t stream, uint32_t cycle)
{
    mixer->streams[stream].cycle = cycle;
}

void mixer_set_audible(struct mixer *mixer, uint32_t stream, bool audible)
{
    struct mixer_stream *one = &mixer->streams[stream];
    if (one->audible && !audible && one->sounding) {
        begin_tail(one, mixer->format.channels);
    }
    if (!one->audible && audible) {
        audio_gain_init(&one->fade, 0);
        audio_gain_move(&one->fade, 1, AUDIO_TAIL);
    }
    one->audible = audible;
}

void mixer_set_gain(struct mixer *mixer, float gain, uint32_t frames)
{
    audio_gain_move(&mixer->gain, gain, frames);
}

// What replaces the frames that did not come, from frame `from` of the block.
static bool add_tail(struct mixer *mixer, struct mixer_stream *one, size_t from, size_t frames)
{
    if (one->tail >= AUDIO_TAIL || from >= frames) {
        return false;
    }
    const uint32_t channels = mixer->format.channels;
    one->tail =
        audio_mix_tail(mixer->sum + from * channels, one->from, channels, frames - from, one->tail);
    return true;
}

// The program's frames end here, and the next ones are not there.
static void begin_gap(struct mixer *mixer, struct mixer_stream *one)
{
    one->sounding = false;
    audio_ring_miss(&one->ring);
    if (one->audible) {
        begin_tail(one, mixer->format.channels);
    }
}

// Adds one program. Returns whether it changed the sum in more than adding whole samples to it.
static bool add_stream(struct mixer *mixer, struct mixer_stream *one, size_t frames, bool *heard)
{
    const uint32_t channels = mixer->format.channels;
    size_t before = frames;
    const size_t count =
        one->there ? audio_ring_read(&one->ring, mixer->next, mixer->one, frames, &before) : 0;
    if (one->sounding && before > 0) {
        begin_gap(mixer, one);
    }
    // Also when new frames follow: they come in while the old ones go out.
    const size_t end = count > 0 ? before + count : frames;
    bool touched = add_tail(mixer, one, 0, end);
    if (count == 0) {
        return touched;
    }

    if (one->began && !one->sounding) {
        audio_gain_init(&one->fade, 0);
        audio_gain_move(&one->fade, 1, AUDIO_TAIL);
    }
    one->began = one->sounding = true;
    if (one->audible) {
        touched |= !audio_gain_is_one(&one->fade);
        audio_mix(mixer->sum + before * channels, mixer->one, channels, count, &one->fade);
        *heard = true;
    }
    memset(one->last, 0, channels * sizeof(float));
    struct audio_gain now = one->fade;
    audio_mix(one->last, mixer->one + (count - 1) * channels, channels, 1, &now);
    if (end < frames) {
        begin_gap(mixer, one);
        touched |= add_tail(mixer, one, end, frames);
    }
    return touched;
}

static void to_mono(float *samples, uint32_t channels, size_t frames)
{
    for (size_t i = 0; i < frames; i++) {
        const float middle = (samples[i * channels] + samples[i * channels + 1]) / 2;
        samples[i * channels] = samples[i * channels + 1] = middle;
    }
}

static void write_block(struct mixer *mixer, size_t frames)
{
    const uint32_t channels = mixer->format.channels;
    memset(mixer->sum, 0, frames * channels * sizeof(float));
    unsigned programs = 0;
    bool touched = false;
    for (uint32_t s = 0; s < mixer->streams_end; s++) {
        struct mixer_stream *one = &mixer->streams[s];
        if (one->there || one->tail < AUDIO_TAIL) {
            bool heard = false;
            touched |= add_stream(mixer, one, frames, &heard);
            programs += heard;
        }
    }
    while (mixer->streams_end > 0 && !mixer->streams[mixer->streams_end - 1].there &&
           mixer->streams[mixer->streams_end - 1].tail >= AUDIO_TAIL) {
        mixer->streams_end--;
    }

    if (mixer->mono && channels >= 2) {
        to_mono(mixer->sum, channels, frames);
        touched = true;
    }
    touched |= programs > 1 || (programs > 0 && !audio_gain_is_one(&mixer->gain));
    audio_scale(mixer->sum, channels, frames, &mixer->gain);
    // One program alone, at full volume, reaches the card as it is; so does silence.
    if (touched && mixer->format.encoding == AUDIO_SIGNED && mixer->format.bits <= 16) {
        audio_dither(mixer->sum, frames * channels, mixer->format.bits, &mixer->noise);
    }

    const size_t place = (size_t)(mixer->next & (mixer->card_frames - 1));
    const size_t behind = mixer->card_frames - place;
    const size_t here = frames < behind ? frames : behind;
    audio_from_float(&mixer->format, mixer->sum,
                     (uint8_t *)mixer->card + place * mixer->format.frame_bytes, here * channels);
    audio_from_float(&mixer->format, mixer->sum + here * channels, mixer->card,
                     (frames - here) * channels);
    mixer->next += frames;
}

// The place after `next` at which a cycle of a program ends.
static uint64_t next_end(const struct mixer *mixer)
{
    uint64_t end = on_grid(mixer->next) + MIXER_REST;
    for (uint32_t s = 0; s < mixer->streams_end; s++) {
        const struct mixer_stream *one = &mixer->streams[s];
        if (!one->there) {
            continue;
        }
        uint64_t its = mixer->next - mixer->next % one->cycle;
        do {
            its += one->cycle;
        } while (on_grid(its) <= mixer->next);
        end = on_grid(its) < end ? on_grid(its) : end;
    }
    return end;
}

uint64_t mixer_cycle(struct mixer *mixer, const struct audio_line *line, uint64_t now)
{
    const double frame = audio_line_frame(line, now);
    const uint64_t played = frame > 0 ? (uint64_t)frame : 0;
    if (mixer->jumps != line->jumps) {
        mixer->jumps = line->jumps;
        mixer->next = on_grid(played + mixer->margin) + MIXER_GRID;
    }
    else if (played >= mixer->next) {
        // The thread slept too long. What the card has played is over.
        const uint64_t from = on_grid(played) + 2 * MIXER_GRID;
        mixer->skipped += from - mixer->next;
        mixer->next = from;
    }
    for (;;) {
        const uint64_t wake = audio_line_ticks(line, (double)mixer->next - mixer->margin);
        if (wake > now) {
            return wake;
        }
        const uint64_t end = next_end(mixer);
        while (mixer->next < end) {
            const uint64_t left = end - mixer->next;
            write_block(mixer, left < MIXER_BLOCK ? (size_t)left : MIXER_BLOCK);
        }
    }
}

uint64_t mixer_program_wake(const struct audio_line *line, uint64_t frame, uint32_t cycle,
                            uint32_t margin)
{
    return audio_line_ticks(line, (double)frame - margin - MIXER_GRID - cycle);
}

uint64_t mixer_program_first(const struct audio_line *line, uint64_t now, uint64_t from,
                             uint32_t cycle, uint32_t margin)
{
    const double at = audio_line_frame(line, now) + margin + MIXER_GRID + cycle;
    const uint64_t frame = at > 0 ? (uint64_t)at + 1 : 0;
    const uint64_t first = frame > from ? frame : from;
    return (first + cycle - 1) / cycle * cycle;
}
