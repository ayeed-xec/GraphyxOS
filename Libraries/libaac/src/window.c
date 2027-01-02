// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The GRAPHYX Authors

// From the spectrum to sound (ISO 14496-3, 4.6.11): an inverse cosine transform for each window,
// whose halves overlap those of the windows beside it.

#include <math.h>

#include "parts.h"

#define PI 3.14159265358979323846

static void make_turn(struct turn *turn, uint32_t points, float *t)
{
    const uint32_t row = points;
    for (uint32_t i = 0; i < points; i++) {
        t[i] = (float)cos(2 * PI * i / points);
        t[row + i] = (float)sin(2 * PI * i / points);
        t[2 * row + i] = (float)cos(PI / 2 * (i + 0.125) / points);
        t[3 * row + i] = (float)sin(PI / 2 * (i + 0.125) / points);
    }
    *turn = (struct turn){points, t, t + row, t + 2 * row, t + 3 * row};
}

static double bessel(double x)
{
    double sum = 1, term = 1;
    for (int k = 1; k < 50; k++) {
        term *= x / (2 * k) * (x / (2 * k));
        sum += term;
    }
    return sum;
}

static void make_kaiser(float *window, uint32_t half, double alpha)
{
    double whole = 0, sum = 0;
    for (uint32_t pass = 0; pass < 2; pass++) {
        for (uint32_t i = 0; i <= half; i++) {
            const double x = 2.0 * i / half - 1;
            const double w = bessel(PI * alpha * sqrt(1 - x * x));
            if (pass == 0) {
                whole += w;
            }
            else if (i < half) {
                sum += w;
                window[i] = (float)sqrt(sum / whole);
            }
        }
    }
}

void aac_make_windows(struct audio_aac *aac)
{
    make_turn(&aac->long_turn, LONG_TURN, aac->long_turns);
    make_turn(&aac->short_turn, SHORT_TURN, aac->short_turns);
    for (uint32_t i = 0; i < LINES; i++) {
        aac->long_windows[0][i] = (float)sin(PI / 2 * (i + 0.5) / (double)LINES);
    }
    for (uint32_t i = 0; i < SHORT_LINES; i++) {
        aac->short_windows[0][i] = (float)sin(PI / 2 * (i + 0.5) / (double)SHORT_LINES);
    }
    make_kaiser(aac->long_windows[1], LINES, 4);
    make_kaiser(aac->short_windows[1], SHORT_LINES, 6);
}

// One pass of Stockham's transform: groups of four points, `left` of them not yet transformed, in
// `step` rows that are treated alike.
static void pass4(const struct turn *turn, uint32_t left, uint32_t step, const float *restrict xr,
                  const float *restrict xi, float *restrict yr, float *restrict yi)
{
    const uint32_t m = left / 4, far = m * step;
    for (uint32_t p = 0; p < m; p++) {
        const float c1 = turn->cosines[p * step], s1 = -turn->sines[p * step];
        const float c2 = turn->cosines[2 * p * step], s2 = -turn->sines[2 * p * step];
        const float c3 = turn->cosines[3 * p * step], s3 = -turn->sines[3 * p * step];
        const float *restrict ar = xr + (size_t)p * step, *restrict ai = xi + (size_t)p * step;
        float *restrict br = yr + (size_t)4 * p * step, *restrict bi = yi + (size_t)4 * p * step;
        for (uint32_t q = 0; q < step; q++) {
            const float evenr = ar[q] + ar[q + 2 * far], eveni = ai[q] + ai[q + 2 * far];
            const float awayr = ar[q] - ar[q + 2 * far], awayi = ai[q] - ai[q + 2 * far];
            const float oddr = ar[q + far] + ar[q + 3 * far], oddi = ai[q + far] + ai[q + 3 * far];
            // Times -i
            const float turnr = ai[q + far] - ai[q + 3 * far],
                        turni = ar[q + 3 * far] - ar[q + far];
            br[q] = evenr + oddr;
            bi[q] = eveni + oddi;
            const float r1 = awayr + turnr, i1 = awayi + turni;
            const float r2 = evenr - oddr, i2 = eveni - oddi;
            const float r3 = awayr - turnr, i3 = awayi - turni;
            br[q + step] = r1 * c1 - i1 * s1;
            bi[q + step] = r1 * s1 + i1 * c1;
            br[q + 2 * step] = r2 * c2 - i2 * s2;
            bi[q + 2 * step] = r2 * s2 + i2 * c2;
            br[q + 3 * step] = r3 * c3 - i3 * s3;
            bi[q + 3 * step] = r3 * s3 + i3 * c3;
        }
    }
}

static void pass2(uint32_t step, const float *restrict xr, const float *restrict xi,
                  float *restrict yr, float *restrict yi)
{
    for (uint32_t q = 0; q < step; q++) {
        yr[q] = xr[q] + xr[q + step];
        yi[q] = xi[q] + xi[q + step];
        yr[q + step] = xr[q] - xr[q + step];
        yi[q + step] = xi[q] - xi[q + step];
    }
}

// The middle half of what the inverse transform of 2 * points lines gives: 2 * points samples. The
// quarter before it is its first half, reversed and negated, and the one behind is its second half,
// reversed.
static void inverse(struct audio_aac *aac, const struct turn *turn, const float *lines,
                    float *restrict middle)
{
    const uint32_t points = turn->points;
    float *xr = aac->work[0], *xi = aac->work[1], *yr = aac->work[2], *yi = aac->work[3];
    const float *c = turn->first_cosines, *s = turn->first_sines;
    for (uint32_t k = 0; k < points; k++) {
        const float a = lines[2 * k], b = lines[2 * points - 1 - 2 * k];
        xr[k] = b * c[k] - a * s[k]; // (b - ia) times the twiddle, whose sine counts as negative
        xi[k] = -(a * c[k] + b * s[k]);
    }
    uint32_t left = points, step = 1;
    for (; left >= 4; left /= 4, step *= 4) {
        pass4(turn, left, step, xr, xi, yr, yi);
        float *t = xr;
        xr = yr;
        yr = t;
        t = xi;
        xi = yi;
        yi = t;
    }
    if (left == 2) {
        pass2(step, xr, xi, yr, yi);
        xr = yr;
        xi = yi;
    }
    const float scale = 1.0f / (32768.0f * 2 * (float)points);
    for (uint32_t k = 0; k < points; k++) {
        middle[2 * k] = (xr[k] * c[k] + xi[k] * s[k]) * scale;
        middle[2 * points - 1 - 2 * k] = (xi[k] * c[k] - xr[k] * s[k]) * scale;
    }
}

// A window of 2 * half samples, of which only the middle is known.
static void add_rising(float *restrict out, const float *restrict middle, const float *window,
                       uint32_t half)
{
    const uint32_t quarter = half / 2;
    for (uint32_t i = 0; i < quarter; i++) {
        out[i] -= middle[quarter - 1 - i] * window[i];
    }
    for (uint32_t i = 0; i < quarter; i++) {
        out[quarter + i] += middle[i] * window[quarter + i];
    }
}

static void add_falling(float *restrict out, const float *restrict middle, const float *window,
                        uint32_t half)
{
    const uint32_t quarter = half / 2;
    for (uint32_t i = 0; i < quarter; i++) {
        out[i] += middle[quarter + i] * window[half - 1 - i];
    }
    for (uint32_t i = 0; i < quarter; i++) {
        out[quarter + i] += middle[half - 1 - i] * window[quarter - 1 - i];
    }
}

void aac_to_sound(struct audio_aac *aac, struct channel *channel, float *samples, uint32_t stride)
{
    enum { FLAT = (LINES - SHORT_LINES) / 2 }; // where the short windows begin
    float *restrict now = aac->work[4], *restrict middle = aac->work[5];
    float *restrict before = channel->before;
    const float *const old_short = aac->short_windows[channel->curve];
    const float *const new_short = aac->short_windows[channel->next_curve];
    const uint32_t sequence = channel->sequence;
    memcpy(now, before, sizeof channel->before);
    memset(before, 0, sizeof channel->before);

    if (sequence == EIGHT_SHORT) {
        for (uint32_t w = 0; w < WINDOWS; w++) {
            inverse(aac, &aac->short_turn, channel->spectrum + (size_t)w * SHORT_LINES, middle);
            // Its halves are in this packet, or in the next one, or the first one of them ends
            // where that begins.
            float piece[2 * SHORT_LINES] = {0};
            add_rising(piece, middle, w == 0 ? old_short : new_short, SHORT_LINES);
            add_falling(piece + SHORT_LINES, middle, new_short, SHORT_LINES);
            const uint32_t at = FLAT + w * SHORT_LINES;
            for (uint32_t i = 0; i < 2 * SHORT_LINES; i++) {
                if (at + i < LINES) {
                    now[at + i] += piece[i];
                }
                else {
                    before[at + i - LINES] += piece[i];
                }
            }
        }
    }
    else {
        inverse(aac, &aac->long_turn, channel->spectrum, middle);
        if (sequence == LONG_STOP) {
            for (uint32_t i = 0; i < SHORT_LINES / 2; i++) {
                now[FLAT + i] -= middle[LINES / 2 - 1 - FLAT - i] * old_short[i];
                now[LINES / 2 + i] += middle[i] * old_short[SHORT_LINES / 2 + i];
            }
            for (uint32_t i = FLAT + SHORT_LINES; i < LINES; i++) {
                now[i] += middle[i - LINES / 2];
            }
        }
        else {
            add_rising(now, middle, aac->long_windows[channel->curve], LINES);
        }
        if (sequence == LONG_START) {
            for (uint32_t i = 0; i < FLAT; i++) {
                before[i] = middle[LINES / 2 + i];
            }
            for (uint32_t i = 0; i < SHORT_LINES / 2; i++) {
                before[FLAT + i] = middle[LINES / 2 + FLAT + i] * new_short[SHORT_LINES - 1 - i];
                before[LINES / 2 + i] = middle[LINES - 1 - i] * new_short[SHORT_LINES / 2 - 1 - i];
            }
        }
        else {
            add_falling(before, middle, aac->long_windows[channel->next_curve], LINES);
        }
    }
    channel->curve = channel->next_curve;
    for (uint32_t i = 0; i < LINES; i++) {
        samples[(size_t)i * stride] = now[i];
    }
}
