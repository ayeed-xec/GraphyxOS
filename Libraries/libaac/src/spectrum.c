// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The GRAPHYX Authors

// The spectrum of one channel (ISO 14496-3, 4.6.1 to 4.6.9): how it is divided, its scales, its
// lines, and how its noise is shaped in time.

#include <math.h>
#include <stdlib.h>

#include "parts.h"
#include "tables.h"

#define PI 3.14159265358979323846

static const struct book {
    const uint8_t *lengths;
    const uint16_t *codes;
    uint16_t count;
    uint8_t together; // lines of a code
    uint8_t steps;    // values that each of them can have
    bool has_signs;   // the values have theirs already
} books[BOOKS] = {
    {lengths_scale, NULL, 121, 1, 121, false}, // whose codes do not fit
    {lengths_1, codes_1, 81, 4, 3, true},      {lengths_2, codes_2, 81, 4, 3, true},
    {lengths_3, codes_3, 81, 4, 3, false},     {lengths_4, codes_4, 81, 4, 3, false},
    {lengths_5, codes_5, 81, 2, 9, true},      {lengths_6, codes_6, 81, 2, 9, true},
    {lengths_7, codes_7, 64, 2, 8, false},     {lengths_8, codes_8, 64, 2, 8, false},
    {lengths_9, codes_9, 169, 2, 13, false},   {lengths_10, codes_10, 169, 2, 13, false},
    {lengths_11, codes_11, 289, 2, 17, false},
};

// A cell: the length of the code in the lowest five bits, and above them either four values of six
// bits each, or for codes that are longer than the first look, where to look next.
enum { LENGTH_BITS = 5, VALUE_BITS = 6, FAR = 31 };

static uint32_t pack(const struct book *book, uint32_t symbol)
{
    if (book->together == 1) {
        return symbol;
    }
    uint32_t packed = 0;
    for (uint32_t i = 0; i < book->together; i++) {
        uint32_t value = symbol % book->steps;
        value -= book->has_signs ? book->steps / 2u : 0;
        packed |= (value & 63) << (VALUE_BITS * i); // the last one is the lowest
        symbol /= book->steps;
    }
    return packed;
}

// Every code fills all cells that begin with it. Codes that are longer than the first look share
// a second table with those that begin alike.
void aac_make_books(struct audio_aac *aac)
{
    uint32_t used = 0;
    for (uint32_t k = 0; k < BOOKS; k++) {
        const struct book *book = &books[k];
        uint32_t *first = aac->cells + used;
        uint8_t longest[1 << BOOK_BITS] = {0};
        aac->book_at[k] = (uint16_t)used;
        used += 1 << BOOK_BITS;
        for (uint32_t pass = 0; pass < 2; pass++) {
            for (uint32_t i = 0; i < book->count; i++) {
                const uint32_t length = book->lengths[i];
                const uint32_t code = book->codes == NULL ? codes_scale[i] : book->codes[i];
                const uint32_t cell_of = pack(book, i) << LENGTH_BITS | length;
                if (length <= BOOK_BITS) {
                    const uint32_t free = BOOK_BITS - length;
                    for (uint32_t j = 0; j < 1u << free; j++) {
                        first[(code << free) + j] = cell_of;
                    }
                    continue;
                }
                const uint32_t more = length - BOOK_BITS, begin = code >> more;
                if (pass == 0) {
                    longest[begin] = more > longest[begin] ? (uint8_t)more : longest[begin];
                    continue;
                }
                if ((first[begin] & 31) != FAR) {
                    first[begin] =
                        used << (LENGTH_BITS + 4) | (uint32_t)longest[begin] << LENGTH_BITS | FAR;
                    used += 1u << longest[begin];
                }
                uint32_t *second = aac->cells + (first[begin] >> (LENGTH_BITS + 4));
                const uint32_t free = longest[begin] - more;
                for (uint32_t j = 0; j < 1u << free; j++) {
                    second[((code & ((1u << more) - 1)) << free) + j] = cell_of;
                }
            }
        }
    }
    for (uint32_t i = 0; i < sizeof aac->powers / sizeof *aac->powers; i++) {
        aac->powers[i] = (float)(i * cbrt(i));
    }
}

// Needs 19 bits in the cache. Returns what is above the length.
static inline uint32_t read_code(const uint32_t *cells, const uint32_t *first, struct bits *b)
{
    uint32_t found = first[b->cache >> (64 - BOOK_BITS)];
    if ((found & 31) == FAR) {
        const uint32_t more = found >> LENGTH_BITS & 15;
        found = cells[(found >> (LENGTH_BITS + 4)) + (b->cache << BOOK_BITS >> (64 - more))];
    }
    bits_drop(b, found & 31);
    return found >> LENGTH_BITS;
}

int32_t aac_read_step(const struct audio_aac *aac, struct bits *b)
{
    if (b->have < 19) {
        bits_fill(b);
    }
    return (int32_t)read_code(aac->cells, aac->cells + aac->book_at[0], b) - 60;
}

static uint32_t take(struct bits *b, uint32_t count)
{
    return (uint32_t)bits_take(b, count);
}

bool aac_read_shape(const struct audio_aac *aac, struct bits *b, struct shape *shape)
{
    take(b, 1);
    shape->sequence = take(b, 2);
    shape->curve = take(b, 1);
    shape->groups = 1;
    if (shape->sequence == EIGHT_SHORT) {
        shape->window_count = WINDOWS;
        shape->bands = take(b, 4);
        shape->ends = aac->rate->short_ends;
        shape->all_bands = aac->rate->short_bands;
        shape->windows[0] = 1;
        for (uint32_t w = 1; w < WINDOWS; w++) {
            if (take(b, 1) != 0) {
                shape->windows[shape->groups - 1]++;
            }
            else {
                shape->windows[shape->groups++] = 1;
            }
        }
    }
    else {
        shape->window_count = shape->windows[0] = 1;
        shape->bands = take(b, 6);
        shape->ends = aac->rate->long_ends;
        shape->all_bands = aac->rate->long_bands;
        if (take(b, 1) != 0) { // prediction, which this kind of AAC does not have
            return false;
        }
    }
    return shape->bands <= shape->all_bands;
}

static bool read_sections(struct bits *b, struct part *part)
{
    const struct shape *shape = &part->shape;
    const uint32_t width = shape->sequence == EIGHT_SHORT ? 3 : 5, more = (1u << width) - 1;
    for (uint32_t g = 0; g < shape->groups; g++) {
        for (uint32_t band = 0; band < shape->bands;) {
            const uint32_t book = take(b, 4);
            uint32_t count = 0, some;
            do {
                some = take(b, width);
                count += some;
            } while (some == more && count <= BANDS);
            if (book == UNUSED || count > shape->bands - band || b->over) {
                return false;
            }
            memset(part->books + cell(g, band), (int)book, count);
            band += count;
        }
    }
    return true;
}

// 2 to the power of a quarter of `quarters`
static float quarters(int32_t count)
{
    static const float roots[4] = {1, 1.189207115f, 1.414213562f, 1.681792831f};
    return ldexpf(roots[count & 3], count >> 2);
}

static bool read_scales(struct audio_aac *aac, struct bits *b, struct part *part, uint32_t gain)
{
    const struct shape *shape = &part->shape;
    int32_t scale = (int32_t)gain, place = 0, noise = (int32_t)gain - 90;
    bool noise_known = false;
    for (uint32_t g = 0; g < shape->groups; g++) {
        for (uint32_t band = 0; band < shape->bands; band++) {
            const uint32_t at = cell(g, band), book = part->books[at];
            if (book == SILENT) {
                part->scales[at] = 0;
            }
            else if (book == IN_PHASE || book == OPPOSED) {
                place += aac_read_step(aac, b);
                if (place < -400 || place > 400) {
                    return false;
                }
                part->scales[at] = book == IN_PHASE ? quarters(-place) : -quarters(-place);
            }
            else if (book == NOISE) {
                noise += noise_known ? aac_read_step(aac, b) : (int32_t)take(b, 9) - 256;
                noise_known = true;
                if (noise < -400 || noise > 400) {
                    return false;
                }
                part->scales[at] = quarters(noise);
            }
            else {
                scale += aac_read_step(aac, b);
                if (scale < 0 || scale > 255) {
                    return false;
                }
                part->scales[at] = quarters(scale - 100);
            }
        }
    }
    return !b->over;
}

struct pulses {
    uint32_t count, band;
    uint32_t steps[4], heights[4];
};

static void read_pulses(struct bits *b, struct pulses *pulses)
{
    pulses->count = take(b, 2) + 1;
    pulses->band = take(b, 6);
    for (uint32_t i = 0; i < pulses->count; i++) {
        pulses->steps[i] = take(b, 5);
        pulses->heights[i] = take(b, 4);
    }
}

static bool add_pulses(struct part *part, const struct pulses *pulses)
{
    if (pulses->count == 0) {
        return true;
    }
    if (pulses->band >= part->shape.all_bands) {
        return false;
    }
    uint32_t at = part->shape.ends[pulses->band];
    for (uint32_t i = 0; i < pulses->count; i++) {
        at += pulses->steps[i];
        if (at >= LINES) {
            return false;
        }
        const int32_t height = (int32_t)pulses->heights[i];
        part->values[at] += part->values[at] > 0 ? height : -height;
    }
    return true;
}

static bool read_filters(struct bits *b, struct part *part)
{
    const bool is_short = part->shape.sequence == EIGHT_SHORT;
    for (uint32_t w = 0; w < part->shape.window_count; w++) {
        part->filter_count[w] = take(b, is_short ? 1 : 2);
        const uint32_t bits = part->filter_count[w] > 0 ? 3 + take(b, 1) : 0;
        for (uint32_t f = 0; f < part->filter_count[w]; f++) {
            struct filter *filter = &part->filters[w][f];
            filter->length = take(b, is_short ? 4 : 6);
            filter->order = take(b, is_short ? 3 : 5);
            if (filter->order > sizeof filter->turns / sizeof *filter->turns) {
                return false;
            }
            if (filter->order == 0) {
                continue;
            }
            filter->down = take(b, 1) != 0;
            const uint32_t width = bits - take(b, 1);
            const float half = (float)(1u << (bits - 1));
            for (uint32_t i = 0; i < filter->order; i++) {
                const float turn = (float)bits_take_signed(b, width);
                filter->turns[i] =
                    sinf(turn * (float)(PI / 2) / (turn >= 0 ? half - 0.5f : half + 0.5f));
            }
        }
    }
    return !b->over;
}

// A value of 16 in the last book: as many ones as there are bits beyond four, and then those bits.
static int32_t read_far(struct bits *b)
{
    uint32_t bits = 4;
    while (take(b, 1) != 0) {
        if (++bits > 12) {
            b->over = true;
            return 0;
        }
    }
    return (int32_t)(1u << bits | take(b, bits));
}

static inline int32_t signed_value(uint32_t packed, uint32_t shift)
{
    return (int32_t)(packed << (32 - VALUE_BITS - shift)) >> (32 - VALUE_BITS);
}

static void read_lines(const struct audio_aac *aac, struct bits *b, uint32_t number,
                       int32_t *restrict values, uint32_t count)
{
    const struct book *book = &books[number];
    const uint32_t *first = aac->cells + aac->book_at[number];
    const uint32_t together = book->together;
    for (uint32_t i = 0; i < count; i += together) {
        bits_fill(b); // enough for a code and four signs
        const uint32_t packed = read_code(aac->cells, first, b);
        for (uint32_t k = 0; k < together; k++) {
            int32_t value = signed_value(packed, VALUE_BITS * (together - 1 - k));
            if (!book->has_signs && value != 0) {
                value = b->cache >> 63 != 0 ? -value : value;
                bits_drop(b, 1);
            }
            values[i + k] = value;
        }
        if (number == LAST_BOOK) {
            for (uint32_t k = 0; k < 2; k++) {
                if (values[i + k] == 16 || values[i + k] == -16) {
                    const int32_t far = read_far(b);
                    values[i + k] = values[i + k] < 0 ? -far : far;
                }
            }
        }
    }
}

static bool read_values(const struct audio_aac *aac, struct bits *b, struct part *part)
{
    const struct shape *shape = &part->shape;
    uint32_t window = 0;
    memset(part->values, 0, sizeof part->values);
    for (uint32_t g = 0; g < shape->groups; g++) {
        for (uint32_t band = 0; band < shape->bands; band++) {
            const uint32_t book = part->books[cell(g, band)];
            if (book == SILENT || book > LAST_BOOK) {
                continue;
            }
            const uint32_t begin = shape->ends[band], end = shape->ends[band + 1];
            for (uint32_t w = window; w < window + shape->windows[g]; w++) {
                read_lines(aac, b, book, part->values + (size_t)w * SHORT_LINES + begin,
                           end - begin);
            }
            if (b->over) {
                return false;
            }
        }
        window += shape->windows[g];
    }
    return true;
}

bool aac_read_part(struct audio_aac *aac, struct bits *b, struct part *part, bool shape_known)
{
    struct pulses pulses = {0};
    const uint32_t gain = take(b, 8);
    if ((!shape_known && !aac_read_shape(aac, b, &part->shape)) || !read_sections(b, part) ||
        !read_scales(aac, b, part, gain)) {
        return false;
    }
    if (take(b, 1) != 0) {
        if (part->shape.sequence == EIGHT_SHORT) {
            return false;
        }
        read_pulses(b, &pulses);
    }
    memset(part->filter_count, 0, sizeof part->filter_count);
    if (take(b, 1) != 0 && !read_filters(b, part)) {
        return false;
    }
    // The last bit is for gains that only another kind of AAC has.
    return take(b, 1) == 0 && read_values(aac, b, part) && add_pulses(part, &pulses);
}

static void make_noise(struct audio_aac *aac, float *lines, uint32_t count, float loudness)
{
    float energy = 0;
    for (uint32_t i = 0; i < count; i++) {
        aac->random = aac->random * 1664525u + 1013904223u;
        lines[i] = (float)(int32_t)aac->random * 0x1p-31f;
        energy += lines[i] * lines[i];
    }
    const float scale = energy > 0 ? loudness / sqrtf(energy) : 0;
    for (uint32_t i = 0; i < count; i++) {
        lines[i] *= scale;
    }
}

void aac_scale(struct audio_aac *aac, const struct part *part, float *lines)
{
    const struct shape *shape = &part->shape;
    const uint32_t few = sizeof aac->powers / sizeof *aac->powers;
    uint32_t window = 0;
    memset(lines, 0, LINES * sizeof *lines);
    for (uint32_t g = 0; g < shape->groups; g++) {
        for (uint32_t band = 0; band < shape->bands; band++) {
            const uint32_t at = cell(g, band), book = part->books[at];
            const uint32_t begin = shape->ends[band], end = shape->ends[band + 1];
            const float scale = part->scales[at];
            for (uint32_t w = window; w < window + shape->windows[g]; w++) {
                float *out = lines + (size_t)w * SHORT_LINES;
                const int32_t *in = part->values + (size_t)w * SHORT_LINES;
                if (book == NOISE) {
                    make_noise(aac, out + begin, end - begin, scale);
                }
                else if (book != SILENT && book <= LAST_BOOK) {
                    for (uint32_t i = begin; i < end; i++) {
                        const uint32_t size = (uint32_t)abs(in[i]);
                        const float power =
                            size < few ? aac->powers[size] : (float)size * cbrtf((float)size);
                        out[i] = (in[i] < 0 ? -power : power) * scale;
                    }
                }
            }
        }
        window += shape->windows[g];
    }
}

void aac_shape_noise(const struct audio_aac *aac, const struct part *part, float *lines)
{
    const struct shape *shape = &part->shape;
    const bool is_short = shape->sequence == EIGHT_SHORT;
    uint32_t most = is_short ? aac->rate->short_shaped : aac->rate->long_shaped;
    most = most < shape->bands ? most : shape->bands;
    for (uint32_t w = 0; w < shape->window_count; w++) {
        uint32_t top = shape->all_bands;
        for (uint32_t f = 0; f < part->filter_count[w]; f++) {
            const struct filter *filter = &part->filters[w][f];
            const uint32_t bottom = top > filter->length ? top - filter->length : 0;
            const uint32_t begin = shape->ends[bottom < most ? bottom : most];
            const uint32_t end = shape->ends[top < most ? top : most];
            top = bottom;
            if (filter->order == 0 || begin >= end) {
                continue;
            }
            float a[sizeof filter->turns / sizeof *filter->turns] = {0};
            for (uint32_t m = 0; m < filter->order; m++) {
                const float turn = filter->turns[m];
                for (uint32_t i = 0; i < (m + 1) / 2; i++) { // both ends at once
                    const float low = a[i], high = a[m - 1 - i];
                    a[i] = low + turn * high;
                    a[m - 1 - i] = high + turn * low;
                }
                a[m] = turn;
            }
            float *x = lines + (size_t)w * SHORT_LINES + (filter->down ? end - 1 : begin);
            const ptrdiff_t step = filter->down ? -1 : 1;
            for (uint32_t n = 0; n < end - begin; n++, x += step) {
                float sum = *x;
                for (uint32_t i = 0; i < filter->order && i < n; i++) {
                    sum -= a[i] * x[-(ptrdiff_t)(i + 1) * step];
                }
                *x = sum;
            }
        }
    }
}
