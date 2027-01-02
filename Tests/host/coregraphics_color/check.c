// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Host test for src/color: the numbers of each space derived again in long double, the curves at
// the points the standards print, conversions against the plain formulas, and defined results for
// any input. `check --all` also tries every 8-bit RGB colour (see check_every_color).

#include <float.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "color.h"

static unsigned long checks;

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        checks++;                                                                                  \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                        \
            exit(1);                                                                               \
        }                                                                                          \
    } while (0)

typedef long double real;

struct matrix {
    real m[3][3];
};

static struct matrix multiply(const struct matrix *a, const struct matrix *b)
{
    struct matrix r;

    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++) {
            r.m[i][j] = 0;
            for (int k = 0; k < 3; k++)
                r.m[i][j] += a->m[i][k] * b->m[k][j];
        }
    return r;
}

// By cofactors.
static struct matrix inverse(const struct matrix *a)
{
    struct matrix r;
    real det = 0;

    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++) {
            int p = (j + 1) % 3, q = (j + 2) % 3, s = (i + 1) % 3, t = (i + 2) % 3;
            r.m[i][j] = a->m[p][s] * a->m[q][t] - a->m[p][t] * a->m[q][s];
        }
    for (int k = 0; k < 3; k++)
        det += a->m[0][k] * r.m[k][0];
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++)
            r.m[i][j] /= det;
    return r;
}

static void apply(const struct matrix *a, const real v[3], real r[3])
{
    for (int i = 0; i < 3; i++)
        r[i] = a->m[i][0] * v[0] + a->m[i][1] * v[1] + a->m[i][2] * v[2];
}

// Chromaticities of R, G, B and white.
static const real bt709[4][2] = {
    {0.64L, 0.33L}, {0.30L, 0.60L}, {0.15L, 0.06L}, {0.3127L, 0.3290L}};
static const real p3[4][2] = {
    {0.680L, 0.320L}, {0.265L, 0.690L}, {0.150L, 0.060L}, {0.3127L, 0.3290L}};

static void white_xyz(const real xy[2], real xyz[3])
{
    xyz[0] = xy[0] / xy[1];
    xyz[1] = 1;
    xyz[2] = (1 - xy[0] - xy[1]) / xy[1];
}

// Linear RGB to XYZ relative to the space's own white.
static struct matrix derive(const real xy[4][2])
{
    struct matrix columns, inverted;
    real white[3], scale[3];

    for (int j = 0; j < 3; j++) {
        columns.m[0][j] = xy[j][0];
        columns.m[1][j] = xy[j][1];
        columns.m[2][j] = 1 - xy[j][0] - xy[j][1];
    }
    white_xyz(xy[3], white);
    inverted = inverse(&columns);
    apply(&inverted, white, scale);
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++)
            columns.m[i][j] *= scale[j];
    return columns;
}

// The white of the connection space, ICC.1:2010, 7.2.16.
static const real d50[3] = {0.9642L, 1.0L, 0.8249L};

static struct matrix adapt(const real white_xy[2], const real to_white[3])
{
    static const struct matrix bradford = {
        {{0.8951L, 0.2664L, -0.1614L}, {-0.7502L, 1.7135L, 0.0367L}, {0.0389L, -0.0685L, 1.0296L}}};
    struct matrix back = inverse(&bradford), scaled = bradford;
    real white[3], from[3], to[3];

    white_xyz(white_xy, white);
    apply(&bradford, white, from);
    apply(&bradford, to_white, to);
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++)
            scaled.m[i][j] *= to[i] / from[i];
    return multiply(&back, &scaled);
}

static bool near(real a, real b, real tolerance)
{
    return fabsl(a - b) <= tolerance;
}

static bool matrix_near(const struct matrix *a, const double b[3][3], real tolerance)
{
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++)
            if (!near(a->m[i][j], (real)b[i][j], tolerance))
                return false;
    return true;
}

// The matrix as a profile holds it, in multiples of 1 / 65536 (ICC.1:2010, 4.6), cut off or to the
// nearest; then every row is scaled so that white is d50.
static struct matrix as_profile(const struct matrix *a, bool cut_off)
{
    struct matrix r;

    for (int i = 0; i < 3; i++) {
        real sum = 0;

        for (int j = 0; j < 3; j++) {
            r.m[i][j] = a->m[i][j] * 65536;
            r.m[i][j] = cut_off ? truncl(r.m[i][j]) : roundl(r.m[i][j]);
            sum += r.m[i][j];
        }
        for (int j = 0; j < 3; j++)
            r.m[i][j] *= d50[i] / sum;
    }
    return r;
}

static const struct color_space *space(int name)
{
    return color_named((enum color_name)name);
}

static bool is_p3(int name)
{
    return name >= COLOR_DISPLAY_P3 && name <= COLOR_EXTENDED_LINEAR_DISPLAY_P3;
}

// Linear RGB to XYZ relative to D50, for the spaces of BT.709 or P3.
static struct matrix to_connection(bool wide)
{
    static const real d50_xy[2] = {0.3457L, 0.3585L};
    struct matrix own = derive(wide ? p3 : bt709), change, all;
    real white[3];

    white_xyz(d50_xy, white);
    change = adapt(bt709[3], wide ? d50 : white);
    all = multiply(&change, &own);
    return as_profile(&all, !wide);
}

static void check_matrices(void)
{
    // IEC 61966-2-1 prints the matrix of sRGB at D65 with four decimals.
    static const double printed[3][3] = {
        {0.4124, 0.3576, 0.1805}, {0.2126, 0.7152, 0.0722}, {0.0193, 0.1192, 0.9505}};
    struct matrix srgb = derive(bt709);
    struct matrix adapted_srgb = to_connection(false), adapted_wide = to_connection(true);
    struct matrix back_srgb = inverse(&adapted_srgb), back_wide = inverse(&adapted_wide);
    struct matrix to_d50 = adapt(bt709[3], d50), to_d65 = inverse(&to_d50);

    CHECK(matrix_near(&srgb, printed, 0.00005L));
    for (int name = 0; name < COLOR_NAME_COUNT; name++) {
        const struct color_space *s = space(name);
        struct matrix stored, at_d65;

        if (s->model != COLOR_RGB)
            continue;
        CHECK(matrix_near(is_p3(name) ? &adapted_wide : &adapted_srgb, s->to_xyz, 1e-15L));
        CHECK(matrix_near(is_p3(name) ? &back_wide : &back_srgb, s->from_xyz, 1e-14L));
        if (is_p3(name))
            continue;
        // The stored primaries, taken back to D65, are the printed ones but for the steps of a
        // profile, which are 1.5e-5.
        for (int i = 0; i < 3; i++)
            for (int j = 0; j < 3; j++)
                stored.m[i][j] = (real)s->to_xyz[i][j];
        at_d65 = multiply(&to_d65, &stored);
        CHECK(matrix_near(&at_d65, printed, 0.0001L));
    }
}

static void check_table(void)
{
    static const struct {
        int name;
        enum color_model model;
        bool extended, device;
        double gamma; // 0 for the curve of sRGB
    } want[] = {
        {COLOR_SRGB, COLOR_RGB, false, false, 0},
        {COLOR_LINEAR_SRGB, COLOR_RGB, false, false, 1},
        {COLOR_EXTENDED_SRGB, COLOR_RGB, true, false, 0},
        {COLOR_EXTENDED_LINEAR_SRGB, COLOR_RGB, true, false, 1},
        {COLOR_DISPLAY_P3, COLOR_RGB, false, false, 0},
        {COLOR_LINEAR_DISPLAY_P3, COLOR_RGB, false, false, 1},
        {COLOR_EXTENDED_DISPLAY_P3, COLOR_RGB, true, false, 0},
        {COLOR_EXTENDED_LINEAR_DISPLAY_P3, COLOR_RGB, true, false, 1},
        {COLOR_GRAY_GAMMA_2_2, COLOR_GRAY, false, false, 0},
        {COLOR_LINEAR_GRAY, COLOR_GRAY, false, false, 1},
        {COLOR_EXTENDED_GRAY, COLOR_GRAY, true, false, 0},
        {COLOR_EXTENDED_LINEAR_GRAY, COLOR_GRAY, true, false, 1},
        {COLOR_DEVICE_RGB, COLOR_RGB, false, true, 0},
        {COLOR_DEVICE_GRAY, COLOR_GRAY, false, true, 0},
        {COLOR_DEVICE_CMYK, COLOR_CMYK, false, true, 1},
    };

    CHECK(sizeof want / sizeof want[0] == COLOR_NAME_COUNT);
    for (size_t i = 0; i < COLOR_NAME_COUNT; i++) {
        const struct color_space *s = space(want[i].name);
        size_t count = want[i].model == COLOR_GRAY ? 1 : want[i].model == COLOR_RGB ? 3 : 4;
        double g = want[i].gamma;

        CHECK(s != NULL);
        CHECK(s->model == want[i].model);
        CHECK(s->extended == want[i].extended);
        CHECK(s->device == want[i].device);
        CHECK(color_component_count(s) == count);
        CHECK(s->curve.g == (g == 0 ? 2.4 : g));
        CHECK(s->curve.d == (g == 0 ? 0.04045 : 0));
        CHECK(s->curve.e == 0 && s->curve.f == 0);
    }
    CHECK(space(COLOR_NAME_COUNT) == NULL);
    CHECK(space(-1) == NULL);
}

static void check_same(void)
{
    // Spaces with one letter mean the same values.
    static const char group[COLOR_NAME_COUNT + 1] = "abcdefghijklaim";
    struct color_space copy;

    for (int a = 0; a < COLOR_NAME_COUNT; a++)
        for (int b = 0; b < COLOR_NAME_COUNT; b++)
            CHECK(color_space_same(space(a), space(b)) == (group[a] == group[b]));

    copy = *space(COLOR_SRGB);
    CHECK(color_space_same(&copy, space(COLOR_SRGB)));
    copy.to_xyz[2][1] += 0.001;
    CHECK(!color_space_same(&copy, space(COLOR_SRGB)));
    copy = *space(COLOR_LINEAR_GRAY);
    copy.to_xyz[0][0] = 5; // means nothing for gray
    CHECK(color_space_same(&copy, space(COLOR_LINEAR_GRAY)));
    copy.curve.f = 0.5;
    CHECK(!color_space_same(&copy, space(COLOR_LINEAR_GRAY)));
}

// At 0.04045 itself color.h (ICC.1, type 4) takes the power and IEC 61966-2-1 the line. The two
// are 2.3e-9 apart there; this follows color.h.
static real srgb_to_linear(real x)
{
    real m = fabsl(x);
    real y = (double)m < 0.04045 ? m / 12.92L : powl((m + 0.055L) / 1.055L, 2.4L);
    return x < 0 ? -y : y;
}

static real srgb_to_encoded(real y)
{
    real m = fabsl(y);
    real x = m <= 0.0031308L ? m * 12.92L : 1.055L * powl(m, 1 / 2.4L) - 0.055L;
    return y < 0 ? -x : x;
}

static real reference_decode(const struct color_space *s, real x)
{
    if (s->curve.g == 2.4)
        return srgb_to_linear(x);
    return x;
}

static real reference_encode(const struct color_space *s, real y)
{
    if (s->curve.g == 2.4)
        return srgb_to_encoded(y);
    return y;
}

static void check_curves(void)
{
    const struct color_space *srgb = space(COLOR_SRGB);
    double d = 0.04045;

    // The breakpoint: the line below it, the power from it on, and the two nearly meet.
    CHECK(color_decode(srgb, nextafter(d, 0)) <= 0.04045 / 12.92);
    CHECK(near((real)color_decode(srgb, nextafter(d, 0)), 0.04045L / 12.92L, 1e-17L));
    CHECK(near((real)color_decode(srgb, d), powl((0.04045L + 0.055L) / 1.055L, 2.4L), 1e-17L));
    CHECK(near((real)color_encode(srgb, 0.0031308), 0.04045L, 5e-7L));
    CHECK(near((real)color_encode(srgb, 0.003), 0.003L * 12.92L, 1e-16L));

    for (int name = 0; name < COLOR_NAME_COUNT; name++) {
        const struct color_space *s = space(name);
        bool decodes = true, encodes = true, returns = true, rises = true, odd = true;
        double last = -1, last_encoded = -1;
        int steps = 20000;

        CHECK(color_decode(s, 0) == 0);
        CHECK(color_encode(s, 0) == 0);
        CHECK(color_decode(s, 1) == 1);
        CHECK(color_encode(s, 1) == 1);
        for (int i = 0; i <= steps; i++) {
            double x = (double)i / steps * (s->extended ? 4 : 1);
            double y = color_decode(s, x), back = color_encode(s, y), e = color_encode(s, x);

            decodes = decodes && near((real)y, reference_decode(s, (real)x), 1e-14L);
            // Between 0.0031308 and 0.04045 / 12.92 the two pieces differ by less than 5e-7.
            encodes = encodes && near((real)e, reference_encode(s, (real)x),
                                      x >= 0.0031308 && x < 0.0031309 ? 5e-7L : 1e-14L);
            returns = returns && fabs(back - x) <= 1e-14;
            rises = rises && y > last && e > last_encoded;
            last = y;
            last_encoded = e;
            if (s->extended)
                odd = odd && color_decode(s, -x) == -y && color_encode(s, -x) == -e;
            else
                odd = odd && color_decode(s, -x) == 0 && color_encode(s, -x) == 0 &&
                      color_decode(s, 1 + x) == 1 && color_encode(s, 1 + x) == 1;
        }
        CHECK(decodes);
        CHECK(encodes);
        CHECK(returns);
        CHECK(rises);
        CHECK(odd);
    }
}

// Values of an RGB space in another one by the formulas alone.
static void reference_rgb(int from, const double in[3], int to, real out[3])
{
    struct matrix a = to_connection(is_p3(from)), b = to_connection(is_p3(to));
    struct matrix back = inverse(&b), all = multiply(&back, &a);
    real linear[3], result[3];

    for (int i = 0; i < 3; i++)
        linear[i] = reference_decode(space(from), (real)in[i]);
    apply(&all, linear, result);
    for (int i = 0; i < 3; i++) {
        out[i] = reference_encode(space(to), result[i]);
        if (!space(to)->extended)
            out[i] = out[i] < 0 ? 0 : out[i] > 1 ? 1 : out[i];
    }
}

static void check_rgb(void)
{
    static const double colors[][3] = {{1, 0, 0},         {0, 1, 0},       {0, 0, 1},
                                       {1, 1, 0},         {0, 1, 1},       {1, 0, 1},
                                       {0.5, 0.25, 0.75}, {0.2, 0.9, 0.4}, {0.01, 0.02, 0.97}};
    double red[3] = {1, 0, 0}, out[3];

    // P3's red in extended sRGB, in long double: outside on both sides.
    color_convert(space(COLOR_DISPLAY_P3), red, space(COLOR_EXTENDED_SRGB), out);
    CHECK(out[0] > 1.09 && out[0] < 1.10 && out[1] < -0.2 && out[2] < -0.1);
    color_convert(space(COLOR_DISPLAY_P3), red, space(COLOR_SRGB), out);
    CHECK(out[0] == 1 && out[1] == 0 && out[2] == 0);

    for (int from = 0; from < COLOR_NAME_COUNT; from++)
        for (int to = 0; to < COLOR_NAME_COUNT; to++) {
            bool right = true;

            if (space(from)->model != COLOR_RGB || space(to)->model != COLOR_RGB)
                continue;
            for (size_t i = 0; i < sizeof colors / sizeof colors[0]; i++) {
                real want[3];
                reference_rgb(from, colors[i], to, want);
                color_convert(space(from), colors[i], space(to), out);
                // The curve of sRGB has the slope 12.92 at 0, and 1e-15 becomes 1.3e-14.
                for (int c = 0; c < 3; c++)
                    right = right && near((real)out[c], want[c], 5e-14L);
            }
            CHECK(right);
        }
}

// What macOS 26.3 gives (coregraphics/color:match and ramp of Tests/probes). It works in single
// precision with a power function of its own, which is off by up to 6e-7 after the curve; its two
// processors differ by 1e-7.
static void check_measured(void)
{
    static const struct {
        int from, to;
        double in[3], out[3];
    } lines[] = {
        {COLOR_SRGB,
         COLOR_DISPLAY_P3,
         {1, 0, 0},
         {0.91746991872787476, 0.20036894083023071, 0.13852068781852722}},
        {COLOR_SRGB,
         COLOR_DISPLAY_P3,
         {0, 1, 0},
         {0.45842450857162476, 0.98526126146316528, 0.29824867844581604}},
        {COLOR_SRGB, COLOR_DISPLAY_P3, {0, 0, 1}, {0.00021824103896506131, 0, 0.95960253477096558}},
        {COLOR_SRGB,
         COLOR_DISPLAY_P3,
         {0.1, 0.2, 0.3},
         {0.12380477041006088, 0.19751980900764465, 0.2918221652507782}},
        {COLOR_SRGB,
         COLOR_DISPLAY_P3,
         {0.9, 0.6, 0.1},
         {0.85654747486114502, 0.61316365003585815, 0.23646661639213562}},
        {COLOR_DISPLAY_P3,
         COLOR_EXTENDED_SRGB,
         {1, 0, 0},
         {1.0930908918380737, -0.22684034705162048, -0.15007957816123962}},
        {COLOR_DISPLAY_P3,
         COLOR_EXTENDED_SRGB,
         {0, 0, 1},
         {-0.00035185276647098362, 0.00027732315356843174, 1.0420056581497192}},
        {COLOR_DISPLAY_P3,
         COLOR_EXTENDED_SRGB,
         {0.25, 0.5, 0.75},
         {0.12397786229848862, 0.50735890865325928, 0.77111870050430298}},
        {COLOR_SRGB, COLOR_DEVICE_GRAY, {1, 0, 0}, {0.50903069972991943}},
        {COLOR_SRGB, COLOR_DEVICE_GRAY, {0, 1, 0}, {0.86338680982589722}},
        {COLOR_SRGB, COLOR_DEVICE_GRAY, {0, 0, 1}, {0.27307906746864319}},
        {COLOR_GRAY_GAMMA_2_2, COLOR_LINEAR_GRAY, {0.03125}, {0.0024187308736145496}},
        {COLOR_GRAY_GAMMA_2_2, COLOR_LINEAR_GRAY, {0.0625}, {0.0051556671969592571}},
        {COLOR_GRAY_GAMMA_2_2, COLOR_LINEAR_GRAY, {0.5}, {0.21404114365577698}},
        {COLOR_GRAY_GAMMA_2_2, COLOR_LINEAR_GRAY, {0.9375}, {0.86366897821426392}},
        {COLOR_LINEAR_SRGB,
         COLOR_SRGB,
         {0.1875, 0.1875, 0.65625},
         {0.47021406888961792, 0.47021406888961792, 0.83017951250076294}},
    };

    for (size_t i = 0; i < sizeof lines / sizeof lines[0]; i++) {
        double out[3];

        color_convert(space(lines[i].from), lines[i].in, space(lines[i].to), out);
        for (size_t c = 0; c < color_component_count(space(lines[i].to)); c++)
            CHECK(near((real)out[c], (real)lines[i].out[c], 1e-6L));
    }
}

static void check_neutral(void)
{
    for (int from = 0; from < COLOR_NAME_COUNT; from++)
        for (int to = 0; to < COLOR_NAME_COUNT; to++) {
            const struct color_space *a = space(from), *b = space(to);
            bool neutral = true, right = true;
            double white[4] = {1, 1, 1, 0}, black[4] = {0, 0, 0, 1}, out[4] = {0};
            double white_want[4] = {1, 1, 1, 0}, black_want[4] = {0, 0, 0, 1};

            if (a->model == COLOR_CMYK)
                memset(white, 0, sizeof white);
            if (b->model == COLOR_CMYK)
                memset(white_want, 0, sizeof white_want);
            color_convert(a, white, b, out);
            CHECK(memcmp(out, white_want, color_component_count(b) * sizeof out[0]) == 0);
            color_convert(a, black, b, out);
            for (size_t i = 0; i < color_component_count(b); i++)
                right = right && out[i] == black_want[i];
            CHECK(right);

            if (a->model == COLOR_CMYK || b->model == COLOR_CMYK)
                continue;
            for (int i = 0; i <= 1000; i++) {
                double x = i / 1000.0, in[3] = {x, x, x};
                real want = reference_encode(b, reference_decode(a, (real)x));

                color_convert(a, in, b, out);
                right = right && near((real)out[0], want, 1e-12L);
                for (size_t c = 1; c < color_component_count(b); c++)
                    neutral = neutral && out[c] == out[0];
            }
            CHECK(right);
            CHECK(neutral);
        }
}

static void check_gray(void)
{
    struct matrix srgb = to_connection(false), wide = to_connection(true);

    for (int from = 0; from < COLOR_NAME_COUNT; from++)
        for (int to = 0; to < COLOR_NAME_COUNT; to++) {
            const double in[3] = {0.8, 0.3, 0.1};
            const struct matrix *m = is_p3(from) ? &wide : &srgb;
            real luminance = 0;
            double out;

            if (space(from)->model != COLOR_RGB || space(to)->model != COLOR_GRAY)
                continue;
            for (int c = 0; c < 3; c++)
                luminance += m->m[1][c] * reference_decode(space(from), (real)in[c]);
            color_convert(space(from), in, space(to), &out);
            CHECK(near((real)out, reference_encode(space(to), luminance), 1e-14L));
        }
}

// ISO 32000-1, 10.3, for device spaces.
static void check_cmyk(void)
{
    const struct color_space *cmyk = space(COLOR_DEVICE_CMYK), *rgb = space(COLOR_DEVICE_RGB);
    const struct color_space *gray = space(COLOR_DEVICE_GRAY);
    bool to_rgb = true, to_gray = true, from_rgb = true, returns = true, from_gray = true;

    for (int c = 0; c <= 8; c++)
        for (int m = 0; m <= 8; m++)
            for (int y = 0; y <= 8; y++) {
                double value[3] = {c / 8.0, m / 8.0, y / 8.0}, out[4], back[3];
                int least = c > m ? c : m; // the largest of R, G, B leaves the least ink

                least = least > y ? least : y;
                color_convert(rgb, value, cmyk, out);
                from_rgb = from_rgb && out[0] == (least - c) / 8.0 && out[1] == (least - m) / 8.0 &&
                           out[2] == (least - y) / 8.0 && out[3] == (8 - least) / 8.0;
                color_convert(cmyk, out, rgb, back);
                returns = returns && memcmp(back, value, sizeof back) == 0;
                for (int k = 0; k <= 8; k++) {
                    double ink[4] = {value[0], value[1], value[2], k / 8.0};
                    int r = 8 - c - k, g = 8 - m - k, b = 8 - y - k;
                    // In units of 1 / 800.
                    int luminance = 800 - 30 * c - 59 * m - 11 * y - 100 * k;

                    color_convert(cmyk, ink, rgb, out);
                    to_rgb = to_rgb && out[0] == (r > 0 ? r : 0) / 8.0 &&
                             out[1] == (g > 0 ? g : 0) / 8.0 && out[2] == (b > 0 ? b : 0) / 8.0;
                    color_convert(cmyk, ink, gray, out);
                    to_gray =
                        to_gray && fabs(out[0] - (luminance > 0 ? luminance : 0) / 800.0) <= 4e-16;
                }
            }
    for (int i = 0; i <= 64; i++) {
        double value = i / 64.0, out[4];
        color_convert(gray, &value, cmyk, out);
        from_gray = from_gray && out[0] == 0 && out[1] == 0 && out[2] == 0 && out[3] == 1 - value;
    }
    CHECK(to_rgb);
    CHECK(to_gray);
    CHECK(from_rgb);
    CHECK(returns);
    CHECK(from_gray);
}

// Every pair of spaces with every combination of difficult values.
static void check_total(void)
{
    static const double values[] = {NAN,     INFINITY, -INFINITY, DBL_MAX, -DBL_MAX, 1e308, -1e200,
                                    DBL_MIN, 4e-324,   -4e-324,   -0.0,    0.04045,  1,     -3};
    enum { COUNT = sizeof values / sizeof values[0] };

    for (int from = 0; from < COLOR_NAME_COUNT; from++)
        for (int to = 0; to < COLOR_NAME_COUNT; to++) {
            const struct color_space *a = space(from), *b = space(to);
            size_t count = color_component_count(a), all = 1;
            bool finite = true, inside = true, cleaned = true;

            for (size_t i = 0; i < count; i++)
                all *= COUNT;
            for (size_t n = 0; n < all; n++) {
                double in[4] = {0}, clean[4] = {0}, out[4], out_clean[4];
                size_t rest = n;

                for (size_t i = 0; i < count; i++, rest /= COUNT) {
                    in[i] = values[rest % COUNT];
                    clean[i] = isnan(in[i]) ? 0 : in[i];
                }
                color_convert(a, in, b, out);
                color_convert(a, clean, b, out_clean);
                for (size_t i = 0; i < color_component_count(b); i++) {
                    finite = finite && isfinite(out[i]);
                    inside = inside && (b->extended || (out[i] >= 0 && out[i] <= 1));
                    cleaned = cleaned && out[i] == out_clean[i];
                }
            }
            CHECK(finite);
            CHECK(inside);
            CHECK(cleaned); // NaN is 0
        }
    for (int name = 0; name < COLOR_NAME_COUNT; name++) {
        bool finite = true;
        for (size_t i = 0; i < COUNT; i++)
            finite = finite && isfinite(color_decode(space(name), values[i])) &&
                     isfinite(color_encode(space(name), values[i]));
        CHECK(finite);
        CHECK(color_decode(space(name), NAN) == 0 && color_encode(space(name), NAN) == 0);
    }
}

static void check_copy(void)
{
    const double wild[3] = {-0.5, 0.3, 1.7};
    double out[3];

    color_convert(space(COLOR_SRGB), wild, space(COLOR_DEVICE_RGB), out);
    CHECK(out[0] == 0 && out[1] == 0.3 && out[2] == 1);
    color_convert(space(COLOR_EXTENDED_SRGB), wild, space(COLOR_EXTENDED_SRGB), out);
    CHECK(memcmp(out, wild, sizeof out) == 0);
    // Only the range differs: no rounding error.
    color_convert(space(COLOR_EXTENDED_SRGB), wild, space(COLOR_SRGB), out);
    CHECK(out[0] == 0 && out[1] == 0.3 && out[2] == 1);
    // In place.
    memcpy(out, wild, sizeof out);
    color_convert(space(COLOR_EXTENDED_SRGB), out, space(COLOR_EXTENDED_DISPLAY_P3), out);
    double apart[3];
    color_convert(space(COLOR_EXTENDED_SRGB), wild, space(COLOR_EXTENDED_DISPLAY_P3), apart);
    CHECK(memcmp(out, apart, sizeof out) == 0);
}

// How far v * 255 is from the middle between two bytes, where its rounding would turn on the last
// bit of pow().
static double margin(double v)
{
    double x = (v < 0 ? 0 : v > 1 ? 1 : v) * 255;
    return fabs(x - floor(x) - 0.5);
}

// 1e-10 of a byte step is over a hundred times what several wrong last bits of pow() add up to.
#define MARGIN 1e-10

static void check_bytes(void)
{
    for (int from = 0; from < COLOR_NAME_COUNT; from++)
        for (int to = 0; to < COLOR_NAME_COUNT; to++) {
            const struct color_space *a = space(from), *b = space(to);
            double least = 1;
            bool returns = true;

            if (a->model == COLOR_CMYK)
                continue; // pow() is not used into the device spaces
            for (int i = 0; i < 256; i++) {
                double v = i / 255.0;
                double in[4][3] = {{v, v, v}, {v, 0, 0}, {0, v, 0}, {0, 0, v}}, out[4], back[3];

                for (int k = 0; k < (a->model == COLOR_RGB ? 4 : 1); k++) {
                    color_convert(a, in[k], b, out);
                    for (size_t c = 0; c < color_component_count(b); c++)
                        least = fmin(least, margin(out[c]));
                }
                color_convert(a, in[0], b, out);
                color_convert(b, out, a, back);
                returns = returns && floor(back[0] * 255 + 0.5) == i;
            }
            CHECK(least > MARGIN);
            CHECK(returns);
        }
}

// The same margin over all 2^24 colours, not part of the suite because of its time.
static void check_every_color(void)
{
    static const int pairs[][2] = {{COLOR_SRGB, COLOR_DISPLAY_P3},
                                   {COLOR_DISPLAY_P3, COLOR_SRGB},
                                   {COLOR_SRGB, COLOR_GRAY_GAMMA_2_2},
                                   {COLOR_DISPLAY_P3, COLOR_GRAY_GAMMA_2_2}};

    for (size_t p = 0; p < sizeof pairs / sizeof pairs[0]; p++) {
        double least = 1;
        for (int n = 0; n < 1 << 24; n++) {
            double in[3] = {(n >> 16) / 255.0, (n >> 8 & 255) / 255.0, (n & 255) / 255.0}, out[3];
            color_convert(space(pairs[p][0]), in, space(pairs[p][1]), out);
            for (size_t c = 0; c < color_component_count(space(pairs[p][1])); c++)
                least = fmin(least, margin(out[c]));
        }
        printf("coregraphics_color: pair %zu: least distance from a rounding boundary %.3g\n", p,
               least);
        CHECK(least > MARGIN);
    }
}

int main(int argc, char **argv)
{
    check_matrices();
    check_table();
    check_same();
    check_curves();
    check_rgb();
    check_measured();
    check_neutral();
    check_gray();
    check_cmyk();
    check_total();
    check_copy();
    check_bytes();
    if (argc > 1 && strcmp(argv[1], "--all") == 0)
        check_every_color();
    printf("coregraphics_color: %lu checks, 0 failed\n", checks);
    return 0;
}
