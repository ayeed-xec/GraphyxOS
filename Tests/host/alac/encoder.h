// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Packets of Apple Lossless in which every choice of the format is drawn by lot, also those that
// encoders do not make: any order and shift, cut bits, mixed channels, pieces without sound.

#ifndef ALAC_ENCODER_H
#define ALAC_ENCODER_H

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "audio_alac.h"

static uint64_t state = 0x9e3779b97f4a7c15;
static uint32_t any(uint32_t below)
{
    state ^= state << 13;
    state ^= state >> 7;
    state ^= state << 17;
    return (uint32_t)(state >> 20) % below;
}

enum { MOST_FRAMES = 600, MOST_BYTES = 1 << 20 };

struct writer {
    uint8_t *bytes;
    size_t bits;
};

static void write_bits(struct writer *w, uint64_t value, uint32_t count)
{
    while (count-- > 0) {
        if (w->bits / 8 == MOST_BYTES) {
            abort();
        }
        if (w->bits % 8 == 0) {
            w->bytes[w->bits / 8] = 0;
        }
        w->bytes[w->bits / 8] |= (uint8_t)((value >> count & 1) << (7 - w->bits % 8));
        w->bits++;
    }
}

static int32_t wrap(int64_t value, uint32_t bits)
{
    const uint64_t sign = 1ull << (bits - 1);
    return (int32_t)(int64_t)((((uint64_t)value & (2 * sign - 1)) ^ sign) - sign);
}

static uint32_t floor_log2(uint32_t value)
{
    uint32_t log = 0;
    while (value >>= 1) {
        log++;
    }
    return log;
}

// `ones` ones and a zero for each whole `most`, and then the rest, in which 0 takes a bit less.
static void write_number(struct writer *w, uint32_t number, uint32_t most, uint32_t low,
                         uint32_t plain)
{
    if (most == 0 || number / most >= 9) {
        write_bits(w, 0x1ff, 9);
        write_bits(w, number, plain);
        return;
    }
    write_bits(w, (1ull << (number / most + 1)) - 2, number / most + 1);
    const uint32_t rest = number % most;
    write_bits(w, rest == 0 ? 0 : rest + 1, rest == 0 ? low - 1 : low);
}

static void write_rest(struct writer *w, const struct audio_alac_info *info, uint32_t factor,
                       uint32_t bits, const int32_t *rest, uint32_t frames)
{
    const uint32_t history = info->history * factor / 4;
    uint32_t mean = info->first_history, less = 0;
    for (uint32_t i = 0; i < frames;) {
        const int64_t x = rest[i++];
        uint32_t low = floor_log2((mean >> 9) + 3);
        low = low < info->most_bits ? low : info->most_bits;
        const uint32_t code = (uint32_t)(x < 0 ? -2 * x - 1 : 2 * x);
        write_number(w, code - less, (1u << low) - 1, low, bits);
        mean = code - less > 0xffff ? 0xffff : history * code + mean - (history * mean >> 9);
        less = 0;
        if (mean < 128 && i < frames) {
            uint32_t run = 0;
            while (i + run < frames && rest[i + run] == 0 && run < 65535) {
                run++;
            }
            const uint32_t width =
                (mean == 0 ? 32 : 31 - floor_log2(mean)) - 24 + ((mean + 16) >> 6);
            const uint32_t mask = (uint32_t)((1ull << info->most_bits) - 1);
            write_number(w, run, ((1u << width) - 1) & mask, width, 16);
            i += run;
            less = run < 65535; // the next one is not 0, or there is none
            mean = 0;
        }
    }
}

static int32_t sign_of(int64_t value)
{
    return value > 0 ? 1 : value < 0 ? -1 : 0;
}

// What is left of `x` when it is predicted as the decoder will. False when a number is too large
// for the code, which cannot happen with bits < 32.
static void leave_rest(const int32_t *x, int32_t *rest, uint32_t frames, int16_t *factors,
                       uint32_t order, uint32_t shift, uint32_t bits)
{
    for (uint32_t i = 0; i < frames; i++) {
        if (i == 0 || order == 0) {
            rest[i] = x[i];
            continue;
        }
        if (order == 31 || i <= order) {
            rest[i] = wrap((int64_t)x[i] - x[i - 1], bits);
            continue;
        }
        const int64_t base = x[i - order - 1];
        int64_t sum = 1ll << (shift - 1);
        for (uint32_t k = 0; k < order; k++) {
            sum += (int64_t)factors[k] * wrap(x[i - 1 - k] - base, 32);
        }
        rest[i] = wrap(x[i] - base - (wrap(sum, 32) >> shift), bits);
        int64_t left = rest[i];
        const int32_t direction = sign_of(left);
        for (uint32_t k = order; k-- > 0 && left * direction > 0;) {
            const int64_t away = wrap(base - x[i - 1 - k], 32);
            factors[k] = (int16_t)(factors[k] - sign_of(away) * direction);
            const int64_t size = away < 0 ? -away : away;
            left = wrap(left - (int64_t)(order - k) * ((size * direction) >> shift), 32);
        }
    }
}

static void write_element(struct writer *w, const struct audio_alac_info *info, uint32_t channels,
                          uint32_t frames, const int32_t *samples)
{
    const uint32_t stride = info->channels;
    const bool partial = frames != info->frames || any(4) == 0, plain = any(8) == 0;
    uint32_t cut = plain ? 0 : any(3) * 8;
    if (!plain && info->bits == 32 && channels == 2 && cut == 0) {
        cut = 8; // a difference would have 33 bits
    }
    cut = cut >= info->bits ? 0 : cut;
    write_bits(w, channels == 2 ? 1 : any(2) * 3, 3);
    write_bits(w, any(16), 4);
    write_bits(w, 0, 12);
    write_bits(w, partial, 1);
    write_bits(w, cut / 8, 2);
    write_bits(w, plain, 1);
    if (partial) {
        write_bits(w, frames, 32);
    }
    if (plain) {
        for (uint32_t i = 0; i < frames; i++) {
            for (uint32_t c = 0; c < channels; c++) {
                write_bits(w, (uint64_t)(int64_t)samples[i * stride + c], info->bits);
            }
        }
        return;
    }

    const uint32_t bits = info->bits - cut + channels - 1, mix_shift = any(7);
    const int32_t mix = channels == 2 && any(3) ? (int32_t)any(1u << mix_shift) + 1 : 0;
    static int32_t both[2][MOST_FRAMES], rest[2][MOST_FRAMES], once[MOST_FRAMES];
    for (uint32_t i = 0; i < frames; i++) {
        const int32_t left = samples[i * stride] >> cut;
        const int32_t right = channels == 2 ? samples[i * stride + 1] >> cut : 0;
        both[0][i] = left;
        both[1][i] = right;
        if (mix != 0) {
            const int32_t difference = left - right;
            both[0][i] = right + (int32_t)((int64_t)mix * difference >> mix_shift);
            both[1][i] = difference;
        }
    }
    write_bits(w, mix_shift, 8);
    write_bits(w, (uint64_t)(int64_t)mix, 8);
    uint32_t factors_of_mean[2];
    for (uint32_t c = 0; c < channels; c++) {
        static const uint32_t usual[] = {0, 4, 8, 31};
        const uint32_t order = any(2) ? usual[any(4)] : any(32);
        const uint32_t shift = 1 + any(15);
        const bool twice = any(4) == 0;
        int16_t factors[31];
        write_bits(w, twice, 4);
        write_bits(w, shift, 4);
        write_bits(w, factors_of_mean[c] = any(8), 3);
        write_bits(w, order, 5);
        for (uint32_t k = 0; k < order; k++) {
            const int32_t whole = 1 << shift;
            factors[k] = (int16_t)(any(4) == 0 ? any(65536) : (uint32_t)(whole >> (k + 1)));
            write_bits(w, (uint16_t)factors[k], 16);
        }
        leave_rest(both[c], twice ? once : rest[c], frames, factors, order, shift, bits);
        if (twice) {
            leave_rest(once, rest[c], frames, NULL, 31, 0, bits);
        }
    }
    for (uint32_t i = 0; i < frames && cut > 0; i++) {
        for (uint32_t c = 0; c < channels; c++) {
            write_bits(w, (uint32_t)samples[i * stride + c], cut);
        }
    }
    for (uint32_t c = 0; c < channels; c++) {
        write_rest(w, info, factors_of_mean[c], bits, rest[c], frames);
    }
}

static void write_pieces(struct writer *w)
{
    while (any(4) == 0) {
        uint32_t size = any(2) ? any(14) : any(300);
        if (any(2)) { // data that is not sound
            const bool aligned = any(2);
            write_bits(w, 4, 3);
            write_bits(w, any(16), 4);
            write_bits(w, aligned, 1);
            write_bits(w, size < 255 ? size : 255, 8);
            if (size >= 255) {
                write_bits(w, size - 255, 8);
            }
            if (aligned) {
                write_bits(w, 0, (8 - w->bits % 8) % 8);
            }
        }
        else {
            size = size < 269 ? size : 269;
            write_bits(w, 6, 3);
            write_bits(w, size < 15 ? size : 15, 4);
            if (size >= 15) {
                write_bits(w, size - 14, 8);
            }
        }
        while (size-- > 0) {
            write_bits(w, any(256), 8);
        }
    }
}

// Writes a packet and returns its size. Channels from `written` on are missing in it.
static size_t write_packet(uint8_t *bytes, const struct audio_alac_info *info, uint32_t frames,
                           const int32_t *samples, uint32_t written)
{
    struct writer w = {bytes, 0};
    for (uint32_t c = 0; c < written;) {
        write_pieces(&w);
        const uint32_t channels = written - c >= 2 && any(3) ? 2 : 1;
        write_element(&w, info, channels, frames, samples + c);
        c += channels;
    }
    write_bits(&w, 7, 3);
    return (w.bits + 7) / 8;
}

static struct audio_alac_info any_info(void)
{
    static const uint32_t widths[] = {16, 20, 24, 32};
    const bool usual = any(2);
    return (struct audio_alac_info){
        .frames = 1 + any(MOST_FRAMES),
        .bits = widths[any(4)],
        .channels = 1 + any(AUDIO_ALAC_CHANNELS),
        .rate = 44100,
        .history = usual ? 40 : (uint8_t)any(256),
        .first_history = usual ? 10 : (uint8_t)any(256),
        .most_bits = usual ? 14 : (uint8_t)(1 + any(31)),
    };
}

static void write_cookie(uint8_t cookie[24], const struct audio_alac_info *info)
{
    struct writer w = {cookie, 0};
    write_bits(&w, info->frames, 32);
    write_bits(&w, 0, 8);
    write_bits(&w, info->bits, 8);
    write_bits(&w, info->history, 8);
    write_bits(&w, info->first_history, 8);
    write_bits(&w, info->most_bits, 8);
    write_bits(&w, info->channels, 8);
    write_bits(&w, 255, 16);
    write_bits(&w, info->most_bytes, 32);
    write_bits(&w, 0, 32);
    write_bits(&w, info->rate, 32);
}

// Silence, waves, steps and noise, each for some frames and with its own height.
static void any_samples(int32_t *samples, const struct audio_alac_info *info, uint32_t frames)
{
    for (uint32_t c = 0; c < info->channels; c++) {
        const uint32_t height = 1 + any(info->bits - 1);
        int64_t value = 0, speed = 0;
        for (uint32_t i = 0; i < frames;) {
            const uint32_t kind = any(4);
            for (uint32_t end = i + 1 + any(200); i < end && i < frames; i++) {
                const int64_t noise = (int64_t)any(1u << (height - 1)) - (1ll << (height - 1)) / 2;
                speed += noise / 16 - value / 64;
                value = kind == 0 ? 0 : kind == 1 ? value + speed / 4 : kind == 2 ? noise : value;
                samples[i * info->channels + c] = wrap(value, info->bits);
            }
        }
    }
}

#endif
