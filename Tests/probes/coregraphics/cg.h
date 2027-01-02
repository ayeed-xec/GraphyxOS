// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Shared by the coregraphics probes. They draw only into memory they made themselves:
// no window is opened, the screen is never read and no permission is asked for.

#ifndef COREGRAPHICS_CG_H
#define COREGRAPHICS_CG_H

#include <CoreFoundation/CoreFoundation.h>
#include <CoreGraphics/CoreGraphics.h>
#include <float.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>

#include "../probe.h"

// run.sh links nothing for a main.c probe, so the object file names what it needs.
__asm__(".linker_option \"-framework\", \"CoreGraphics\"");
__asm__(".linker_option \"-framework\", \"CoreFoundation\"");

// cg_num writes one double so that it reads back to the same bits: "nan", "inf",
// "-inf", "-0", or 17 significant digits. `text` has room for 32 characters.
static inline const char *cg_num(char text[32], double value)
{
    if (isnan(value))
        snprintf(text, 32, "nan");
    else if (isinf(value))
        snprintf(text, 32, value < 0 ? "-inf" : "inf");
    else if (value == 0 && signbit(value))
        snprintf(text, 32, "-0");
    else
        snprintf(text, 32, "%.17g", value);
    return text;
}

// The texts of a point, a size, a rectangle and a transform, as "x,y", "w,h",
// "x,y,w,h" and "a,b,c,d,tx,ty". Each `text` has room for 256 characters.
static inline const char *cg_point(char text[256], CGPoint p)
{
    char x[32], y[32];
    snprintf(text, 256, "%s,%s", cg_num(x, p.x), cg_num(y, p.y));
    return text;
}

static inline const char *cg_size(char text[256], CGSize s)
{
    char w[32], h[32];
    snprintf(text, 256, "%s,%s", cg_num(w, s.width), cg_num(h, s.height));
    return text;
}

static inline const char *cg_rect(char text[256], CGRect r)
{
    char x[32], y[32], w[32], h[32];
    snprintf(text, 256, "%s,%s,%s,%s", cg_num(x, r.origin.x), cg_num(y, r.origin.y),
             cg_num(w, r.size.width), cg_num(h, r.size.height));
    return text;
}

static inline const char *cg_transform(char text[256], CGAffineTransform t)
{
    char a[32], b[32], c[32], d[32], tx[32], ty[32];
    snprintf(text, 256, "%s,%s,%s,%s,%s,%s", cg_num(a, t.a), cg_num(b, t.b), cg_num(c, t.c),
             cg_num(d, t.d), cg_num(tx, t.tx), cg_num(ty, t.ty));
    return text;
}

// cg_hex writes `count` bytes as lower-case hexadecimal digits into `text`, which has
// room for 2 * count + 1 characters.
static inline const char *cg_hex(char *text, const uint8_t *bytes, size_t count)
{
    static const char digits[] = "0123456789abcdef";
    for (size_t i = 0; i < count; i++) {
        text[2 * i] = digits[bytes[i] >> 4];
        text[2 * i + 1] = digits[bytes[i] & 15];
    }
    text[2 * count] = '\0';
    return text;
}

// cg_string writes a CFString as UTF-8, or "(null)". `text` has room for `size` bytes.
static inline const char *cg_string(char *text, size_t size, CFStringRef string)
{
    if (string == NULL || !CFStringGetCString(string, text, (CFIndex)size, kCFStringEncodingUTF8))
        snprintf(text, size, "(null)");
    return text;
}

// A bitmap that a probe draws into and reads back. Memory row 0 is the top row, which
// is the row with the largest y of the context's own coordinates.
struct cg_canvas {
    CGContextRef context;
    uint8_t *bytes;
    size_t width, height, row, pixel;
};

static inline struct cg_canvas cg_canvas_make(size_t width, size_t height, size_t pixel,
                                              CGColorSpaceRef space, uint32_t info)
{
    struct cg_canvas canvas = {NULL, NULL, width, height, width * pixel, pixel};
    canvas.bytes = calloc(height, canvas.row);
    must(canvas.bytes != NULL, "calloc canvas");
    canvas.context = CGBitmapContextCreate(canvas.bytes, width, height, 8, canvas.row, space, info);
    return canvas;
}

// One byte a pixel, coverage alone: what is stored is the alpha that was drawn.
static inline struct cg_canvas cg_canvas_alpha(size_t width, size_t height)
{
    struct cg_canvas canvas = cg_canvas_make(width, height, 1, NULL, kCGImageAlphaOnly);
    must(canvas.context != NULL, "alpha-only context");
    return canvas;
}

// Four bytes a pixel in memory order R, G, B, A, premultiplied, in sRGB.
static inline struct cg_canvas cg_canvas_rgba(size_t width, size_t height)
{
    CGColorSpaceRef space = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    must(space != NULL, "sRGB");
    struct cg_canvas canvas =
        cg_canvas_make(width, height, 4, space,
                       (uint32_t)kCGImageAlphaPremultipliedLast | kCGBitmapByteOrder32Big);
    CGColorSpaceRelease(space);
    must(canvas.context != NULL, "rgba context");
    return canvas;
}

static inline void cg_canvas_clear(struct cg_canvas *canvas)
{
    memset(canvas->bytes, 0, canvas->height * canvas->row);
}

static inline void cg_canvas_free(struct cg_canvas *canvas)
{
    CGContextRelease(canvas->context);
    free(canvas->bytes);
    canvas->context = NULL;
    canvas->bytes = NULL;
}

// cg_canvas_rows prints every row, top row first, as "<check> case=<name> row=<n>
// hex=<bytes>". A canvas is at most 64 pixels wide where this is used.
static inline void cg_canvas_rows(const char *check, const char *name,
                                  const struct cg_canvas *canvas)
{
    char *text = malloc(2 * canvas->row + 1);
    must(text != NULL, "malloc row text");
    for (size_t y = 0; y < canvas->height; y++)
        probe_note(check, "case=%s row=%zu hex=%s", name, y,
                   cg_hex(text, canvas->bytes + y * canvas->row, canvas->row));
    free(text);
}

// cg_child runs `body` in a child, so that a call which ends the process is recorded
// as "<check> case=<name> signal=<n>" and the probe goes on.
static inline void cg_child(const char *check, const char *name, void (*body)(void))
{
    int status = 0;
    fflush(stdout);
    pid_t process = fork();
    must(process >= 0, "fork");
    if (process == 0) {
        quiet_signals();
        alarm(10);
        body();
        fflush(stdout);
        _exit(0);
    }
    must(waitpid(process, &status, 0) == process, "waitpid");
    if (signal_of(status) != 0)
        probe_note(check, "case=%s signal=%d", name, signal_of(status));
}

#endif
