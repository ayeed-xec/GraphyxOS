// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The GRAPHYX Authors

// Writes AAC packets whose every choice is drawn by lot, with all that ISO 14496-3 allows in this
// kind of AAC, and works out in the plainest way which spectrum they have.

#ifndef AAC_ENCODER_H
#define AAC_ENCODER_H

#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "audio_aac.h"
#include "tables.h"

#define CIRCLE 6.28318530717958647692

static uint64_t lot_state = 88172645463325252;
static bool with_noise;
static inline uint32_t lot(uint32_t below)
{
    lot_state ^= lot_state << 13;
    lot_state ^= lot_state >> 7;
    lot_state ^= lot_state << 17;
    return (uint32_t)((lot_state >> 16) % below);
}

struct pen {
    uint8_t bytes[16384];
    size_t at; // in bits
};

static inline void put(struct pen *pen, uint32_t value, uint32_t count)
{
    while (count-- > 0) {
        if (pen->at / 8 >= sizeof pen->bytes) {
            abort();
        }
        if (pen->at % 8 == 0) {
            pen->bytes[pen->at / 8] = 0;
        }
        pen->bytes[pen->at / 8] |= (uint8_t)((value >> count & 1) << (7 - pen->at % 8));
        pen->at++;
    }
}

struct plan { // how one channel is divided
    uint32_t sequence, curve, bands, groups, windows;
    uint32_t in_group[8];
    const uint16_t *ends;
    uint32_t all_bands, shaped;
};

struct sound { // one channel
    struct plan plan;
    uint32_t books[8][64];
    double scales[8][64];
    double lines[1024];
    struct lot_filter {
        uint32_t length, order;
        bool down;
        double turns[12];
    } filters[8][3];
    uint32_t filter_count[8];
};

static inline uint32_t next_sequence(uint32_t last)
{
    return last == 0 || last == 3 ? lot(3) / 2 : 2 + lot(2);
}

static void draw_plan(struct plan *p, const struct rate *rate, uint32_t last)
{
    memset(p, 0, sizeof *p);
    p->sequence = next_sequence(last);
    p->curve = lot(2);
    const bool is_short = p->sequence == 2;
    p->ends = is_short ? rate->short_ends : rate->long_ends;
    p->all_bands = is_short ? rate->short_bands : rate->long_bands;
    p->shaped = is_short ? rate->short_shaped : rate->long_shaped;
    p->bands = lot(8) == 0 ? 0 : 1 + lot(p->all_bands);
    p->windows = is_short ? 8 : 1;
    p->groups = 1;
    p->in_group[0] = 1;
    for (uint32_t w = 1; w < p->windows; w++) {
        if (lot(2) != 0) {
            p->in_group[p->groups - 1]++;
        }
        else {
            p->in_group[p->groups++] = 1;
        }
    }
}

static void put_plan(struct pen *pen, const struct plan *p)
{
    put(pen, 0, 1);
    put(pen, p->sequence, 2);
    put(pen, p->curve, 1);
    put(pen, p->bands, p->sequence == 2 ? 4 : 6);
    if (p->sequence != 2) {
        put(pen, 0, 1);
        return;
    }
    for (uint32_t g = 0; g < p->groups; g++) {
        for (uint32_t i = 1; i < p->in_group[g]; i++) {
            put(pen, 1, 1);
        }
        if (g + 1 < p->groups) {
            put(pen, 0, 1);
        }
    }
}

static void put_step(struct pen *pen, int32_t step)
{
    put(pen, codes_scale[step + 60], lengths_scale[step + 60]);
}

// The next scale from `last`, at a step that can be written.
static int32_t draw_scale(struct pen *pen, int32_t last, int32_t least, int32_t most)
{
    const int32_t from = last - 60 > least ? last - 60 : least;
    const int32_t to = last + 60 < most ? last + 60 : most;
    const int32_t scale = from + (int32_t)lot((uint32_t)(to - from + 1));
    put_step(pen, scale - last);
    return scale;
}

static void put_values(struct pen *pen, uint32_t book, const int32_t *values)
{
    static const uint8_t *const lengths[12] = {NULL,      lengths_1, lengths_2,  lengths_3,
                                               lengths_4, lengths_5, lengths_6,  lengths_7,
                                               lengths_8, lengths_9, lengths_10, lengths_11};
    static const uint16_t *const codes[12] = {NULL,    codes_1, codes_2,  codes_3,
                                              codes_4, codes_5, codes_6,  codes_7,
                                              codes_8, codes_9, codes_10, codes_11};
    static const uint32_t steps[12] = {0, 3, 3, 3, 3, 9, 9, 8, 8, 13, 13, 17};
    const bool has_signs = book <= 2 || book == 5 || book == 6;
    const uint32_t count = book <= 4 ? 4 : 2;
    uint32_t symbol = 0;
    for (uint32_t i = 0; i < count; i++) {
        int32_t value = values[i];
        if (!has_signs) {
            value = value < 0 ? -value : value;
            value = book == 11 && value > 16 ? 16 : value;
        }
        else {
            value += (int32_t)steps[book] / 2;
        }
        symbol = symbol * steps[book] + (uint32_t)value;
    }
    put(pen, codes[book][symbol], lengths[book][symbol]);
    for (uint32_t i = 0; i < count && !has_signs; i++) {
        if (values[i] != 0) {
            put(pen, values[i] < 0, 1);
        }
    }
    for (uint32_t i = 0; i < count && book == 11; i++) {
        const uint32_t size = (uint32_t)abs(values[i]);
        if (size >= 16) {
            uint32_t bits = 4;
            for (; size >> bits > 1; bits++) {
                put(pen, 1, 1);
            }
            put(pen, 0, 1);
            put(pen, size & ((1u << bits) - 1), bits);
        }
    }
}

static int32_t draw_value(uint32_t book)
{
    static const int32_t most[12] = {0, 1, 1, 2, 2, 4, 4, 7, 7, 12, 12, 16};
    if (book == 11 && lot(40) == 0) {
        const int32_t far = 1 << (4 + lot(9));
        return (lot(2) != 0 ? -1 : 1) * (far + (int32_t)lot((uint32_t)far));
    }
    return (int32_t)lot((uint32_t)most[book] * 2 + 1) - most[book];
}

static double signed_power(int32_t value)
{
    const double size = pow(fabs((double)value), 4.0 / 3);
    return value < 0 ? -size : size;
}

// Writes one channel. `second` may also have bands that are placed between the two.
static void draw_sound(struct pen *pen, struct sound *s, bool plan_known, bool second)
{
    const struct plan *p = &s->plan;
    const bool is_short = p->sequence == 2;
    int32_t scale = 100 + (int32_t)lot(60), place = 0, noise = scale - 90;
    bool noise_known = false;
    memset(s->books, 0, sizeof s->books);
    memset(s->lines, 0, sizeof s->lines);
    put(pen, (uint32_t)scale, 8);
    if (!plan_known) {
        put_plan(pen, p);
    }
    for (uint32_t g = 0; g < p->groups; g++) {
        for (uint32_t band = 0; band < p->bands;) {
            uint32_t book = lot(14), count = 1 + lot(p->bands - band);
            book = book == 12   ? (with_noise ? 13 : 0)
                   : book == 13 ? (second ? 14 + lot(2) : 0)
                                : book;
            put(pen, book, 4);
            const uint32_t width = is_short ? 3 : 5, more = (1u << width) - 1;
            uint32_t left = count;
            for (; left >= more; left -= more) {
                put(pen, more, width);
            }
            put(pen, left, width);
            for (; count > 0; count--) {
                s->books[g][band++] = book;
            }
        }
    }
    for (uint32_t g = 0; g < p->groups; g++) {
        for (uint32_t band = 0; band < p->bands; band++) {
            const uint32_t book = s->books[g][band];
            if (book >= 14) {
                place = draw_scale(pen, place, -30, 30);
                s->scales[g][band] = (book == 14 ? -1 : 1) * pow(0.5, place / 4.0);
            }
            else if (book == 13) {
                if (noise_known) {
                    noise = draw_scale(pen, noise, 0, 60);
                }
                else {
                    const int32_t first = (int32_t)lot(50);
                    put(pen, (uint32_t)(first - noise + 256), 9);
                    noise = first;
                    noise_known = true;
                }
            }
            else if (book != 0) {
                scale = draw_scale(pen, scale, 60, 140);
                s->scales[g][band] = pow(2, (scale - 100) / 4.0);
            }
        }
    }

    // Single lines that are higher than the rest
    uint32_t pulse_count = !is_short && lot(4) == 0 ? 1 + lot(4) : 0;
    int32_t pulses[1024] = {0};
    put(pen, pulse_count != 0, 1);
    if (pulse_count != 0) {
        const uint32_t band = lot(p->all_bands / 2);
        uint32_t at = p->ends[band];
        put(pen, pulse_count - 1, 2);
        put(pen, band, 6);
        for (uint32_t i = 0; i < pulse_count; i++) {
            const uint32_t step = lot(32), height = lot(16);
            put(pen, step, 5);
            put(pen, height, 4);
            at += step;
            pulses[at] += (int32_t)height;
        }
    }

    memset(s->filter_count, 0, sizeof s->filter_count);
    const bool filtered = lot(2) != 0;
    put(pen, filtered, 1);
    for (uint32_t w = 0; w < p->windows && filtered; w++) {
        s->filter_count[w] = lot(is_short ? 2 : 4);
        put(pen, s->filter_count[w], is_short ? 1 : 2);
        const uint32_t fine = lot(2);
        if (s->filter_count[w] != 0) {
            put(pen, fine, 1);
        }
        for (uint32_t f = 0; f < s->filter_count[w]; f++) {
            struct lot_filter *filter = &s->filters[w][f];
            filter->length = lot(is_short ? 16 : 30);
            filter->order = lot(is_short ? 8 : 13);
            put(pen, filter->length, is_short ? 4 : 6);
            put(pen, filter->order, is_short ? 3 : 5);
            if (filter->order == 0) {
                continue;
            }
            const uint32_t less = lot(2), bits = 3 + fine - less;
            filter->down = lot(2) != 0;
            put(pen, filter->down, 1);
            put(pen, less, 1);
            for (uint32_t i = 0; i < filter->order; i++) {
                const int32_t half = 1 << (bits - 1);
                // Small ones, as the filters would otherwise ring without end.
                const int32_t turn = (int32_t)lot(3) - 1 < half ? (int32_t)lot(3) - 1 : 0;
                const double whole = 1 << (2 + fine);
                put(pen, (uint32_t)turn & ((1u << bits) - 1), bits);
                filter->turns[i] = sin(turn * CIRCLE / 4 / (turn >= 0 ? whole - .5 : whole + .5));
            }
        }
    }
    put(pen, 0, 1);

    uint32_t window = 0;
    for (uint32_t g = 0; g < p->groups; g++) {
        for (uint32_t band = 0; band < p->bands; band++) {
            const uint32_t book = s->books[g][band];
            if (book == 0 || book > 11) {
                continue;
            }
            for (uint32_t w = window; w < window + p->in_group[g]; w++) {
                const uint32_t step = book <= 4 ? 4 : 2;
                for (uint32_t i = p->ends[band]; i < p->ends[band + 1]; i += step) {
                    int32_t values[4];
                    for (uint32_t k = 0; k < step; k++) {
                        values[k] = draw_value(book);
                    }
                    put_values(pen, book, values);
                    for (uint32_t k = 0; k < step; k++) {
                        const int32_t pulse = pulses[w * 128 + i + k];
                        values[k] += values[k] > 0 ? pulse : -pulse;
                        s->lines[w * 128 + i + k] = signed_power(values[k]) * s->scales[g][band];
                    }
                }
            }
        }
        window += p->in_group[g];
    }
}

static void filter_lines(struct sound *s)
{
    const struct plan *p = &s->plan;
    const uint32_t most = p->shaped < p->bands ? p->shaped : p->bands;
    for (uint32_t w = 0; w < p->windows; w++) {
        uint32_t top = p->all_bands;
        for (uint32_t f = 0; f < s->filter_count[w]; f++) {
            const struct lot_filter *filter = &s->filters[w][f];
            const uint32_t bottom = top > filter->length ? top - filter->length : 0;
            const uint32_t begin = p->ends[bottom < most ? bottom : most];
            const uint32_t end = p->ends[top < most ? top : most];
            top = bottom;
            double a[13] = {1}, b[13];
            for (uint32_t m = 1; m <= filter->order; m++) {
                memcpy(b, a, sizeof b);
                for (uint32_t i = 1; i < m; i++) {
                    b[i] = a[i] + filter->turns[m - 1] * a[m - i];
                }
                b[m] = filter->turns[m - 1];
                memcpy(a, b, sizeof a);
            }
            for (uint32_t n = 0; n < end - begin; n++) {
                double *x = s->lines + w * 128 + (filter->down ? end - 1 - n : begin + n);
                for (uint32_t i = 1; i <= filter->order && i <= n; i++) {
                    *x -= a[i] * (filter->down ? x[i] : *(x - i));
                }
            }
        }
    }
}

// Two channels with bands that are joined.
static void join_lines(struct sound *s, uint32_t joined[8][64])
{
    const struct plan *p = &s[0].plan;
    uint32_t window = 0;
    for (uint32_t g = 0; g < p->groups; g++) {
        for (uint32_t band = 0; band < p->bands; band++) {
            const uint32_t left = s[0].books[g][band], right = s[1].books[g][band];
            for (uint32_t w = window; w < window + p->in_group[g]; w++) {
                for (uint32_t i = w * 128 + p->ends[band]; i < w * 128 + p->ends[band + 1]; i++) {
                    const double l = s[0].lines[i], r = s[1].lines[i];
                    if (right >= 14) {
                        s[1].lines[i] = l * s[1].scales[g][band] * (joined[g][band] == 1 ? -1 : 1);
                    }
                    else if (joined[g][band] != 0 && left < 13 && right < 13) {
                        s[0].lines[i] = l + r;
                        s[1].lines[i] = l - r;
                    }
                }
            }
        }
        window += p->in_group[g];
    }
}

static void put_extras(struct pen *pen) // what a decoder has to skip
{
    for (uint32_t i = lot(3); i > 0; i--) {
        if (lot(2) != 0) {
            const uint32_t count = lot(40);
            put(pen, 6, 3);
            put(pen, count < 15 ? count : 15, 4);
            if (count >= 15) {
                put(pen, count - 14, 8);
            }
            for (uint32_t k = 0; k < count; k++) {
                put(pen, lot(256), 8);
            }
        }
        else {
            const uint32_t count = lot(8) == 0 ? 255 + lot(20) : lot(20), aligned = lot(2);
            put(pen, 4, 3);
            put(pen, lot(16), 4);
            put(pen, aligned, 1);
            put(pen, count < 255 ? count : 255, 8);
            if (count >= 255) {
                put(pen, count - 255, 8);
            }
            while (aligned != 0 && pen->at % 8 != 0) {
                put(pen, 0, 1);
            }
            for (uint32_t k = 0; k < count; k++) {
                put(pen, lot(256), 8);
            }
        }
    }
}

// A packet for these elements; sounds[] has one for each channel, whose last sequence it keeps.
static size_t draw_packet(struct pen *pen, const struct audio_aac_info *info,
                          const struct rate *rate, struct sound *sounds)
{
    pen->at = 0;
    for (uint32_t e = 0; e < info->element_count; e++) {
        put_extras(pen);
        put(pen, info->elements[e], 3);
        put(pen, lot(16), 4);
        struct sound *s = sounds;
        if (info->elements[e] != 1) {
            draw_plan(&s->plan, rate, s->plan.sequence);
            draw_sound(pen, s, false, false);
            filter_lines(s);
            sounds++;
            continue;
        }
        uint32_t joined[8][64] = {0};
        // Both can have one plan when it follows from what each of them had.
        const bool both =
            (s[0].plan.sequence % 3 == 0) == (s[1].plan.sequence % 3 == 0) && lot(4) != 0;
        put(pen, both, 1);
        draw_plan(&s[0].plan, rate, s[0].plan.sequence);
        if (both) {
            s[1].plan = s[0].plan;
            const uint32_t how = lot(3);
            put_plan(pen, &s[0].plan);
            put(pen, how, 2);
            for (uint32_t g = 0; g < s->plan.groups; g++) {
                for (uint32_t band = 0; band < s->plan.bands; band++) {
                    joined[g][band] = how == 2 ? 2 : how == 1 ? lot(2) : 0;
                    if (how == 1) {
                        put(pen, joined[g][band], 1);
                    }
                }
            }
        }
        else {
            draw_plan(&s[1].plan, rate, s[1].plan.sequence);
        }
        draw_sound(pen, &s[0], both, false);
        draw_sound(pen, &s[1], both, both);
        if (both) {
            join_lines(s, joined);
        }
        filter_lines(&s[0]);
        filter_lines(&s[1]);
        sounds += 2;
    }
    put_extras(pen);
    put(pen, 7, 3);
    while (pen->at % 8 != 0) {
        put(pen, 0, 1);
    }
    return pen->at / 8;
}

#endif
