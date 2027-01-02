// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2011 Apple Inc. All rights reserved.
// Copyright (c) 2026 The GRAPHYX Authors

// Derived from the decoder that Apple published (ALACDecoder.cpp, ag_dec.c, dp_dec.c and
// matrix_dec.c of github.com/macosforge/alac, commit c38887c5). Changed: written anew as one file
// in C that takes no memory, gives integers in place of packed bytes, and checks every length that
// a packet claims.

#include "audio_alac.h"

#include <string.h>

#include "audio_bits.h"

enum {
    COOKIE = 24,
    LAYOUT = 24, // may follow the cookie
    WRAPPING = 12,

    // The kinds of elements that a packet is made of.
    ONE_CHANNEL = 0,
    TWO_CHANNELS = 1,
    LOW_CHANNEL = 3,
    DATA = 4,
    FILLER = 6,
    END = 7,

    LONGEST_PREFIX = 9, // ones, after which a number stands as it is
    MEAN_SHIFT = 9,
    MOST_MEAN = 0xffff,
    NEAR_ZERO = 1 << (MEAN_SHIFT - 2),
    ZERO_RUN_BITS = 16,
    LONGEST_RUN = 65535,
    MOST_ORDER = 31,
    DIFFERENCES = 31, // in place of an order: each number is the difference to the one before
};

static uint32_t big32(const uint8_t *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static bool is_called(const uint8_t *p, const char *name)
{
    return memcmp(p + 4, name, 4) == 0;
}

bool audio_alac_read_info(const uint8_t *cookie, size_t count, struct audio_alac_info *info)
{
    // Older files have the format and the cookie itself wrapped up as atoms.
    if (count >= WRAPPING && is_called(cookie, "frma")) {
        cookie += WRAPPING;
        count -= WRAPPING;
    }
    if (count >= WRAPPING && is_called(cookie, "alac")) {
        cookie += WRAPPING;
        count -= WRAPPING;
    }
    if (count < COOKIE) {
        return false;
    }
    *info = (struct audio_alac_info){
        .frames = big32(cookie),
        .bits = cookie[5],
        .history = cookie[6],
        .first_history = cookie[7],
        .most_bits = cookie[8],
        .channels = cookie[9],
        .most_bytes = big32(cookie + 12),
        .rate = big32(cookie + 20),
    };
    if (count >= COOKIE + LAYOUT && is_called(cookie + COOKIE, "chan")) {
        // The encoder that Apple published writes it the wrong way round on today's processors.
        uint32_t tag = big32(cookie + COOKIE + 12);
        tag = (tag & 0xffff) == info->channels ? tag : __builtin_bswap32(tag);
        info->layout_tag = (tag & 0xffff) == info->channels ? tag : 0;
    }
    return cookie[4] == 0 && info->frames > 0 && info->frames <= AUDIO_ALAC_FRAMES &&
           (info->bits == 16 || info->bits == 20 || info->bits == 24 || info->bits == 32) &&
           info->channels > 0 && info->channels <= AUDIO_ALAC_CHANNELS && info->most_bits > 0;
}

size_t audio_alac_work(const struct audio_alac_info *info)
{
    return (size_t)info->frames * 2;
}

static uint32_t smaller(uint32_t a, uint32_t b)
{
    return a < b ? a : b;
}

// The lowest `bits` bits as a number with a sign.
static inline int32_t narrow(uint32_t value, uint32_t bits)
{
    return (int32_t)(value << (32 - bits)) >> (32 - bits);
}

// A number in the code of Golomb with this many low bits: ones, a zero, and the rest. After too
// many ones it stands there with `plain` bits.
static inline uint32_t take_number(struct bits *b, uint32_t low, uint32_t plain)
{
    if (b->have < 32) {
        bits_fill(b);
    }
    const uint32_t ones = (uint32_t)__builtin_clzll(~b->cache | 1);
    if (ones >= LONGEST_PREFIX) {
        bits_drop(b, LONGEST_PREFIX);
        return (uint32_t)bits_take(b, plain);
    }
    bits_drop(b, ones + 1);
    // The rests 0 and 1 are both 0, and then the last bit belongs to the next number.
    const uint32_t rest = (uint32_t)(b->cache >> (64 - low));
    bits_drop(b, low - (rest < 2));
    return ones * ((1u << low) - 1) + (rest < 2 ? 0 : rest - 1);
}

// What prediction left over. The codes follow the mean of the numbers so far, and where that is
// near zero, a code says how many zeros come next.
static bool read_rest(struct bits *b, const struct audio_alac_info *info, uint32_t factor,
                      uint32_t bits, int32_t *out, uint32_t frames)
{
    const uint32_t history = info->history * factor / 4;
    const uint32_t run_mask = info->most_bits < 32 ? (1u << info->most_bits) - 1 : UINT32_MAX;
    uint32_t mean = info->first_history;
    uint32_t after_run = 0;
    for (uint32_t i = 0; i < frames;) {
        const uint32_t scaled = (mean >> MEAN_SHIFT) + 3;
        const uint32_t low = smaller(31 - (uint32_t)__builtin_clz(scaled), info->most_bits);
        const uint32_t number = take_number(b, low, bits);
        const uint32_t code = number + after_run; // the lowest bit is the sign
        out[i++] = (int32_t)(((code + 1) >> 1) * ((0 - (code & 1)) | 1));
        mean += history * code - (history * mean >> MEAN_SHIFT);
        if (number > MOST_MEAN) {
            mean = MOST_MEAN;
        }
        after_run = 0;
        if (mean < NEAR_ZERO && i < frames) {
            const uint32_t zeros = mean == 0 ? 32 : (uint32_t)__builtin_clz(mean);
            const uint32_t width = zeros - 24 + ((mean + 16) >> 6);
            // The factor of the ones may be smaller than the rest says: run_mask.
            if (b->have < 32) {
                bits_fill(b);
            }
            const uint32_t ones = (uint32_t)__builtin_clzll(~b->cache | 1);
            uint32_t run;
            if (ones >= LONGEST_PREFIX) {
                bits_drop(b, LONGEST_PREFIX);
                run = (uint32_t)bits_take(b, ZERO_RUN_BITS);
            }
            else {
                bits_drop(b, ones + 1);
                const uint32_t rest = (uint32_t)(b->cache >> (64 - width));
                bits_drop(b, width - (rest < 2));
                run = ones * (((1u << width) - 1) & run_mask) + (rest < 2 ? 0 : rest - 1);
            }
            if (run > frames - i) {
                return false;
            }
            memset(out + i, 0, run * sizeof *out);
            i += run;
            after_run = run < LONGEST_RUN;
            mean = 0;
        }
        if (b->over) {
            return false;
        }
    }
    return true;
}

static inline int32_t sign_of(int32_t value)
{
    return (value > 0) - (value < 0);
}

static void sum_up(int32_t *out, uint32_t frames, uint32_t bits)
{
    for (uint32_t i = 1; i < frames; i++) {
        out[i] = narrow((uint32_t)out[i] + (uint32_t)out[i - 1], bits);
    }
}

// Adds what is predicted from the `order` numbers before. The factors learn: after each number
// they move by one in the direction that would have been better, those of the oldest first.
__attribute__((always_inline)) static inline void predict_order(int32_t *out, uint32_t frames,
                                                                int16_t *factors, uint32_t order,
                                                                uint32_t shift, uint32_t bits)
{
    const uint32_t half = 1u << (shift - 1);
    for (uint32_t i = order + 1; i < frames; i++) {
        const int32_t *last = out + i - 1;
        const uint32_t base = (uint32_t)out[i - order - 1];
        uint32_t sum = half;
        for (uint32_t k = 0; k < order; k++) {
            sum += (uint32_t)(int32_t)factors[k] * ((uint32_t) * (last - k) - base);
        }
        int32_t left = out[i];
        const int32_t direction = sign_of(left);
        out[i] = narrow((uint32_t)left + base + (uint32_t)((int32_t)sum >> shift), bits);
        for (uint32_t k = order; k-- > 0 && left * (int64_t)direction > 0;) {
            const int32_t distance = (int32_t)(base - (uint32_t) * (last - k));
            const int32_t sign = sign_of(distance) * direction;
            factors[k] = (int16_t)(factors[k] - sign);
            const int32_t step = (int32_t)((uint32_t)sign * (uint32_t)distance) >> shift;
            left = (int32_t)((uint32_t)left - (order - k) * (uint32_t)step);
        }
    }
}

static void predict(int32_t *out, uint32_t frames, int16_t *factors, uint32_t order, uint32_t shift,
                    uint32_t bits)
{
    if (order == 0) {
        return;
    }
    if (order == DIFFERENCES) {
        sum_up(out, frames, bits);
        return;
    }
    sum_up(out, smaller(frames, order + 1), bits);
    switch (order) { // those that encoders use
    case 4:
        predict_order(out, frames, factors, 4, shift, bits);
        break;
    case 8:
        predict_order(out, frames, factors, 8, shift, bits);
        break;
    default:
        predict_order(out, frames, factors, order, shift, bits);
        break;
    }
}

// How one channel is predicted.
struct channel {
    bool twice;
    uint32_t shift, factor, order;
    int16_t factors[MOST_ORDER];
};

static bool read_channel(struct bits *b, struct channel *c)
{
    c->twice = bits_take(b, 4) != 0;
    c->shift = (uint32_t)bits_take(b, 4);
    c->factor = (uint32_t)bits_take(b, 3);
    c->order = (uint32_t)bits_take(b, 5);
    for (uint32_t i = 0; i < c->order; i++) {
        c->factors[i] = (int16_t)bits_take_signed(b, 16);
    }
    return c->shift > 0 || c->order == 0 || c->order == DIFFERENCES;
}

// One or two channels. `frames` is what the packet has, which its first element may change.
static bool read_element(struct bits *b, const struct audio_alac_info *info, uint32_t channels,
                         bool first, uint32_t *frames, int32_t *work, int32_t *samples)
{
    bits_take(b, 4); // a number that nobody needs
    if (bits_take(b, 12) != 0) {
        return false;
    }
    const bool partial = bits_take(b, 1) != 0;
    const uint32_t cut = (uint32_t)bits_take(b, 2) * 8; // low bits that stand for themselves
    const bool plain = bits_take(b, 1) != 0;
    if (partial) {
        const uint32_t count = (uint32_t)bits_take(b, 32);
        if (count == 0 || count > info->frames || (!first && count != *frames)) {
            return false;
        }
        *frames = count;
    }
    const uint32_t count = *frames, stride = info->channels;
    if (plain) {
        if (cut != 0) {
            return false;
        }
        for (uint32_t i = 0; i < count && !b->over; i++) {
            for (uint32_t c = 0; c < channels; c++) {
                samples[i * stride + c] = (int32_t)bits_take_signed(b, info->bits);
            }
        }
        return !b->over;
    }

    // Two channels may be a sum and a difference, which has one bit more.
    const uint32_t bits = info->bits - cut + (channels - 1);
    const uint32_t mix_shift = (uint32_t)bits_take(b, 8);
    const int32_t mix = (int32_t)bits_take_signed(b, 8);
    if (cut >= info->bits || cut > 16 || bits > 32 || (mix != 0 && mix_shift > 31)) {
        return false;
    }
    struct channel how[2];
    for (uint32_t c = 0; c < channels; c++) {
        if (!read_channel(b, &how[c])) {
            return false;
        }
    }
    struct bits low = *b;
    for (uint64_t skip = (uint64_t)cut * channels * count; skip > 0;) {
        const uint32_t some = skip < 56 ? (uint32_t)skip : 56;
        bits_take(b, some);
        skip -= some;
        if (b->over) {
            return false;
        }
    }
    for (uint32_t c = 0; c < channels; c++) {
        int32_t *out = work + (size_t)c * info->frames;
        if (!read_rest(b, info, how[c].factor, bits, out, count)) {
            return false;
        }
        if (how[c].twice) {
            sum_up(out, count, bits);
        }
        predict(out, count, how[c].factors, how[c].order, how[c].shift, bits);
    }

    const int32_t *u = work, *v = work + info->frames;
    for (uint32_t i = 0; i < count; i++) {
        uint32_t both[2] = {(uint32_t)u[i], 0};
        if (channels == 2) {
            const uint32_t difference = (uint32_t)v[i];
            both[1] = difference;
            if (mix != 0) {
                const int32_t part = (int32_t)((uint32_t)mix * difference) >> mix_shift;
                both[0] += difference - (uint32_t)part;
                both[1] = both[0] - difference;
            }
        }
        for (uint32_t c = 0; c < channels; c++) {
            const uint32_t value = both[c] << cut | (uint32_t)bits_take(&low, cut);
            samples[i * stride + c] = narrow(value, info->bits);
        }
    }
    return true;
}

static bool skip_bytes(struct bits *b, uint32_t count)
{
    for (; count > 0 && !b->over; count--) {
        bits_take(b, 8);
    }
    return !b->over;
}

uint32_t audio_alac_decode(const struct audio_alac_info *info, const uint8_t *bytes, size_t count,
                           int32_t *work, int32_t *samples)
{
    struct bits b = bits_of(bytes, count);
    uint32_t frames = info->frames, done = 0;
    while (done < info->channels) {
        const uint32_t kind = (uint32_t)bits_take(&b, 3);
        uint32_t size;
        if (b.over) {
            return 0;
        }
        switch (kind) {
        case ONE_CHANNEL:
        case LOW_CHANNEL:
        case TWO_CHANNELS: {
            const uint32_t channels = kind == TWO_CHANNELS ? 2 : 1;
            if (channels > info->channels - done ||
                !read_element(&b, info, channels, done == 0, &frames, work, samples + done)) {
                return 0;
            }
            done += channels;
            break;
        }
        case DATA: {
            bits_take(&b, 4);
            const bool aligned = bits_take(&b, 1) != 0;
            size = (uint32_t)bits_take(&b, 8);
            size += size == 255 ? (uint32_t)bits_take(&b, 8) : 0;
            if (aligned) {
                bits_take(&b, b.have % 8);
            }
            if (!skip_bytes(&b, size)) {
                return 0;
            }
            break;
        }
        case FILLER:
            size = (uint32_t)bits_take(&b, 4);
            size += size == 15 ? (uint32_t)bits_take(&b, 8) - 1 : 0;
            if (!skip_bytes(&b, size)) {
                return 0;
            }
            break;
        case END: // channels that are missing are silent
            if (done == 0) {
                return 0;
            }
            for (uint32_t i = 0; i < frames; i++) {
                for (uint32_t c = done; c < info->channels; c++) {
                    samples[i * info->channels + c] = 0;
                }
            }
            return frames;
        default:
            return 0;
        }
    }
    return frames;
}
