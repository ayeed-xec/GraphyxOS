// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Fuzzer for the path module: a path is built by random calls with extreme values, then read
// by every reader. It checks what holds for every input; the sanitizers check the rest.

#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "path/path.h"

#define REQUIRE(cond)                                                                              \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                        \
            abort();                                                                               \
        }                                                                                          \
    } while (0)

struct input {
    const uint8_t *data;
    size_t size;
};

static unsigned next(struct input *in)
{
    if (in->size == 0)
        return 0;
    in->size--;
    return *in->data++;
}

static double next_double(struct input *in)
{
    static const double special[16] = {0,     -0.0,     1,         -1,    1e-300,  5e-324,
                                       1e100, -1e100,   1e154,     1e300, 1.7e308, -1.7e308,
                                       NAN,   INFINITY, -INFINITY, 1e-9};
    unsigned kind = next(in);
    if (kind < 32)
        return special[kind % 16];
    if (kind < 40) {
        uint64_t bits = 0;
        for (int i = 0; i < 8; i++)
            bits = bits << 8 | next(in);
        double v;
        memcpy(&v, &bits, sizeof v);
        return v;
    }
    // Mostly small numbers, whole ones among them, so that points and edges coincide.
    double v = (double)next(in) - 128;
    return kind < 140 ? v / 8 : v + (kind - 140) / 256.0;
}

struct counter {
    long calls, lines, most;
    bool finite;
    bool open; // there was a move; a line may also follow a close
};

static bool count(struct counter *c, struct point p)
{
    c->finite = c->finite && isfinite(p.x) && isfinite(p.y);
    return ++c->calls < c->most;
}

static bool count_move(void *context, struct point p)
{
    struct counter *c = context;
    c->open = true;
    return count(c, p);
}

static bool count_line(void *context, struct point p)
{
    struct counter *c = context;
    REQUIRE(c->open);
    c->lines++;
    return count(c, p);
}

static bool count_cubic(void *context, struct point c1, struct point c2, struct point p)
{
    struct counter *c = context;
    REQUIRE(c->open);
    c->finite = c->finite && isfinite(c1.x) && isfinite(c1.y) && isfinite(c2.x) && isfinite(c2.y);
    return count(c, p);
}

static bool count_close(void *context)
{
    struct counter *c = context;
    return ++c->calls < c->most;
}

static struct path_sink sink_of(struct counter *c, long most, bool cubics)
{
    *c = (struct counter){.most = most, .finite = true};
    return (struct path_sink){c, count_move, count_line, cubics ? count_cubic : NULL, count_close};
}

// The path holds a rounded rectangle, whose box is that of the rectangle and not of its points.
static bool rounded;

static void build(struct path *p, struct input *in)
{
    rounded = false;
    for (int calls = 0; calls < 24 && in->size > 0; calls++) {
        unsigned op = next(in);
        struct affine m = affine_identity;
        if (op >= 200)
            m = (struct affine){next_double(in), next_double(in), next_double(in),
                                next_double(in), next_double(in), next_double(in)};
        const struct affine *map = op >= 128 ? &m : NULL;
        double v[6];
        for (size_t i = 0; i < 6; i++)
            v[i] = op % 16 == 5 ? 0 : next_double(in);
        bool added = true;
        switch (op % 16) {
        case 0:
            added = path_move(p, map, v[0], v[1]);
            break;
        case 1:
        case 2:
            added = path_line(p, map, v[0], v[1]);
            break;
        case 3:
            added = path_quad(p, map, v[0], v[1], v[2], v[3]);
            break;
        case 4:
        case 14:
        case 15:
            added = path_cubic(p, map, v[0], v[1], v[2], v[3], v[4], v[5]);
            break;
        case 5:
            added = path_close(p);
            break;
        case 6:
            added = path_rect(p, map, v[0], v[1], v[2], v[3]);
            break;
        case 7:
            added = path_ellipse(p, map, v[0], v[1], v[2], v[3]);
            break;
        case 8:
            rounded = true;
            added = path_round_rect(p, map, v[0], v[1], v[2], v[3], v[4], v[5]);
            break;
        case 9:
            added = path_arc(p, map, v[0], v[1], v[2], v[3], v[4], v[5] > 0);
            break;
        case 10:
            added = path_relative_arc(p, map, v[0], v[1], v[2], v[3], v[4]);
            break;
        case 11:
            added = path_arc_to(p, map, v[0], v[1], v[2], v[3], v[4]);
            break;
        case 12:
            if (p->element_count < 100)
                added = path_append(p, map, p);
            break;
        default:
            added = path_copy(p, p, map);
            break;
        }
        REQUIRE(added);
    }
}

static void read(const struct path *p, struct input *in)
{
    size_t points = 0, curves = 0;
    bool finite = true;
    REQUIRE(p->element_count == 0 || p->elements[0] == PATH_MOVE);
    REQUIRE(p->has_current == (p->element_count > 0));
    for (size_t i = 0; i < p->element_count; i++) {
        REQUIRE(p->elements[i] <= PATH_CLOSE);
        points += path_element_points[p->elements[i]];
        curves += p->elements[i] == PATH_QUAD || p->elements[i] == PATH_CUBIC;
        if (i > 0 && p->elements[i - 1] == PATH_MOVE)
            REQUIRE(p->elements[i] != PATH_MOVE);
    }
    REQUIRE(points == p->point_count);
    for (size_t i = 0; i < points; i++)
        finite = finite && isfinite(p->points[i].x) && isfinite(p->points[i].y);

    struct path copy;
    path_init(&copy);
    REQUIRE(path_copy(&copy, p, NULL) && path_equal(p, &copy));
    path_destroy(&copy);

    struct box all, tight, rect;
    bool any = path_control_box(p, &all);
    if (path_tight_box(p, &tight)) {
        // Without a number in any end point the minimum is infinite and the maximum its negative.
        // Without one in x alone, or y, that range is 0 to 0.
        bool number_x = false, number_y = false;
        for (size_t i = 0, k = 0; i < p->element_count; i++) {
            k += path_element_points[p->elements[i]];
            if (p->elements[i] != PATH_CLOSE) {
                number_x = number_x || !isnan(p->points[k - 1].x);
                number_y = number_y || !isnan(p->points[k - 1].y);
            }
        }
        REQUIRE(any);
        if (number_x || number_y)
            REQUIRE(tight.x0 <= tight.x1 && tight.y0 <= tight.y1);
        else
            REQUIRE(tight.x0 == INFINITY && tight.y0 == INFINITY && tight.x1 == -INFINITY &&
                    tight.y1 == -INFINITY);
        if (number_x)
            REQUIRE(all.x0 <= tight.x0 && all.x1 >= tight.x1);
        else if (number_y)
            REQUIRE(tight.x0 == 0 && tight.x1 == 0);
        if (number_y)
            REQUIRE(all.y0 <= tight.y0 && all.y1 >= tight.y1);
        else if (number_x)
            REQUIRE(tight.y0 == 0 && tight.y1 == 0);
    }
    if (path_is_rect(p, &rect))
        REQUIRE(!(rect.x0 > rect.x1) && !(rect.y0 > rect.y1));
    // The box that is kept up to date is the box of the points; a move at the end has no part in
    // it until the next element comes.
    struct box seen = {INFINITY, INFINITY, -INFINITY, -INFINITY};
    size_t last = points;
    if (p->element_count > 0 && p->elements[p->element_count - 1] == PATH_MOVE)
        last--;
    for (size_t i = 0; i < last; i++) {
        struct point q = p->points[i];
        seen.x0 = q.x < seen.x0 ? q.x : seen.x0;
        seen.y0 = q.y < seen.y0 ? q.y : seen.y0;
        seen.x1 = q.x > seen.x1 ? q.x : seen.x1;
        seen.y1 = q.y > seen.y1 ? q.y : seen.y1;
    }
    REQUIRE(rounded || (seen.x0 == p->box.x0 && seen.y0 == p->box.y0));
    REQUIRE(rounded || (seen.x1 == p->box.x1 && seen.y1 == p->box.y1));

    struct point at = {next_double(in), next_double(in)};
    int winding = path_winding(p, NULL, at);
    // Outside the kept box is not enough: that of a rounded rectangle is the rectangle, and
    // rounding puts points of one with sides near 1e289 far outside it.
    bool outside = at.x < all.x0 || at.x > all.x1 || at.y < all.y0 || at.y > all.y1;
    if (any && finite && outside &&
        (at.x < seen.x0 || at.x > seen.x1 || at.y < seen.y0 || at.y > seen.y1))
        REQUIRE(winding == 0);
    if (points > 0)
        path_winding(p, NULL, p->points[next(in) % points]);

    struct affine m = {next_double(in), next_double(in), next_double(in),
                       next_double(in), next_double(in), next_double(in)};
    const struct affine *map = next(in) % 2 ? &m : NULL;
    double tolerance = next_double(in);
    struct counter c;
    struct path_sink sink = sink_of(&c, 1L << 40, false);
    REQUIRE(path_flatten(p, NULL, tolerance, &sink));
    REQUIRE((size_t)c.lines <= curves * PATH_MAX_SEGMENTS + p->element_count);
    REQUIRE(!finite || c.finite);
    sink = sink_of(&c, 1L << 40, false);
    REQUIRE(path_flatten_evenly(p, tolerance, &sink));
    REQUIRE((size_t)c.lines <= curves * PATH_MAX_SEGMENTS + p->element_count);
    REQUIRE(!finite || c.finite);
    sink = sink_of(&c, 20000, false);
    path_flatten(p, map, tolerance, &sink);

    double dash[4];
    size_t count = next(in) % 5;
    for (size_t i = 0; i < 4; i++)
        dash[i] = next_double(in);
    struct stroke_style style = {.width = next_double(in),
                                 .cap = (enum stroke_cap)(next(in) % 3),
                                 .join = (enum stroke_join)(next(in) % 3),
                                 .miter_limit = next_double(in),
                                 .dash = dash,
                                 .dash_count = count,
                                 .dash_phase = next_double(in)};
    sink = sink_of(&c, 1 + 80 * (long)next(in), next(in) % 2);
    bool sent = path_stroke(p, &style, map, tolerance, &sink);
    REQUIRE(sent == (c.calls < c.most));
    // Without a matrix nothing but the width can take the outline far from the path.
    REQUIRE(map || !(fabs(style.width) <= 1e100) || c.finite);
    // A pattern for the path's size: the dashes stay few enough for a fuzzer.
    double size = any ? (all.x1 - all.x0) + (all.y1 - all.y0) : 0;
    for (size_t i = 0; i < count; i++)
        dash[i] = fabs(dash[i]) < size / 100 ? size / 100 + fabs(dash[i]) : dash[i];
    struct path dashes;
    path_init(&dashes);
    if (isfinite(size))
        REQUIRE(path_dash(&dashes, p, dash, count, style.dash_phase, map));
    path_destroy(&dashes);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    struct input in = {data, size};
    struct path p;
    // The readers' choices come first: a short input still reaches them.
    struct input reading = {data, size < 64 ? size : 64};
    in.data += reading.size;
    in.size -= reading.size;
    path_init(&p);
    build(&p, &in);
    read(&p, &reading);
    path_destroy(&p);
    return 0;
}

#ifdef FUZZ_STANDALONE
// Without libFuzzer: random inputs, always the same ones. With the sanitizers it takes minutes.
int main(int argc, char **argv)
{
    uint64_t state = 0x123456789ABCDEF0ULL;
    uint8_t buf[320];
    long runs = argc > 1 ? atol(argv[1]) : 30000;

    for (long run = 0; run < runs; run++) {
        for (size_t i = 0; i < sizeof buf; i++) {
            state ^= state << 13;
            state ^= state >> 7;
            state ^= state << 17;
            buf[i] = (uint8_t)(state >> 24);
        }
        LLVMFuzzerTestOneInput(buf, 64 + (size_t)(state >> 32) % (sizeof buf - 64));
    }
    printf("coregraphics_path: standalone fuzzer done\n");
    return 0;
}
#endif
