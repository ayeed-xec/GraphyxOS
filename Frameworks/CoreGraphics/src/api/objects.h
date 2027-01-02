// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// What the objects of CoreGraphics hold, and what one file of api/ needs of another. Every
// object is a Core Foundation instance (ADR-892); its class is registered on first use.

#ifndef API_OBJECTS_H
#define API_OBJECTS_H

#include <CoreFoundation/CFRuntime.h>
#include <CoreFoundation/CoreFoundation.h>
#include <CoreGraphics/CoreGraphics.h>
#include <pthread.h>
#include <stdatomic.h>

#include "../color/color.h"
#include "../geometry/affine.h"
#include "../paint/ramp.h"
#include "../path/path.h"

// ---- making objects ----

// An instance of `size` bytes that begins with a CFRuntimeBase; the rest is zero. NULL without
// memory.
void *object_create(CFTypeID type, size_t size);

// Mixes a value into a hash; objects that compare equal hash the same bytes.
CFHashCode hash_double(CFHashCode hash, double value);

// Says on standard error, once for each `reported`, that a call was wrong and had no effect.
void report_misuse(atomic_flag *reported, const char *function, const char *problem);

#define REPORT_MISUSE(problem)                                                                     \
    do {                                                                                           \
        static atomic_flag reported = ATOMIC_FLAG_INIT;                                            \
        report_misuse(&reported, __func__, problem);                                               \
    } while (0)

// ---- geometry ----

static inline struct affine affine_from(CGAffineTransform t)
{
    return (struct affine){t.a, t.b, t.c, t.d, t.tx, t.ty};
}

static inline CGAffineTransform transform_from(struct affine m)
{
    return (CGAffineTransform){m.a, m.b, m.c, m.d, m.tx, m.ty};
}

static inline CGRect rect_from(struct box box)
{
    return CGRectMake(box.x0, box.y0, box.x1 - box.x0, box.y1 - box.y0);
}

// False when `m` cannot be inverted; `inverse` is then not written.
bool affine_invert(struct affine m, struct affine *inverse);

// ---- colour ----

enum { COLOR_MAX_COMPONENTS = 4 };

struct CGColorSpace {
    CFRuntimeBase base;
    enum color_name which;
    const struct color_space *space; // of a pattern space, that of `under`, or NULL
    bool is_pattern;
    CGColorSpaceRef under; // the base space of a pattern space, or NULL
};

struct CGColor {
    CFRuntimeBase base;
    CGColorSpaceRef space;
    CGPatternRef pattern; // retained; NULL unless the space is a pattern space
    size_t count;         // with alpha, which is the last one
    CGFloat components[];
};

// The one object of a space, not retained. NULL without memory.
CGColorSpaceRef color_space_shared(enum color_name which);

// The object of a space or an equal one. NULL is equal to nothing.
bool color_space_equal(CGColorSpaceRef a, CGColorSpaceRef b);
// True for NULL too: colours cannot be converted from and to such a space.
static inline bool color_space_is_pattern(CGColorSpaceRef space)
{
    return space == NULL || space->is_pattern;
}

// ---- patterns ----

struct CGPattern {
    CFRuntimeBase base;
    void *info;
    CGRect bounds; // no side is negative
    struct affine matrix;
    double x_step, y_step;
    CGPatternTiling tiling;
    bool colored;
    CGPatternCallbacks callbacks;
};

// True when colours of `space` can have this pattern: one with a base space is for stencils.
bool pattern_fits(const struct CGPattern *pattern, CGColorSpaceRef space);

// ---- gradients ----

// How far above white the colours of a gradient or a shading go: 1 for none, 0 for not known.
// Not measured: what macOS gives for one that was made without it, and which values it takes.
#define DEFAULT_HEADROOM 1.0f
bool headroom_is_valid(float headroom);

struct CGGradient {
    CFRuntimeBase base;
    CGColorSpaceRef space;
    float headroom;
    struct ramp_store ramps;
    size_t count, parts; // colours, and the numbers of each: its components and the alpha
    CGFloat values[];    // `count` places, in the order they were given, and then the colours
};

struct CGShading {
    CFRuntimeBase base;
    CGColorSpaceRef space;
    CGFunctionRef function;
    float headroom;
    struct ramp_store ramps;
    bool radial, before, after;
    struct point start, end;
    double start_radius, end_radius;
};

size_t function_outputs(CGFunctionRef function);
bool function_maps(CGFunctionRef function, size_t inputs, size_t outputs);
// Of a function with one input. `place`, 0 to 1, is a part of the domain's length and is limited
// to it, in single precision (coregraphics/gradient:function); without a domain it is given as it
// is. `out` is limited to the range; what the program's code does not write is 0.
void function_evaluate(CGFunctionRef function, CGFloat place, CGFloat *out);

// ---- pixels ----

// A pixel format in the words of a description: "<alpha> | <byte order> | <packing>".
struct format_names {
    const char *alpha, *order, *packing;
};
struct format_names format_names_of(CGBitmapInfo info);

// CGImageCreate, which also makes what that refuses: a mask, without `space`, and an image of alpha
// alone.
CGImageRef image_create(size_t width, size_t height, size_t bits_per_component,
                        size_t bits_per_pixel, size_t bytes_per_row, CGColorSpaceRef space,
                        CGBitmapInfo info, CGDataProviderRef provider, const CGFloat *decode,
                        bool should_interpolate, CGColorRenderingIntent intent);

// ---- paths ----

struct CGPath {
    CFRuntimeBase base;
    struct path path;
    bool mutable;
    // The box of the curves of an immutable path: 0 not known, 1 being written, 2 known.
    _Atomic(int) box_state;
    CGRect box;
};

// What path_flatten gets when a curve is drawn, in pixels. Every measured circle fits 0.0625 to
// 0.0675 (coregraphics/fill:circle).
#define DRAW_TOLERANCE 0.0625

// The engine's names for a cap and a join; what is none of them counts as the default.
static inline enum stroke_cap stroke_cap_from(CGLineCap cap)
{
    return cap == kCGLineCapRound    ? STROKE_CAP_ROUND
           : cap == kCGLineCapSquare ? STROKE_CAP_SQUARE
                                     : STROKE_CAP_BUTT;
}

static inline enum stroke_join stroke_join_from(CGLineJoin join)
{
    return join == kCGLineJoinRound   ? STROKE_JOIN_ROUND
           : join == kCGLineJoinBevel ? STROKE_JOIN_BEVEL
                                      : STROKE_JOIN_MITER;
}

// An object that takes over `path`, which is empty afterwards. On failure `path` is destroyed.
struct CGPath *path_object_create(struct path *path, bool mutable);

// ---- data ----

// The bytes of a provider, for as long as the caller needs them. They are the provider's own
// when it has them in memory, and a copy otherwise.
struct provider_bytes {
    const uint8_t *bytes;
    size_t size;
    CFDataRef copy;       // the copy, or NULL
    const void *borrowed; // what the provider lent, or NULL
};

// True when the provider says how many bytes it has without being read.
bool provider_size_known(CGDataProviderRef provider, size_t *size);

bool provider_bytes_get(CGDataProviderRef provider, struct provider_bytes *bytes);
void provider_bytes_release(CGDataProviderRef provider, struct provider_bytes *bytes);

// `size` bytes of `parent` from `offset` on, without copying them.
CGDataProviderRef provider_create_part(CGDataProviderRef parent, size_t offset, size_t size);

// Hands bytes to a consumer; false when it took fewer.
bool consumer_put(CGDataConsumerRef consumer, const void *bytes, size_t size);

#endif
