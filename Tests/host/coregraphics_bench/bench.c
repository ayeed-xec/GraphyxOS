// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The scenes of Tests/probes/coregraphics/speed, which time macOS's renderer, drawn by ours: the
// same source, so the same shapes and the same checksums' meaning (ADR-902). This file stands in
// for the probes' headers, which need a Mac.

#include <CoreFoundation/CoreFoundation.h>
#include <CoreGraphics/CoreGraphics.h>
#include <math.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define COREGRAPHICS_CG_H // what the scenes need of ../cg.h is below
#define SPEED_WITHOUT_LATER_PHASES

static void must(bool condition, const char *what)
{
    if (!condition) {
        fprintf(stderr, "coregraphics_bench: %s failed\n", what);
        exit(1);
    }
}

static void probe_enter(int argc, char **argv)
{
    (void)argc;
    (void)argv;
}

__attribute__((format(printf, 2, 3))) static void probe_note(const char *check, const char *format,
                                                             ...)
{
    va_list arguments;

    printf("%s ", check);
    va_start(arguments, format);
    vprintf(format, arguments);
    va_end(arguments);
    putchar('\n');
}

#ifndef __APPLE__
#define CLOCK_UPTIME_RAW CLOCK_MONOTONIC_RAW

static uint64_t clock_gettime_nsec_np(clockid_t clock)
{
    struct timespec now;

    clock_gettime(clock, &now);
    return (uint64_t)now.tv_sec * 1000000000u + (uint64_t)now.tv_nsec;
}
#endif

struct cg_canvas {
    CGContextRef context;
    uint8_t *bytes;
    size_t width, height, row, pixel;
};

static struct cg_canvas cg_canvas_make(size_t width, size_t height, size_t pixel,
                                       CGColorSpaceRef space, uint32_t info)
{
    struct cg_canvas canvas = {NULL, NULL, width, height, width * pixel, pixel};

    canvas.bytes = calloc(height, canvas.row);
    must(canvas.bytes != NULL, "calloc canvas");
    canvas.context = CGBitmapContextCreate(canvas.bytes, width, height, 8, canvas.row, space, info);
    return canvas;
}

static void cg_canvas_clear(struct cg_canvas *canvas)
{
    memset(canvas->bytes, 0, canvas->height * canvas->row);
}

static void cg_canvas_free(struct cg_canvas *canvas)
{
    CGContextRelease(canvas->context);
    free(canvas->bytes);
}

#include "../../probes/coregraphics/speed/main.c"
