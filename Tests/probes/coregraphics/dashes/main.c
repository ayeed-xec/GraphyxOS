// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Asks what the bitmap renderer paints for one stroke with very many dashes, and how long it
// takes: 10^5, 10^6 and 10^7 of them. It draws into memory only. Every case has a process of its
// own and 20 seconds; one that needs more prints "out-of-time", and the larger counts of the same
// shape are left out. The times differ from run to run, the pictures do not.

#include <time.h>

#include "../cg.h"

#define SIDE 1024
#define SECONDS 20
#define LEFT 12
#define LENGTH 1000
#define ROW 512 // the middle of the straight lines, between two rows

enum shape {
    FINE,       // all dashes on a line of 1000 pixels: each is far below a pixel
    FINE_ROUND, // the same with round caps
    FOLDED,     // dashes and gaps of a pixel, on a line that goes to and fro in the picture
    LONG,       // dashes and gaps of 4 pixels, on a straight line that leaves the picture
    COPY,       // the dashes of FINE as a path, without drawing
    SHAPES,
};

static const char *const shape_names[SHAPES] = {"fine", "fine-round", "folded", "long", "copy"};

static uint64_t now(void)
{
    return clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
}

static void count_dashes(void *info, const CGPathElement *element)
{
    size_t *counts = info;

    counts[0] += element->type == kCGPathElementMoveToPoint;
    counts[1]++;
}

// A line that gets about `count` dashes, each as long as the gap after it.
static CGMutablePathRef line_for(enum shape shape, int count, CGFloat *dash)
{
    CGMutablePathRef path = CGPathCreateMutable();
    CGFloat x = LEFT;

    must(path != NULL, "path");
    CGPathMoveToPoint(path, NULL, x, shape == FOLDED ? LEFT + 0.5 : ROW);
    if (shape == LONG) {
        *dash = 4;
        CGPathAddLineToPoint(path, NULL, x + 8.0 * count, ROW);
    }
    else if (shape == FOLDED) {
        // One pass is LENGTH across and 1 to the next row: down to the last row and up again.
        const int passes = (int)(2.0 * count / (LENGTH + 1));
        int row = 0, step = 1;

        *dash = 1;
        for (int i = 0; i < passes; i++) {
            x = x > LEFT ? LEFT : LEFT + LENGTH;
            CGPathAddLineToPoint(path, NULL, x, LEFT + 0.5 + row);
            if (row + step < 0 || row + step >= LENGTH)
                step = -step;
            row += step;
            CGPathAddLineToPoint(path, NULL, x, LEFT + 0.5 + row);
        }
    }
    else {
        *dash = LENGTH / (2.0 * count);
        CGPathAddLineToPoint(path, NULL, LEFT + LENGTH, ROW);
    }
    return path;
}

static void copy(enum shape shape, int count)
{
    CGFloat dash[2];
    CGPathRef line = line_for(shape, count, dash), dashes;
    size_t counts[2] = {0, 0};
    char width[32];
    uint64_t start, taken;

    dash[1] = dash[0];
    start = now();
    dashes = CGPathCreateCopyByDashingPath(line, NULL, 0, dash, 2);
    taken = now() - start;
    must(dashes != NULL, "dashed copy");
    CGPathApply(dashes, counts, count_dashes);
    probe_note("copy", "case=%s-%d ns=%llu dashes=%zu elements=%zu right-end=%s",
               shape_names[shape], count, (unsigned long long)taken, counts[0], counts[1],
               cg_num(width, CGRectGetMaxX(CGPathGetBoundingBox(dashes))));
    CGPathRelease(dashes);
    CGPathRelease(line);
}

static void draw(enum shape shape, int count)
{
    static const size_t columns[3] = {LEFT - 4, SIDE / 2, LEFT + LENGTH - 12};
    struct cg_canvas canvas = cg_canvas_make(SIDE, SIDE, 1, NULL, kCGImageAlphaOnly);
    CGFloat dash[2];
    CGPathRef line = line_for(shape, count, dash);
    unsigned long long sum = 0, covered = 0;
    uint32_t order = 1;
    uint64_t start, taken;
    char hex[3][33];

    must(canvas.context != NULL, "alpha-only context");
    dash[1] = dash[0];
    CGContextSetLineWidth(canvas.context, shape == FOLDED ? 1 : 4);
    CGContextSetLineCap(canvas.context, shape == FINE_ROUND ? kCGLineCapRound : kCGLineCapButt);
    CGContextSetLineDash(canvas.context, 0, dash, 2);
    CGContextAddPath(canvas.context, line);
    start = now();
    CGContextStrokePath(canvas.context);
    taken = now() - start;

    for (size_t i = 0; i < (size_t)SIDE * SIDE; i++) {
        sum += canvas.bytes[i];
        covered += canvas.bytes[i] != 0;
        order = order * 31 + canvas.bytes[i];
    }
    // Sixteen pixels of a row that the line covers: at its start, in the middle, at its end.
    for (int i = 0; i < 3; i++)
        cg_hex(hex[i], canvas.bytes + (size_t)ROW * SIDE + columns[i], 16);
    probe_note("stroke",
               "case=%s-%d ns=%llu covered=%llu sum=%llu checksum=%u start=%s middle=%s end=%s",
               shape_names[shape], count, (unsigned long long)taken, covered, sum, (unsigned)order,
               hex[0], hex[1], hex[2]);
    CGPathRelease(line);
    cg_canvas_free(&canvas);
}

// False when the time ran out.
static bool ask(enum shape shape, int count)
{
    const char *check = shape == COPY ? "copy" : "stroke";
    int status = 0;
    pid_t process;

    fflush(stdout);
    process = fork();
    must(process >= 0, "fork");
    if (process == 0) {
        quiet_signals();
        signal(SIGALRM, SIG_DFL);
        alarm(SECONDS);
        if (shape == COPY)
            copy(shape, count);
        else
            draw(shape, count);
        fflush(stdout);
        _exit(0);
    }
    must(waitpid(process, &status, 0) == process, "waitpid");
    if (signal_of(status) == SIGALRM) {
        probe_note(check, "case=%s-%d out-of-time seconds=%d", shape_names[shape], count, SECONDS);
        return false;
    }
    if (signal_of(status) != 0)
        probe_note(check, "case=%s-%d signal=%d", shape_names[shape], count, signal_of(status));
    return true;
}

int main(int argc, char **argv)
{
    static const int counts[3] = {100000, 1000000, 10000000};

    probe_enter(argc, argv);
    alarm(0); // each case has its own
    for (int shape = 0; shape < SHAPES; shape++) {
        for (int i = 0; i < 3; i++) {
            // A copy keeps its dashes: of the largest count they would take a gigabyte.
            if (shape == COPY && i == 2)
                break;
            if (!ask((enum shape)shape, counts[i]))
                break;
        }
    }
    return 0;
}
