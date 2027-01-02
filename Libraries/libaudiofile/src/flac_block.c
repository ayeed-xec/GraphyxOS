// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// One block of FLAC (RFC 9639 calls it a frame): its header, a subframe for each channel, and the
// checksums of both.

#include <string.h>

#include "audio_flac.h"
#include "flac.h"
#include "parts.h"

#define MOST_ORDER 32u

// A fuzzer does not guess checksums, so what is behind them is reached without them in its build.
#ifdef FUZZING_BUILD_MODE_UNSAFE_FOR_PRODUCTION
#define WRONG(sum, said) ((void)(sum), (void)(said), false)
#else
#define WRONG(sum, said) ((sum) != (said))
#endif

bool audio_flac_read_info(const uint8_t b[AUDIO_FLAC_INFO], struct audio_flac_info *info)
{
    const uint64_t packed = (uint64_t)big32(b + 10) << 32 | big32(b + 14);
    *info = (struct audio_flac_info){
        .least_block = big32(b) >> 16,
        .most_block = big32(b) & 0xffff,
        .most_bytes = big32(b + 6) & 0xffffff,
        .rate = (uint32_t)(packed >> 44),
        .channels = (packed >> 41 & 7) + 1,
        .bits = (packed >> 36 & 31) + 1,
        .frames = packed & 0xfffffffff,
    };
    memcpy(info->md5, b + 18, sizeof info->md5);
    return info->least_block >= 16 && info->most_block >= info->least_block && info->bits >= 4 &&
           info->rate > 0;
}

// Checksums with the polynomials x^8 + x^2 + x + 1 and x^16 + x^15 + x^2 + 1.
static uint8_t check8(const uint8_t *bytes, size_t count)
{
    uint32_t sum = 0;
    for (size_t i = 0; i < count; i++) {
        sum ^= bytes[i];
        for (int bit = 0; bit < 8; bit++) {
            sum = sum << 1 ^ (sum & 0x80 ? 0x107 : 0);
        }
    }
    return (uint8_t)sum;
}

static uint32_t entry16(uint32_t byte)
{
    uint32_t sum = byte << 8;
    for (int bit = 0; bit < 8; bit++) {
        sum = sum << 1 ^ (sum & 0x8000 ? 0x18005u : 0);
    }
    return sum & 0xffff;
}

static uint32_t check16(const uint8_t *bytes, size_t count)
{
    // Of the sixteen bits of the sum the upper ones are looked up in two halves.
    uint16_t high[16], low[16];
    for (uint32_t i = 0; i < 16; i++) {
        high[i] = (uint16_t)entry16(i << 4);
        low[i] = (uint16_t)entry16(i);
    }
    uint32_t sum = 0;
    for (size_t i = 0; i < count; i++) {
        const uint32_t top = (sum >> 8 ^ bytes[i]) & 0xff;
        sum = (sum << 8 & 0xffff) ^ high[top >> 4] ^ low[top & 15];
    }
    return sum;
}

// Bits, the highest of each byte first. `cache` has `have` of them at its top. What is below is
// zeros, or the bits that come next, which fill() puts there again. Behind the end come zeros, and
// `over` is set once one of them was taken.
struct bits {
    const uint8_t *next;
    const uint8_t *end;
    uint64_t cache;
    uint32_t have;
    bool over;
};

// At least 56 bits, unless the end is near.
static inline void fill(struct bits *b)
{
    if (b->end - b->next >= 8) {
        uint64_t more;
        memcpy(&more, b->next, sizeof more);
        b->cache |= __builtin_bswap64(more) >> b->have;
        b->next += (63 - b->have) >> 3;
        b->have |= 56;
        return;
    }
    while (b->have <= 56 && b->next < b->end) {
        b->cache |= (uint64_t)*b->next++ << (56 - b->have);
        b->have += 8;
    }
}

static inline void drop(struct bits *b, uint32_t count)
{
    if (count > b->have) {
        b->over = true;
        b->cache = 0;
        b->have = 0;
        return;
    }
    b->cache = count < 64 ? b->cache << count : 0;
    b->have -= count;
}

// 0 to 56 bits
static inline uint64_t take(struct bits *b, uint32_t count)
{
    if (count == 0) {
        return 0;
    }
    if (b->have < count) {
        fill(b);
    }
    const uint64_t value = b->cache >> (64 - count);
    drop(b, count);
    return value;
}

static inline int64_t take_signed(struct bits *b, uint32_t count)
{
    const uint64_t value = take(b, count);
    const uint64_t sign = count == 0 ? 0 : 1ull << (count - 1);
    return (int64_t)((value ^ sign) - sign);
}

// How many zeros come before a one, which is taken as well.
static inline uint32_t take_zeros(struct bits *b)
{
    uint32_t zeros = 0;
    for (;;) {
        if (b->have < 32) {
            fill(b);
        }
        if (b->have == 0) {
            b->over = true;
            return zeros;
        }
        const uint32_t some = b->cache == 0 ? 64 : (uint32_t)__builtin_clzll(b->cache);
        if (some < b->have) {
            drop(b, some + 1);
            return zeros + some;
        }
        zeros += b->have;
        drop(b, b->have);
    }
}

// What prediction left over: `count` numbers, the first `order` of the block being without one.
static bool read_residual(struct bits *b, uint32_t frames, uint32_t order, int32_t *out)
{
    const uint64_t method = take(b, 2);
    const uint32_t partitions = 1u << take(b, 4);
    if (method > 1 || frames % partitions != 0 || frames / partitions < order) {
        return false;
    }
    const uint32_t wide = method == 0 ? 4 : 5;
    uint32_t i = order;
    for (uint32_t p = 1; p <= partitions; p++) {
        const uint32_t end = frames / partitions * p;
        const uint32_t low = (uint32_t)take(b, wide);
        if (low == (1u << wide) - 1) { // plain numbers
            const uint32_t size = (uint32_t)take(b, 5);
            for (; i < end; i++) {
                out[i] = (int32_t)take_signed(b, size);
            }
        }
        else {
            const uint32_t most = UINT32_MAX >> low;
            uint32_t excess = 0;
            for (; i < end; i++) {
                const uint32_t high = take_zeros(b);
                excess |= high > most;
                const uint32_t value = high << low | (uint32_t)take(b, low);
                out[i] = (int32_t)(value >> 1 ^ (0 - (value & 1)));
            }
            if (excess != 0) {
                return false;
            }
        }
        if (b->over) {
            return false;
        }
    }
    return true;
}

// Adds to each number what the ones before it predict. `number` is wide enough for the sums when
// all samples are of `bits` bits; when one is not, that is seen, and what comes after it does not
// matter. The loops are made for each order.
#define RESTORE(name, sample, number, unsigned_number)                                             \
    static inline __attribute__((always_inline)) bool name##_order(                                \
        const int32_t *rest, sample *out, uint32_t frames, uint32_t order, const int32_t *factors, \
        uint32_t shift, uint32_t bits)                                                             \
    {                                                                                              \
        const int64_t low = -(1ll << (bits - 1)), high = -low - 1;                                 \
        bool outside = false;                                                                      \
        for (uint32_t i = order; i < frames; i++) {                                                \
            unsigned_number sum = 0;                                                               \
            for (uint32_t k = 0; k < order; k++) {                                                 \
                sum +=                                                                             \
                    (unsigned_number)(number)factors[k] * (unsigned_number)(number)out[i - 1 - k]; \
            }                                                                                      \
            const int64_t value =                                                                  \
                (int64_t)((uint64_t)((number)sum >> shift) + (uint64_t)(int64_t)rest[i]);          \
            outside |= value < low || value > high;                                                \
            out[i] = (sample)value;                                                                \
        }                                                                                          \
        return !outside;                                                                           \
    }                                                                                              \
    static bool name(const int32_t *rest, sample *out, uint32_t frames, uint32_t order,            \
                     const int32_t *factors, uint32_t shift, uint32_t bits)                        \
    {                                                                                              \
        switch (order) {                                                                           \
            CASES(name)                                                                            \
        default:                                                                                   \
            return name##_order(rest, out, frames, order, factors, shift, bits);                   \
        }                                                                                          \
    }
#define CASE(name, n)                                                                              \
    case n:                                                                                        \
        return name##_order(rest, out, frames, n, factors, shift, bits);
#define CASES(name)                                                                                \
    CASE(name, 1)                                                                                  \
    CASE(name, 2)                                                                                  \
    CASE(name, 3)                                                                                  \
    CASE(name, 4)                                                                                  \
    CASE(name, 5)                                                                                  \
    CASE(name, 6)                                                                                  \
    CASE(name, 7)                                                                                  \
    CASE(name, 8)                                                                                  \
    CASE(name, 9)                                                                                  \
    CASE(name, 10)                                                                                 \
    CASE(name, 11)                                                                                 \
    CASE(name, 12)

RESTORE(restore_short, int32_t, int32_t, uint32_t)
RESTORE(restore_long, int32_t, int64_t, uint64_t)
RESTORE(restore_wide, int64_t, int64_t, uint64_t)

// One channel of a block. Its samples go to `out`, or to `wide` when they have 33 bits; `rest` may
// be `out`.
static bool read_subframe(struct bits *b, uint32_t frames, uint32_t bits, int32_t *out,
                          int64_t *wide)
{
    const uint32_t head = (uint32_t)take(b, 8);
    const uint32_t type = head >> 1 & 63;
    const uint32_t wasted = head & 1 ? take_zeros(b) + 1 : 0;
    if (head >> 7 != 0 || b->over || wasted >= bits) {
        return false;
    }
    const bool is_wide = bits > 32;
    bits -= wasted;

    if (type <= 1) { // one value for all, or all of them
        int64_t value = 0;
        for (uint32_t i = 0; i < frames; i++) {
            if (i == 0 || type == 1) {
                value = take_signed(b, bits);
            }
            if (is_wide) {
                wide[i] = value;
            }
            else {
                out[i] = (int32_t)value;
            }
        }
    }
    else {
        static const int32_t fixed[5][4] = {{0}, {1}, {2, -1}, {3, -3, 1}, {4, -6, 4, -1}};
        int32_t factors[MOST_ORDER];
        uint32_t order, shift = 0, precision = 4;
        if (type >= 32) {
            order = (type & 31) + 1;
        }
        else if (type >= 8 && type <= 12) {
            order = type - 8;
            memcpy(factors, fixed[order], sizeof fixed[order]);
        }
        else {
            return false;
        }
        if (order > frames) {
            return false;
        }
        for (uint32_t i = 0; i < order; i++) {
            const int64_t value = take_signed(b, bits);
            if (is_wide) {
                wide[i] = value;
            }
            else {
                out[i] = (int32_t)value;
            }
        }
        if (type >= 32) {
            precision = (uint32_t)take(b, 4) + 1;
            const int64_t signed_shift = take_signed(b, 5);
            if (precision == 16 || signed_shift < 0) {
                return false;
            }
            shift = (uint32_t)signed_shift;
            for (uint32_t i = 0; i < order; i++) {
                factors[i] = (int32_t)take_signed(b, precision);
            }
        }
        if (!read_residual(b, frames, order, out)) {
            return false;
        }
        // A sum of `order` products needs this many bits, with its sign.
        const uint32_t needed =
            bits + precision + (order > 1 ? 32 - (uint32_t)__builtin_clz(order - 1) : 0);
        const bool good = is_wide ? restore_wide(out, wide, frames, order, factors, shift, bits)
                          : needed <= 32
                              ? restore_short(out, out, frames, order, factors, shift, bits)
                              : restore_long(out, out, frames, order, factors, shift, bits);
        if (!good) {
            return false;
        }
    }
    if (wasted > 0) {
        for (uint32_t i = 0; i < frames; i++) {
            if (is_wide) {
                wide[i] = (int64_t)((uint64_t)wide[i] << wasted);
            }
            else {
                out[i] = (int32_t)((uint32_t)out[i] << wasted);
            }
        }
    }
    return !b->over;
}

// The number of a block: up to 36 bits, in the way of UTF-8.
static bool read_number(const uint8_t *bytes, size_t count, size_t *at, uint64_t *number)
{
    if (*at >= count) {
        return false;
    }
    const uint32_t first = bytes[(*at)++];
    if (first < 0x80) {
        *number = first;
        return true;
    }
    const uint32_t length = first == 0xff ? 8 : (uint32_t)__builtin_clz(~(first << 24));
    if (length < 2 || length > 7 || count - *at < length - 1) {
        return false;
    }
    uint64_t value = length == 7 ? 0 : first & (0x7fu >> length);
    for (uint32_t i = 1; i < length; i++) {
        const uint32_t next = bytes[(*at)++];
        if (next >> 6 != 2) {
            return false;
        }
        value = value << 6 | (next & 0x3f);
    }
    *number = value;
    return true;
}

enum audio_flac_result flac_read_head(const struct audio_flac_info *info, const uint8_t *bytes,
                                      size_t count, struct flac_head *head)
{
    if (count < 2) {
        return AUDIO_FLAC_SHORT;
    }
    if (bytes[0] != 0xff || (bytes[1] & 0xfe) != 0xf8) {
        return AUDIO_FLAC_DAMAGED;
    }
    if (count < 6) {
        return AUDIO_FLAC_SHORT;
    }
    // What a header can be at most; a shorter rest is the end of the file.
    const enum audio_flac_result wrong = count < 16 ? AUDIO_FLAC_SHORT : AUDIO_FLAC_DAMAGED;
    const uint32_t size = bytes[2] >> 4, rate = bytes[2] & 15;
    const uint32_t channels = bytes[3] >> 4, bits = bytes[3] >> 1 & 7;
    static const uint8_t widths[8] = {0, 8, 12, 255, 16, 20, 24, 32};
    static const uint32_t rates[12] = {0,     88200, 176400, 192000, 8000,  16000,
                                       22050, 24000, 32000,  44100,  48000, 96000};
    if (size == 0 || rate == 15 || channels > 10 || (bytes[3] & 1) != 0 ||
        (channels < 8 ? channels + 1 : 2) != info->channels ||
        (bits != 0 && widths[bits] != info->bits)) {
        return AUDIO_FLAC_DAMAGED;
    }
    size_t at = 4;
    if (!read_number(bytes, count, &at, &head->number)) {
        return wrong;
    }
    const size_t more = (size == 6) + (size == 7) * 2u + (rate == 12) + (rate > 12) * 2u + 1;
    if (count - at < more) {
        return AUDIO_FLAC_SHORT;
    }
    if (size >= 8) {
        head->frames = 256u << (size - 8);
    }
    else if (size >= 6) {
        head->frames = bytes[at++];
        if (size == 7) {
            head->frames = head->frames << 8 | bytes[at++];
        }
        head->frames++;
    }
    else {
        head->frames = size == 1 ? 192 : 576u << (size - 2);
    }
    uint32_t hertz = rate < 12 ? rates[rate] : 0;
    if (rate >= 12) {
        hertz = bytes[at++];
        if (rate > 12) {
            hertz = hertz << 8 | bytes[at++];
        }
        hertz *= rate == 12 ? 1000 : rate == 14 ? 10 : 1;
    }
    if (WRONG(check8(bytes, at), bytes[at]) || head->frames > info->most_block ||
        (rate != 0 && hertz != info->rate)) {
        return AUDIO_FLAC_DAMAGED;
    }
    head->counts_frames = bytes[1] & 1;
    head->channels = channels;
    head->bytes = at + 1;
    return AUDIO_FLAC_OK;
}

size_t audio_flac_work(const struct audio_flac_info *info)
{
    // Each channel, and one of 33 bits when there are 32 and two channels.
    return (size_t)info->most_block *
           (info->channels + (info->bits == 32 && info->channels == 2) * 2u);
}

enum audio_flac_result audio_flac_decode(const struct audio_flac_info *info, const uint8_t *bytes,
                                         size_t count, int32_t *work, int32_t *samples,
                                         struct audio_flac_block *block)
{
    struct flac_head head;
    const enum audio_flac_result result = flac_read_head(info, bytes, count, &head);
    if (result != AUDIO_FLAC_OK) {
        return result;
    }
    const uint32_t frames = head.frames, channels = info->channels;
    struct bits b = {.next = bytes + head.bytes, .end = bytes + count};
    // The channel that is the difference of two has one bit more.
    const uint32_t side = head.channels == 9 ? 0 : head.channels >= 8 ? 1 : channels;
    int64_t *wide = (int64_t *)(void *)(work);
    int32_t *each[AUDIO_FLAC_CHANNELS];
    const size_t before = info->bits == 32 && channels == 2 ? (size_t)info->most_block * 2 : 0;
    for (uint32_t c = 0; c < channels; c++) {
        each[c] = work + before + (size_t)c * info->most_block;
        if (!read_subframe(&b, frames, info->bits + (c == side), each[c], wide)) {
            return b.over ? AUDIO_FLAC_SHORT : AUDIO_FLAC_DAMAGED;
        }
    }
    // The rest of the last byte is zeros, and then there is a checksum of everything.
    const uint32_t pad = b.have % 8;
    if (take(&b, pad) != 0) {
        return AUDIO_FLAC_DAMAGED;
    }
    const size_t size = (size_t)(b.next - bytes) - b.have / 8;
    if (count - size < 2) {
        return AUDIO_FLAC_SHORT;
    }
    if (WRONG(check16(bytes, size), ((uint32_t)bytes[size] << 8 | bytes[size + 1]))) {
        return AUDIO_FLAC_DAMAGED;
    }

    const int32_t *a = each[0], *d = channels > 1 ? each[1] : NULL;
    const bool is_wide = info->bits == 32 && side < channels;
    switch (head.channels) {
    case 8: // left, and what right is less
        for (uint32_t i = 0; i < frames; i++) {
            samples[2 * i] = a[i];
            samples[2 * i + 1] = (int32_t)(a[i] - (is_wide ? wide[i] : d[i]));
        }
        break;
    case 9: // what left is more, and right
        for (uint32_t i = 0; i < frames; i++) {
            samples[2 * i] = (int32_t)((is_wide ? wide[i] : a[i]) + d[i]);
            samples[2 * i + 1] = d[i];
        }
        break;
    case 10: // the half of their sum, and the difference, which has the bit that the half lost
        for (uint32_t i = 0; i < frames; i++) {
            const int64_t difference = is_wide ? wide[i] : d[i];
            const int64_t sum = (int64_t)((uint64_t)(int64_t)a[i] << 1) | (difference & 1);
            samples[2 * i] = (int32_t)((sum + difference) >> 1);
            samples[2 * i + 1] = (int32_t)((sum - difference) >> 1);
        }
        break;
    default:
        for (uint32_t c = 0; c < channels; c++) {
            for (uint32_t i = 0; i < frames; i++) {
                samples[i * channels + c] = each[c][i];
            }
        }
        break;
    }
    *block = (struct audio_flac_block){head.counts_frames, head.number, frames, size + 2};
    return AUDIO_FLAC_OK;
}
