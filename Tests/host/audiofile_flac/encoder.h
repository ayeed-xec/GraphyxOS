// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// A small FLAC encoder that draws every choice of the format by lot: kinds of subframes, orders,
// factors, partitions, plain and wasted bits, ways of storing two channels. It has nothing of the
// decoder in it, so that a mistake there does not hide behind the same one here.

#ifndef AUDIOFILE_FLAC_ENCODER_H
#define AUDIOFILE_FLAC_ENCODER_H

#include "../audiofile_wav/memory.h"
#include "audio_flac.h"
#include "md5.h"

static uint64_t state = 0x9e3779b97f4a7c15;
static uint32_t any(uint32_t below)
{
    state ^= state << 13;
    state ^= state >> 7;
    state ^= state << 17;
    return (uint32_t)(state >> 20) % below;
}

struct writer {
    uint8_t *bytes;
    size_t bits, room;
};

static void write_bits(struct writer *w, uint64_t value, uint32_t count)
{
    while (count-- > 0) {
        if (w->bits / 8 == w->room) {
            w->room = w->room * 2 + 64;
            w->bytes = realloc(w->bytes, w->room);
            if (w->bytes == NULL) {
                abort();
            }
        }
        if (w->bits % 8 == 0) {
            w->bytes[w->bits / 8] = 0;
        }
        w->bytes[w->bits / 8] |= (uint8_t)((value >> count & 1) << (7 - w->bits % 8));
        w->bits++;
    }
}

static uint32_t sum_of(const uint8_t *bytes, size_t count, uint32_t polynomial, uint32_t width)
{
    uint32_t sum = 0;
    for (size_t i = 0; i < count * 8; i++) {
        const uint32_t bit = bytes[i / 8] >> (7 - i % 8) & 1;
        const uint32_t top = sum >> (width - 1) & 1;
        sum = (sum << 1 ^ (top ^ bit ? polynomial : 0)) & ((1u << width) - 1);
    }
    return sum;
}

enum { MOST = 700 };

static uint32_t width_of(int64_t value) // with its sign
{
    uint32_t bits = 1;
    while (value < -(1ll << (bits - 1)) || value >= 1ll << (bits - 1)) {
        bits++;
    }
    return bits;
}

static void write_residual(struct writer *w, const int64_t *rest, uint32_t frames, uint32_t order)
{
    uint32_t partition_order = 0;
    while (any(3) != 0 && frames % (2u << partition_order) == 0 &&
           frames >> (partition_order + 1) >= order) {
        partition_order++;
    }
    uint32_t method = any(2);
    for (uint32_t i = order; i < frames; i++) { // the first method has no codes for large numbers
        method = width_of(rest[i]) > 17 ? 1 : method;
    }
    const uint32_t wide = method ? 5 : 4;
    write_bits(w, method, 2);
    write_bits(w, partition_order, 4);
    const uint32_t size = frames >> partition_order;
    for (uint32_t p = 0; p < 1u << partition_order; p++) {
        const uint32_t begin = p == 0 ? order : p * size, end = (p + 1) * size;
        uint32_t need = 1;
        bool zeros = true;
        for (uint32_t i = begin; i < end; i++) {
            const uint32_t bits = width_of(rest[i]);
            need = bits > need ? bits : need;
            zeros = zeros && rest[i] == 0;
        }
        if (zeros || (need < 32 && any(4) == 0)) {
            const uint32_t plain = zeros ? any(2) : need;
            write_bits(w, (1u << wide) - 1, wide);
            write_bits(w, plain, 5);
            for (uint32_t i = begin; i < end; i++) {
                write_bits(w, (uint64_t)rest[i], plain);
            }
            continue;
        }
        // Near the right one, so that the numbers of zeros stay small and differ.
        uint32_t low = need > 3 ? need - 3 : any(2);
        low = low < (1u << wide) - 2 ? low : (1u << wide) - 2;
        write_bits(w, low, wide);
        for (uint32_t i = begin; i < end; i++) {
            const uint64_t folded =
                rest[i] < 0 ? (uint64_t)(-rest[i]) * 2 - 1 : (uint64_t)rest[i] * 2;
            for (uint64_t k = folded >> low; k > 0; k--) {
                write_bits(w, 0, 1);
            }
            write_bits(w, 1, 1);
            write_bits(w, folded, low);
        }
    }
}

static void write_subframe(struct writer *w, const int64_t *given, uint32_t frames, uint32_t bits)
{
    int64_t x[MOST], rest[MOST];
    uint32_t wasted = 0;
    int64_t all = 0;
    bool same = true;
    for (uint32_t i = 0; i < frames; i++) {
        all |= given[i];
        same = same && given[i] == given[0];
    }
    while (all != 0 && (all >> wasted & 1) == 0 && any(8) != 0) {
        wasted++;
    }
    for (uint32_t i = 0; i < frames; i++) {
        x[i] = given[i] >> wasted;
    }
    bits -= wasted;

    static const int32_t fixed[5][4] = {{0}, {1}, {2, -1}, {3, -3, 1}, {4, -6, 4, -1}};
    int32_t factors[32] = {0};
    uint32_t kind = any(4), order = 0, shift = 0, precision = 0;
    if (kind == 2) {
        order = any(5);
        memcpy(factors, fixed[order], sizeof fixed[0]);
    }
    else if (kind == 3) {
        order = 1 + any(32);
        precision = 3 + any(13);
        shift = any(precision);
        for (uint32_t i = 0; i < order; i++) { // about one in all, which fits a slow wave
            factors[i] = (int32_t)any(1u << precision) - (1 << (precision - 1));
            factors[i] /= (int32_t)order;
        }
    }
    kind = order > frames ? 1 : kind;
    for (uint32_t i = order; i < frames && kind >= 2; i++) {
        int64_t sum = 0;
        for (uint32_t k = 0; k < order; k++) {
            sum += factors[k] * x[i - 1 - k];
        }
        rest[i] = x[i] - (sum >> shift);
        if (rest[i] > INT32_MAX || rest[i] <= INT32_MIN) {
            kind = 1;
        }
    }
    kind = kind == 0 && !same ? 1 : kind;
    write_bits(w, kind < 2 ? kind : kind == 2 ? 8 + order : 31 + order, 7);
    write_bits(w, wasted > 0, 1);
    if (wasted > 0) {
        write_bits(w, 1, wasted);
    }
    const uint32_t plain = kind == 0 ? 1 : kind == 1 ? frames : order;
    for (uint32_t i = 0; i < plain; i++) {
        write_bits(w, (uint64_t)x[i], bits);
    }
    if (kind == 3) {
        write_bits(w, precision - 1, 4);
        write_bits(w, shift, 5);
        for (uint32_t i = 0; i < order; i++) {
            write_bits(w, (uint64_t)(int64_t)factors[i], precision);
        }
    }
    if (kind >= 2) {
        write_residual(w, rest, frames, order);
    }
}

static void write_number(struct writer *w, uint64_t number)
{
    if (number < 0x80) {
        write_bits(w, number, 8);
        return;
    }
    uint32_t more = 1;
    while (more < 6 && number >> (6 * more + 6 - more) != 0) {
        more++;
    }
    write_bits(w, (0xff00u >> (more + 1) & 0xff) | (more < 6 ? number >> (6 * more) : 0), 8);
    while (more-- > 0) {
        write_bits(w, 0x80 | (number >> (6 * more) & 0x3f), 8);
    }
}

// What is made, and the samples that have to come back.
struct made {
    struct writer w;
    struct audio_flac_info info;
    int32_t *samples;
    size_t starts[64]; // of the blocks, in bytes
    uint64_t firsts[64];
    uint32_t blocks;
};

static void write_block(struct made *m, uint64_t number, bool varying, const int32_t *samples,
                        uint32_t frames)
{
    struct writer *w = &m->w;
    const uint32_t channels = m->info.channels, bits = m->info.bits;
    const size_t start = w->bits / 8;
    write_bits(w, 0x7ffc, 15);
    write_bits(w, varying, 1);
    const uint32_t size = frames == 192   ? 1
                          : frames == 576 ? 2
                          : frames == 256 ? 8
                          : frames == 512 ? 9
                          : frames <= 256 ? 6
                                          : 7;
    const uint32_t rate = m->info.rate == 44100 ? 9 : any(2) ? 0 : 13;
    const uint32_t way = channels == 2 && any(4) ? 8 + any(3) : channels - 1;
    write_bits(w, size, 4);
    write_bits(w, rate, 4);
    write_bits(w, way, 4);
    static const uint8_t codes[33] = {[8] = 1, [12] = 2, [16] = 4, [20] = 5, [24] = 6, [32] = 7};
    write_bits(w, codes[bits], 3);
    write_bits(w, 0, 1);
    write_number(w, number);
    if (size == 6 || size == 7) {
        write_bits(w, frames - 1, size == 6 ? 8 : 16);
    }
    if (rate == 13) {
        write_bits(w, m->info.rate, 16);
    }
    write_bits(w, sum_of(w->bytes + start, w->bits / 8 - start, 0x07, 8), 8);
    for (uint32_t c = 0; c < channels; c++) {
        int64_t one[MOST];
        for (uint32_t i = 0; i < frames; i++) {
            const int64_t a = samples[i * channels], b = way >= 8 ? samples[i * channels + 1] : 0;
            one[i] = way < 8                               ? samples[i * channels + c]
                     : (way == 9) == (c == 0) && way != 10 ? a - b
                     : way == 10                           ? (c == 0 ? (a + b) >> 1 : a - b)
                                                           : (way == 8 ? a : b);
        }
        const bool side = (way == 9 && c == 0) || (way != 9 && way >= 8 && c == 1);
        write_subframe(w, one, frames, bits + side);
    }
    write_bits(w, 0, (8 - w->bits % 8) % 8);
    write_bits(w, sum_of(w->bytes + start, w->bits / 8 - start, 0x8005, 16), 16);
}

static struct made make(uint32_t channels, uint32_t bits, uint32_t blocks, bool varying,
                        uint64_t base)
{
    struct made m = {.blocks = blocks};
    const uint32_t block = any(2) ? 576 : 16 + any(MOST - 16);
    m.info = (struct audio_flac_info){
        .least_block = varying ? 16 : block,
        .most_block = varying ? MOST : block,
        .rate = any(2) ? 44100 : 1 + any(65535),
        .channels = channels,
        .bits = bits,
    };
    uint32_t sizes[64];
    for (uint32_t b = 0; b < blocks; b++) {
        sizes[b] = varying ? 16 + any(MOST - 16) : b + 1 == blocks ? 1 + any(block) : block;
        m.firsts[b] = m.info.frames;
        m.info.frames += sizes[b];
    }

    // Waves of any height with a little noise, full scale, silence, and bits that are all zeros.
    m.samples = malloc(m.info.frames * channels * sizeof *m.samples);
    if (m.samples == NULL) {
        abort();
    }
    const double full = ldexp(1, (int)bits - 1);
    for (uint32_t b = 0; b < blocks; b++) {
        for (uint32_t c = 0; c < channels; c++) {
            const double height = any(5) == 0   ? 1.5 * full
                                  : any(5) == 0 ? 0
                                                : full / (1 + any(500));
            const double speed = any(1000) / 1000.0, noise = any(3) * full / 5000;
            const uint32_t zeros = any(4) == 0 ? any(bits - 1) : 0;
            for (uint32_t i = 0; i < sizes[b]; i++) {
                double value = height * sin(speed * i) + noise * (any(2001) - 1000.0) / 1000;
                value = fmin(fmax(floor(value), -full), full - 1);
                m.samples[(m.firsts[b] + i) * channels + c] =
                    (int32_t)((int64_t)((uint64_t)(int64_t)value >> zeros << zeros));
            }
        }
    }

    struct md5 md5;
    md5_init(&md5);
    for (size_t i = 0; i < m.info.frames * channels; i++) {
        uint8_t bytes[4];
        for (int k = 0; k < 4; k++) {
            bytes[k] = (uint8_t)((uint32_t)m.samples[i] >> (8 * k));
        }
        md5_add(&md5, bytes, (bits + 7) / 8);
    }
    md5_end(&md5, m.info.md5);

    write_bits(&m.w, AUDIO_CODE('f', 'L', 'a', 'C'), 32);
    write_bits(&m.w, AUDIO_FLAC_INFO, 32);
    write_bits(&m.w, m.info.least_block, 16);
    write_bits(&m.w, m.info.most_block, 16);
    write_bits(&m.w, 0, 48); // the sizes of blocks in bytes, of which the larger follows below
    write_bits(&m.w, m.info.rate, 20);
    write_bits(&m.w, channels - 1, 3);
    write_bits(&m.w, bits - 1, 5);
    write_bits(&m.w, m.info.frames, 36);
    for (int i = 0; i < 16; i++) {
        write_bits(&m.w, m.info.md5[i], 8);
    }
    write_bits(&m.w, 0x81000003, 32); // the last one: three bytes of padding
    write_bits(&m.w, 0, 24);
    for (uint32_t b = 0; b < blocks; b++) {
        m.starts[b] = m.w.bits / 8;
        write_block(&m, varying ? base + m.firsts[b] : base + b, varying,
                    m.samples + m.firsts[b] * channels, sizes[b]);
    }
    // Nobody has to say how large the blocks are, unless one is larger than plain samples.
    size_t most = 0, plain = 0;
    for (uint32_t b = 0; b < blocks; b++) {
        const size_t end = b + 1 < blocks ? m.starts[b + 1] : m.w.bits / 8;
        most = end - m.starts[b] > most ? end - m.starts[b] : most;
    }
    plain = (size_t)m.info.most_block * channels * bits / 8;
    if (most > plain || any(2)) {
        for (int i = 0; i < 3; i++) {
            m.w.bytes[15 + i] = (uint8_t)(most >> (8 * (2 - i)));
        }
    }
    return m;
}

static void drop_made(struct made *m)
{
    free(m->w.bytes);
    free(m->samples);
}

#endif
