// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The GRAPHYX Authors

// Cookies and packets (ISO 14496-3, 1.6 and 4.4), and what joins two channels.

#include <math.h>

#include "parts.h"
#include "tables.h"

enum {
    ONE, // kinds of elements
    TWO,
    COUPLING,
    LOW,
    DATA,
    PROGRAM,
    FILL,
    END,
};

static uint32_t take(struct bits *b, uint32_t count)
{
    return (uint32_t)bits_take(b, count);
}

static void skip(struct bits *b, uint32_t count) // bits
{
    for (; count > 32 && !b->over; count -= 32) {
        bits_take(b, 32);
    }
    bits_take(b, count > 32 ? 32 : count);
}

// Bits up to the next whole byte. What the cache holds ends at one.
static void align(struct bits *b)
{
    bits_drop(b, b->have % 8);
}

static uint32_t read_object(struct bits *b)
{
    const uint32_t object = take(b, 5);
    return object == 31 ? 32 + take(b, 6) : object;
}

static uint32_t read_rate(struct bits *b)
{
    const uint32_t index = take(b, 4);
    return index == 15 ? take(b, 24) : index < 13 ? rates[index].hertz : 0;
}

static bool add_element(struct audio_aac_info *info, uint32_t kind)
{
    const uint32_t channels = kind == TWO ? 2 : 1;
    if (info->channels + channels > AUDIO_AAC_CHANNELS) {
        return false;
    }
    info->elements[info->element_count++] = (uint8_t)kind;
    info->channels += channels;
    return true;
}

// The channels one by one.
static bool read_program(struct bits *b, struct audio_aac_info *info)
{
    take(b, 4 + 2 + 4);
    const uint32_t sides = take(b, 4) + take(b, 4) * 0x100 + take(b, 4) * 0x10000;
    const uint32_t main = (sides & 15) + (sides >> 8 & 15) + (sides >> 16 & 15);
    const uint32_t low = take(b, 2), data = take(b, 3), coupled = take(b, 4);
    take(b, take(b, 1) != 0 ? 4 : 0);
    take(b, take(b, 1) != 0 ? 4 : 0);
    take(b, take(b, 1) != 0 ? 3 : 0);
    info->channels = info->element_count = 0;
    bool good = true;
    for (uint32_t i = 0; i < main; i++) {
        good = add_element(info, take(b, 1) != 0 ? TWO : ONE) && good;
        take(b, 4);
    }
    for (uint32_t i = 0; i < low; i++) {
        good = add_element(info, LOW) && good;
        take(b, 4);
    }
    skip(b, 4 * data + 5 * coupled);
    align(b);
    skip(b, 8 * take(b, 8)); // a remark
    return good && info->channels > 0 && !b->over;
}

static const struct rate *find_rate(uint32_t hertz)
{
    // Another rate is divided as the nearest of these.
    static const uint32_t least[12] = {92017, 75132, 55426, 46009, 37566, 27713,
                                       23004, 18783, 13856, 11502, 9391,  0};
    uint32_t i = 0;
    while (hertz < least[i]) {
        i++;
    }
    return &rates[i];
}

bool audio_aac_complete(struct audio_aac_info *info)
{
    static const uint8_t configs[8][5] = {{0},
                                          {ONE},
                                          {TWO},
                                          {ONE, TWO},
                                          {ONE, TWO, ONE},
                                          {ONE, TWO, TWO},
                                          {ONE, TWO, TWO, LOW},
                                          {ONE, TWO, TWO, TWO, LOW}};
    static const uint8_t counts[8] = {0, 1, 1, 2, 3, 3, 4, 5};
    if (info->object != AUDIO_AAC_LOW || info->rate == 0 || info->rate > 192000 ||
        info->config > 7) {
        return false;
    }
    if (info->config != 0) {
        info->channels = info->element_count = 0;
        for (uint32_t i = 0; i < counts[info->config]; i++) {
            add_element(info, configs[info->config][i]);
        }
    }
    info->whole_rate = info->whole_rate == 0 ? info->rate : info->whole_rate;
    return info->channels > 0;
}

static bool read_config(const uint8_t *bytes, size_t count, struct audio_aac_info *info)
{
    enum { SBR = 5, PS = 29, SBR_MARK = 0x2b7 };
    struct bits b = bits_of(bytes, count);
    *info = (struct audio_aac_info){0};
    info->object = read_object(&b);
    info->rate = read_rate(&b);
    info->config = take(&b, 4);
    if (info->object == SBR || info->object == PS) {
        info->whole_rate = read_rate(&b);
        info->object = read_object(&b);
    }
    if (info->object != AUDIO_AAC_LOW || take(&b, 1) != 0) { // packets of 960 frames
        return false;
    }
    take(&b, take(&b, 1) != 0 ? 14 : 0); // the delay behind a coder that this one is added to
    take(&b, 1);
    if (info->config == 0 && !read_program(&b, info)) {
        return false;
    }
    if (b.over || !audio_aac_complete(info)) {
        return false;
    }
    if (info->whole_rate == info->rate && take(&b, 11) == SBR_MARK && read_object(&b) == SBR &&
        take(&b, 1) != 0) {
        const uint32_t whole = read_rate(&b);
        info->whole_rate = b.over || whole == 0 ? info->rate : whole;
    }
    return true;
}

bool audio_aac_read_info(const uint8_t *cookie, size_t count, struct audio_aac_info *info)
{
    // ISO 14496-1: descriptors in one another, each with a tag and a size.
    enum { STREAM = 3, DECODER = 4, OURS = 5 };
    if (count > 0 &&
        cookie[0] != STREAM) { // no config begins like this one, as it has no such kind
        return read_config(cookie, count, info);
    }
    for (size_t at = 0; at < count;) {
        const uint8_t tag = cookie[at++];
        size_t size = 0;
        for (int i = 0; i < 4 && at < count; i++) {
            const uint8_t byte = cookie[at++];
            size = size << 7 | (byte & 127);
            if (byte >> 7 == 0) {
                break;
            }
        }
        if (tag == OURS) {
            return read_config(cookie + at, size < count - at ? size : count - at, info);
        }
        if (tag == DECODER) {
            at += 13;
        }
        else if (tag == STREAM && count - at >= 3) {
            const uint8_t flags = cookie[at + 2];
            at += 3 + ((flags & 0x80) != 0 ? 2u : 0);
            at += (flags & 0x40) != 0 && at < count ? 1u + cookie[at] : 0;
            at += (flags & 0x20) != 0 ? 2 : 0;
        }
        else {
            at += size;
        }
    }
    return false;
}

size_t audio_aac_size(const struct audio_aac_info *info)
{
    return sizeof(struct audio_aac) + info->channels * sizeof(struct channel);
}

struct audio_aac *audio_aac_init(void *memory, const struct audio_aac_info *info)
{
    struct audio_aac *aac = memory;
    memset(aac, 0, audio_aac_size(info));
    aac->info = *info;
    aac->rate = find_rate(info->rate);
    aac->random = 1;
    aac_make_books(aac);
    aac_make_windows(aac);
    return aac;
}

void audio_aac_reset(struct audio_aac *aac)
{
    memset(aac->channels, 0, aac->info.channels * sizeof *aac->channels);
}

// Two channels stored as their middle and their difference, or as one of them and where it stands.
// `joined` is 1 for a band that is joined by a bit of its own, which also turns a placed channel
// around, and 2 when all are joined at once, which does not.
static void join(const struct part *parts, const uint8_t *joined, float *left, float *right)
{
    const struct shape *shape = &parts[0].shape;
    uint32_t window = 0;
    for (uint32_t g = 0; g < shape->groups; g++) {
        for (uint32_t band = 0; band < shape->bands; band++) {
            const uint32_t at = cell(g, band), book = parts[1].books[at];
            const bool placed = book == IN_PHASE || book == OPPOSED;
            const float scale = joined[at] == 1 ? -parts[1].scales[at] : parts[1].scales[at];
            if (!placed && (joined[at] == 0 || book == NOISE || parts[0].books[at] >= NOISE)) {
                continue;
            }
            for (uint32_t w = window; w < window + shape->windows[g]; w++) {
                float *restrict l = left + (size_t)w * SHORT_LINES;
                float *restrict r = right + (size_t)w * SHORT_LINES;
                for (uint32_t i = shape->ends[band]; i < shape->ends[band + 1]; i++) {
                    const float middle = l[i], side = r[i];
                    l[i] = placed ? middle : middle + side;
                    r[i] = placed ? middle * scale : middle - side;
                }
            }
        }
        window += shape->windows[g];
    }
}

// Noise in both channels that is joined is the same noise, each with its own loudness.
static void share_noise(const struct part *parts, const uint8_t *joined, const float *left,
                        float *right)
{
    const struct shape *shape = &parts[0].shape;
    uint32_t window = 0;
    for (uint32_t g = 0; g < shape->groups; g++) {
        for (uint32_t band = 0; band < shape->bands; band++) {
            const uint32_t at = cell(g, band);
            if (joined[at] == 0 || parts[0].books[at] != NOISE || parts[1].books[at] != NOISE) {
                continue;
            }
            const float scale = parts[1].scales[at] / parts[0].scales[at];
            for (uint32_t w = window; w < window + shape->windows[g]; w++) {
                const size_t place = (size_t)w * SHORT_LINES;
                for (uint32_t i = shape->ends[band]; i < shape->ends[band + 1]; i++) {
                    right[place + i] = left[place + i] * scale;
                }
            }
        }
        window += shape->windows[g];
    }
}

static bool read_two(struct audio_aac *aac, struct bits *b, float *left, float *right)
{
    struct part *parts = aac->parts;
    uint8_t joined[CELLS] = {0};
    const bool together = take(b, 1) != 0;
    if (together) {
        if (!aac_read_shape(aac, b, &parts[0].shape)) {
            return false;
        }
        parts[1].shape = parts[0].shape;
        const uint32_t how = take(b, 2);
        for (uint32_t g = 0; g < parts[0].shape.groups; g++) {
            for (uint32_t band = 0; band < parts[0].shape.bands && how != 0; band++) {
                joined[cell(g, band)] = how == 2 ? 2 : (uint8_t)take(b, 1);
            }
        }
        if (how == 3) {
            return false;
        }
    }
    if (!aac_read_part(aac, b, &parts[0], together) ||
        !aac_read_part(aac, b, &parts[1], together)) {
        return false;
    }
    aac_scale(aac, &parts[0], left);
    aac_scale(aac, &parts[1], right);
    if (together) {
        share_noise(parts, joined, left, right);
        join(parts, joined, left, right);
    }
    aac_shape_noise(aac, &parts[0], left);
    aac_shape_noise(aac, &parts[1], right);
    return true;
}

// A channel that is added to others. Nothing makes these any more: it is read to find what comes
// behind it, and not used.
static bool read_coupling(struct audio_aac *aac, struct bits *b)
{
    const bool apart = take(b, 1) != 0;
    uint32_t lists = 1;
    for (uint32_t left = take(b, 3) + 1; left > 0; left--) {
        const bool two = take(b, 1) != 0;
        take(b, 4);
        lists += two && take(b, 2) == 3 ? 2 : 1;
    }
    take(b, 1 + 1 + 2);
    if (!aac_read_part(aac, b, &aac->parts[0], false)) {
        return false;
    }
    const struct shape *shape = &aac->parts[0].shape;
    for (uint32_t i = 2; i < lists; i++) {
        if (apart || take(b, 1) != 0) {
            aac_read_step(aac, b);
            continue;
        }
        for (uint32_t g = 0; g < shape->groups; g++) {
            for (uint32_t band = 0; band < shape->bands; band++) {
                if (aac->parts[0].books[cell(g, band)] != SILENT) {
                    aac_read_step(aac, b);
                }
            }
        }
    }
    return !b->over;
}

static void keep_shape(struct channel *channel, const struct shape *shape)
{
    channel->sequence = shape->sequence;
    channel->next_curve = shape->curve;
}

// The elements of a packet. Those of channels come in the order that the cookie gives; others are
// read into memory that nobody looks at.
static bool read_elements(struct audio_aac *aac, struct bits *b)
{
    const struct audio_aac_info *info = &aac->info;
    uint32_t found = 0, channel = 0;
    while (!b->over) {
        const uint32_t kind = take(b, 3);
        if (kind == END) {
            return found == info->element_count && !b->over;
        }
        if (kind == FILL) {
            uint32_t count = take(b, 4);
            count += count == 15 ? take(b, 8) - 1 : 0;
            skip(b, 8 * count);
            continue;
        }
        take(b, kind == PROGRAM ? 0 : 4);
        if (kind == DATA) {
            const bool aligned = take(b, 1) != 0;
            uint32_t count = take(b, 8);
            count += count == 255 ? take(b, 8) : 0;
            if (aligned) {
                align(b);
            }
            skip(b, 8 * count);
        }
        else if (kind == PROGRAM) {
            struct audio_aac_info other = *info;
            read_program(b, &other);
        }
        else if (kind == COUPLING) {
            if (!read_coupling(aac, b)) {
                return false;
            }
        }
        else {
            const bool ours = found < info->element_count && info->elements[found] == kind;
            struct channel *c = &aac->channels[channel];
            float *left = ours ? c[0].spectrum : aac->spare[0];
            if (kind == TWO) {
                if (!read_two(aac, b, left, ours ? c[1].spectrum : aac->spare[1])) {
                    return false;
                }
            }
            else if (aac_read_part(aac, b, &aac->parts[0], false)) {
                aac_scale(aac, &aac->parts[0], left);
                aac_shape_noise(aac, &aac->parts[0], left);
            }
            else {
                return false;
            }
            for (uint32_t i = 0; ours && i < (kind == TWO ? 2 : 1); i++) {
                keep_shape(&c[i], &aac->parts[i].shape);
            }
            found += ours;
            channel += ours ? (kind == TWO ? 2 : 1) : 0;
        }
    }
    return false;
}

// Every value can be far too loud and still be written as the format says. A filter then makes more
// of it than a float holds. What is turned into sound stays far enough below that: sums of a
// whole packet are finite too.
static bool in_range(const float *spectrum)
{
    bool good = true;
    for (uint32_t i = 0; i < LINES; i++) {
        good &= fabsf(spectrum[i]) <= 0x1p100f; // not true for a NaN
    }
    return good;
}

size_t audio_aac_decode(struct audio_aac *aac, const uint8_t *bytes, size_t count, float *samples,
                        bool *whole)
{
    const uint32_t channels = aac->info.channels;
    struct bits b = bits_of(bytes, count);
    *whole = read_elements(aac, &b);
    for (uint32_t i = 0; i < channels && *whole; i++) {
        *whole = in_range(aac->channels[i].spectrum);
    }
    for (uint32_t i = 0; i < channels; i++) {
        struct channel *channel = &aac->channels[i];
        if (!*whole) {
            memset(channel->spectrum, 0, sizeof channel->spectrum);
            channel->sequence = ONLY_LONG;
        }
        aac_to_sound(aac, channel, samples + i, channels);
    }
    return *whole ? (size_t)(b.next - bytes) - b.have / 8 : count;
}
