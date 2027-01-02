// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include "audio_rate.h"

#include <math.h>
#include <stdbool.h>
#include <string.h>

#include "audio_format.h"
#include "kernels.h"

// A filter has a row of factors for each place between two samples where a result can fall. Two
// rates with a small ratio have few such places, and each has its row. Otherwise the row for a
// place is the cubic through the four around it. With BETWEEN rows from one sample to the next of
// the lower rate its error is below -150 dB.
#define MOST_EXACT 1024u
#define MOST_FACTORS (1u << 18)
#define BETWEEN 128u
#define AROUND 3u // rows more than those: one before the first, two after the last

#define FRESH 512u    // frames that are taken at a time
#define ALIGNMENT 64u // of each part of the memory
#define PLACES 0x1p40 // places between two samples when a rate is not a whole number

struct plan {
    uint64_t step;   // from one result to the next, in parts of a sample of the source
    uint64_t places; // parts in a sample
    bool exact;
    uint32_t between; // rows from one sample to the next, when not exact
    uint32_t rows;
    uint32_t taps;
    uint32_t space; // frames of history
    double cutoff;  // in cycles for each sample of the source
    double shape;   // of the Kaiser window
};

struct audio_rate {
    struct plan plan;
    uint32_t channels;
    uint32_t filled; // frames of history that are there
    uint32_t at;     // where in the history the filter begins for the next result
    uint64_t place;  // and where between two samples it is
    float *table;    // rows of `taps`
    float *row;      // one made of four
    float *history;  // `space` floats for each channel
    void (*filter)(const float *history, size_t stride, uint32_t channels, const float *row,
                   size_t taps, float *target);
};

static const struct {
    double pass; // of the lower rate
    double stop; // dB; the stop band begins at half of the lower rate
} qualities[] = {
    [AUDIO_QUALITY_LOW] = {0.40, 82.0},
    [AUDIO_QUALITY_MEDIUM] = {0.45, 102.0},
    [AUDIO_QUALITY_HIGH] = {0.4535, 122.0},
    [AUDIO_QUALITY_MAX] = {0.4583, 142.0},
};

static uint64_t common(uint64_t a, uint64_t b)
{
    while (b != 0) {
        const uint64_t rest = a % b;
        a = b;
        b = rest;
    }
    return a;
}

static bool make_plan(struct plan *plan, double from, double to, enum audio_quality quality)
{
    if (!(from > 0 && from <= AUDIO_MAX_RATE && to > 0 && to <= AUDIO_MAX_RATE) ||
        from / to > AUDIO_RATE_RATIO || to / from > AUDIO_RATE_RATIO ||
        (unsigned)quality >= sizeof qualities / sizeof qualities[0]) {
        return false;
    }
    if (from == floor(from) && to == floor(to)) {
        const uint64_t both = common((uint64_t)from, (uint64_t)to);
        plan->step = (uint64_t)from / both;
        plan->places = (uint64_t)to / both;
    }
    else {
        plan->step = (uint64_t)llrint(from / to * PLACES);
        plan->places = (uint64_t)PLACES;
    }

    // Kaiser's formulas for the length and the shape of his window. The filter lies in the middle
    // between the pass band and the stop band.
    const double lower = to < from ? to / from : 1.0;
    const double pass = qualities[quality].pass;
    const double stop = qualities[quality].stop;
    const double width = (0.5 - pass) * lower;
    const double taps = (stop - 7.95) / (2.285 * 2 * M_PI * width) + 1;
    plan->taps = ((uint32_t)ceil(taps) + AUDIO_PARTIAL - 1) / AUDIO_PARTIAL * AUDIO_PARTIAL;
    plan->cutoff = (0.5 + pass) / 2 * lower;
    plan->shape = 0.1102 * (stop - 8.7);
    plan->exact = plan->places <= MOST_EXACT && plan->places * plan->taps <= MOST_FACTORS;
    plan->between = (uint32_t)ceil(BETWEEN * lower);
    plan->rows = plan->exact ? (uint32_t)plan->places : plan->between + AROUND;
    plan->space = plan->taps + (plan->taps > FRESH ? plan->taps : FRESH);
    return true;
}

static size_t round_up(size_t bytes)
{
    return (bytes + ALIGNMENT - 1) / ALIGNMENT * ALIGNMENT;
}

static size_t table_bytes(const struct plan *plan)
{
    return round_up((size_t)plan->rows * plan->taps * sizeof(float));
}

size_t audio_rate_size(double from, double to, enum audio_quality quality, uint32_t channels)
{
    struct plan plan;
    if (channels == 0 || channels > AUDIO_MAX_CHANNELS || !make_plan(&plan, from, to, quality)) {
        return 0;
    }
    return round_up(sizeof(struct audio_rate)) + table_bytes(&plan) +
           round_up(plan.taps * sizeof(float)) +
           round_up((size_t)plan.space * channels * sizeof(float));
}

// The modified Bessel function of the first kind and order 0, by its series.
static double bessel(double x)
{
    double sum = 1, term = 1;
    for (int k = 1; term > sum * 1e-17; k++) {
        term *= (x / (2 * k)) * (x / (2 * k));
        sum += term;
    }
    return sum;
}

// The factors for a result that is `place` samples after the middle of the filter. They add up to
// 1, so that a steady level stays exactly what it was.
static void make_row(const struct plan *plan, double place, float *row)
{
    const double half = plan->taps / 2.0;
    const double whole = bessel(plan->shape);
    double sum = 0;
    for (int pass = 0; pass < 2; pass++) {
        double total = 0;
        for (uint32_t i = 0; i < plan->taps; i++) {
            const double time = (double)i - (half - 1) - place;
            const double inside = 1 - (time / half) * (time / half);
            const double angle = 2 * M_PI * plan->cutoff * time;
            const double wave = fabs(angle) < 1e-9 ? 1 : sin(angle) / angle;
            const double factor =
                inside < 0 ? 0 : wave * bessel(plan->shape * sqrt(inside)) / whole;
            total += factor;
            if (pass == 1) {
                row[i] = (float)(factor / sum);
            }
        }
        sum = total;
    }
}

struct audio_rate *audio_rate_init(void *memory, double from, double to, enum audio_quality quality,
                                   uint32_t channels)
{
    struct audio_rate *rate = memory;
    *rate = (struct audio_rate){.channels = channels};
    make_plan(&rate->plan, from, to, quality);
    rate->filter =
        quality == AUDIO_QUALITY_MAX ? audio_kernels()->filter_fine : audio_kernels()->filter;
    const struct plan *plan = &rate->plan;
    char *next = (char *)memory + round_up(sizeof *rate);
    rate->table = (float *)(void *)next;
    next += table_bytes(plan);
    rate->row = (float *)(void *)next;
    next += round_up(plan->taps * sizeof(float));
    rate->history = (float *)(void *)next;

    for (uint32_t i = 0; i < plan->rows; i++) {
        const double place = plan->exact ? (double)i / (double)plan->places
                                         : ((double)i - 1) / (double)plan->between;
        make_row(plan, place, rate->table + (size_t)i * plan->taps);
    }
    audio_rate_reset(rate);
    return rate;
}

void audio_rate_reset(struct audio_rate *rate)
{
    rate->at = 0;
    rate->place = 0;
    rate->filled = rate->plan.taps / 2 - 1;
    memset(rate->history, 0, (size_t)rate->plan.space * rate->channels * sizeof(float));
}

// The factors for the next result.
static const float *next_row(struct audio_rate *rate)
{
    const struct plan *plan = &rate->plan;
    const size_t taps = plan->taps;
    if (plan->exact) {
        return rate->table + rate->place * taps;
    }
    const double place = (double)rate->place / (double)plan->places * plan->between;
    const double below = floor(place);
    const double x = place - below;
    // Lagrange's cubic through the rows at -1, 0, 1 and 2.
    const float a = (float)(-x * (x - 1) * (x - 2) / 6);
    const float b = (float)((x + 1) * (x - 1) * (x - 2) / 2);
    const float c = (float)(-(x + 1) * x * (x - 2) / 2);
    const float d = (float)((x + 1) * x * (x - 1) / 6);
    const float *rows = rate->table + (size_t)below * taps;
    float *restrict row = rate->row;
    for (size_t i = 0; i < taps; i++) {
        row[i] =
            (rows[i] * a + rows[i + 3 * taps] * d) + (rows[i + taps] * b + rows[i + 2 * taps] * c);
    }
    return row;
}

// Moves what the filter still needs (it is longer than any step) to the front, and takes as much
// more as there is room for.
static size_t take(struct audio_rate *rate, const float *source, size_t frames)
{
    const uint32_t space = rate->plan.space;
    if (rate->at > 0) {
        for (uint32_t c = 0; c < rate->channels; c++) {
            float *history = rate->history + (size_t)c * space;
            memmove(history, history + rate->at, (rate->filled - rate->at) * sizeof *history);
        }
        rate->filled -= rate->at;
        rate->at = 0;
    }
    const size_t count = space - rate->filled < frames ? space - rate->filled : frames;
    for (uint32_t c = 0; c < rate->channels; c++) {
        float *history = rate->history + (size_t)c * space + rate->filled;
        for (size_t i = 0; i < count; i++) {
            history[i] = source[i * rate->channels + c];
        }
    }
    rate->filled += (uint32_t)count;
    return count;
}

size_t audio_rate_run(struct audio_rate *rate, const float *source, size_t frames, size_t *used,
                      float *target, size_t room)
{
    const struct plan *plan = &rate->plan;
    size_t made = 0;
    *used = 0;
    while (made < room) {
        if (rate->at + plan->taps > rate->filled) {
            if (*used == frames) {
                break;
            }
            *used += take(rate, source + *used * rate->channels, frames - *used);
            continue;
        }
        rate->filter(rate->history + rate->at, plan->space, rate->channels, next_row(rate),
                     plan->taps, target + made * rate->channels);
        made++;
        rate->place += plan->step;
        rate->at += (uint32_t)(rate->place / plan->places);
        rate->place %= plan->places;
    }
    return made;
}

size_t audio_rate_needs(const struct audio_rate *rate, size_t frames)
{
    if (frames == 0) {
        return 0;
    }
    const unsigned __int128 steps = (unsigned __int128)rate->plan.step * (frames - 1);
    const size_t last = rate->at + (size_t)((steps + rate->place) / rate->plan.places);
    return last + rate->plan.taps > rate->filled ? last + rate->plan.taps - rate->filled : 0;
}

uint32_t audio_rate_ahead(const struct audio_rate *rate)
{
    return rate->plan.taps / 2;
}
