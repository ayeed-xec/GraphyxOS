// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The shape CoreText gives a glyph whose points are known (../testfont.h), and the
// pixels it makes of one. The path lines show whether quadratic curves stay quadratic,
// where each contour starts and how it closes, which way the y axis points, and whether
// a coordinate is exactly units * size / units-per-em or has been fitted to a grid. The
// render lines show whether a fractional pen position changes the pixels, under the
// context's default text settings and with each setting forced on and off.
//
// A rectangle is printed as x,y,width,height. A pixel box is min-x,min-y,max-x,max-y
// in bitmap coordinates: x from the left, y counted in rows from the first row of the
// buffer, which Core Graphics treats as the top.

#include "../../probe.h"

#include "../testfont.h"

#define COUNT(array) (sizeof(array) / sizeof((array)[0]))

enum { WIDTH = 64, HEIGHT = 32 };

static void release(CFTypeRef object)
{
    if (object != NULL)
        CFRelease(object);
}

struct text {
    char bytes[160];
};

static struct text rect_text(CGRect rect)
{
    struct text t;

    snprintf(t.bytes, sizeof(t.bytes), "%.17g,%.17g,%.17g,%.17g", (double)rect.origin.x,
             (double)rect.origin.y, (double)rect.size.width, (double)rect.size.height);
    return t;
}

// What one path line and its element lines have in common.
struct walk {
    const char *glyph, *matrix;
    unsigned em;
    double size;
    unsigned elements;
};

static void count_element(void *info, const CGPathElement *element)
{
    (void)element;
    ((struct walk *)info)->elements++;
}

// element: one path element in order, with its points.
static void print_element(void *info, const CGPathElement *element)
{
    struct walk *const walk = info;
    const char *type = "unknown";
    size_t points = 0, used = 0;
    char list[3 * 52 + 1];

    switch (element->type) {
    case kCGPathElementMoveToPoint:
        type = "move";
        points = 1;
        break;
    case kCGPathElementAddLineToPoint:
        type = "line";
        points = 1;
        break;
    case kCGPathElementAddQuadCurveToPoint:
        type = "quad";
        points = 2;
        break;
    case kCGPathElementAddCurveToPoint:
        type = "cubic";
        points = 3;
        break;
    case kCGPathElementCloseSubpath:
        type = "close";
        break;
    }
    list[0] = '\0';
    for (size_t i = 0; i < points; i++)
        used += (size_t)snprintf(list + used, sizeof(list) - used, "%s%.17g,%.17g", i ? ";" : "",
                                 (double)element->points[i].x, (double)element->points[i].y);
    probe_note("element", "upm=%u size=%.17g matrix=%s glyph=%s index=%u type=%s points=%s",
               walk->em, walk->size, walk->matrix, walk->glyph, walk->elements++, type,
               points ? list : "-");
}

// path, path-bounds, element: CTFontCreatePathForGlyph for one glyph, and the boxes
// Core Graphics and CoreText give for it.
static void report_path(CTFontRef font, struct walk walk, CGGlyph glyph,
                        const CGAffineTransform *matrix)
{
    CGRect rect = CGRectZero;
    CGPathRef path = CTFontCreatePathForGlyph(font, glyph, matrix);

    CTFontGetBoundingRectsForGlyphs(font, kCTFontOrientationDefault, &glyph, &rect, 1);
    if (path == NULL) {
        probe_note("path", "upm=%u size=%.17g matrix=%s glyph=%s id=%u result=null", walk.em,
                   walk.size, walk.matrix, walk.glyph, (unsigned)glyph);
        probe_note("path-bounds", "upm=%u size=%.17g matrix=%s glyph=%s bounding-rect=%s", walk.em,
                   walk.size, walk.matrix, walk.glyph, rect_text(rect).bytes);
        return;
    }
    walk.elements = 0;
    CGPathApply(path, &walk, count_element);
    probe_note("path",
               "upm=%u size=%.17g matrix=%s glyph=%s id=%u result=path empty=%d elements=%u",
               walk.em, walk.size, walk.matrix, walk.glyph, (unsigned)glyph,
               (int)CGPathIsEmpty(path), walk.elements);
    probe_note("path-bounds",
               "upm=%u size=%.17g matrix=%s glyph=%s bounding-rect=%s control-box=%s path-box=%s",
               walk.em, walk.size, walk.matrix, walk.glyph, rect_text(rect).bytes,
               rect_text(CGPathGetBoundingBox(path)).bytes,
               rect_text(CGPathGetPathBoundingBox(path)).bytes);
    walk.elements = 0;
    CGPathApply(path, &walk, print_element);
    release(path);
}

static void report_paths(void)
{
    static const unsigned ems[] = {1000, 2048};
    static const double sizes[] = {10.0, 11.5, 1000.0};
    static const struct {
        const char *name;
        CGGlyph glyph;
    } glyphs[] = {
        {"A", TESTFONT_GLYPH_A},
        {"o", TESTFONT_GLYPH_SMALL_O},
        {"space", TESTFONT_GLYPH_SPACE},
        {".notdef", TESTFONT_GLYPH_NOTDEF},
        {"acutecomb", TESTFONT_GLYPH_ACUTE},
        {"first-past-end", TESTFONT_GLYPH_COUNT},
        {"last-id", 0xFFFF},
    };
    const CGAffineTransform scaled = CGAffineTransformMake(2.0, 0.0, 0.0, 3.0, 10.0, 20.0);

    for (size_t e = 0; e < COUNT(ems); e++) {
        for (size_t s = 0; s < COUNT(sizes); s++) {
            struct testfont_options options;
            memset(&options, 0, sizeof(options));
            options.units_per_em = ems[e];
            CTFontRef font = testfont_font(&options, (CGFloat)sizes[s]);
            if (font == NULL) {
                probe_note("font", "status=refused upm=%u size=%.17g", ems[e], sizes[s]);
                continue;
            }
            for (size_t g = 0; g < COUNT(glyphs); g++) {
                struct walk walk = {glyphs[g].name, "none", ems[e], sizes[s], 0};
                report_path(font, walk, glyphs[g].glyph, NULL);
                walk.matrix = "scale-2-3-translate-10-20";
                report_path(font, walk, glyphs[g].glyph, &scaled);
            }
            release(font);
        }
    }
}

struct format {
    const char *name;
    size_t bytes;    // per pixel
    size_t channels; // that carry coverage
    uint32_t info;
};

struct setting {
    const char *name;
    void (*set)(CGContextRef, bool);
    bool value;
};

static uint64_t hash_of(const unsigned char *bytes, size_t length)
{
    uint64_t hash = 0xcbf29ce484222325ULL; // FNV-1a, 64 bits

    for (size_t i = 0; i < length; i++) {
        hash ^= bytes[i];
        hash *= 0x100000001b3ULL;
    }
    return hash;
}

// render, row: glyph A in white on a zeroed 64x32 bitmap. sums are the byte totals of
// each channel in memory order, the box covers every pixel with a non-zero coverage
// channel, and the hash is of the whole buffer.
static void report_render(CTFontRef font, const struct format *format,
                          const struct setting *setting, double x, double y, int rows)
{
    const size_t stride = WIDTH * format->bytes;
    unsigned char *const pixels = calloc(HEIGHT, stride);
    CGColorSpaceRef space =
        format->bytes == 1 ? CGColorSpaceCreateDeviceGray() : CGColorSpaceCreateDeviceRGB();
    CGContextRef context =
        pixels != NULL && space != NULL
            ? CGBitmapContextCreate(pixels, WIDTH, HEIGHT, 8, stride, space, format->info)
            : NULL;

    if (context == NULL) {
        probe_note("render", "format=%s setting=%s x=%.17g y=%.17g context=null", format->name,
                   setting->name, x, y);
        release(space);
        free(pixels);
        return;
    }
    const CGGlyph glyph = TESTFONT_GLYPH_A;
    const CGPoint position = CGPointMake((CGFloat)x, (CGFloat)y);
    if (setting->set != NULL)
        setting->set(context, setting->value);
    CGContextSetTextMatrix(context, CGAffineTransformIdentity);
    CGContextSetGrayFillColor(context, 1.0, 1.0);
    CTFontDrawGlyphs(font, &glyph, &position, 1, context);
    CGContextFlush(context);

    unsigned long sums[4] = {0, 0, 0, 0};
    int min_x = WIDTH, min_y = HEIGHT, max_x = -1, max_y = -1;
    for (int row = 0; row < HEIGHT; row++) {
        for (int column = 0; column < WIDTH; column++) {
            const unsigned char *const pixel =
                pixels + (size_t)row * stride + (size_t)column * format->bytes;
            int covered = 0;
            for (size_t c = 0; c < format->bytes; c++) {
                sums[c] += pixel[c];
                covered |= c < format->channels && pixel[c] != 0;
            }
            if (!covered)
                continue;
            min_x = column < min_x ? column : min_x;
            max_x = column > max_x ? column : max_x;
            min_y = row < min_y ? row : min_y;
            max_y = row > max_y ? row : max_y;
        }
    }
    char box[64] = "none";
    if (max_x >= 0)
        snprintf(box, sizeof(box), "%d,%d,%d,%d", min_x, min_y, max_x, max_y);
    probe_note("render",
               "format=%s setting=%s x=%.17g y=%.17g sums=%lu,%lu,%lu,%lu box=%s hash=%016llx",
               format->name, setting->name, x, y, sums[0], sums[1], sums[2], sums[3], box,
               (unsigned long long)hash_of(pixels, HEIGHT * stride));
    for (int row = 0; rows && row < HEIGHT; row++) {
        char hex[WIDTH * 4 * 2 + 1];
        for (size_t i = 0; i < stride; i++)
            snprintf(hex + 2 * i, 3, "%02x", pixels[(size_t)row * stride + i]);
        probe_note("row", "format=%s setting=%s x=%.17g y=%.17g row=%02d pixels=%s", format->name,
                   setting->name, x, y, row, hex);
    }
    release(context);
    release(space);
    free(pixels);
}

static void report_renders(void)
{
    static const struct format formats[] = {
        {"gray8", 1, 1, kCGImageAlphaNone},
        {"rgba8-premultiplied", 4, 4, kCGImageAlphaPremultipliedLast},
        {"rgbx8-opaque", 4, 3, kCGImageAlphaNoneSkipLast},
    };
    static const struct setting settings[] = {
        {"default", NULL, false},
        {"subpixel-position-off", CGContextSetShouldSubpixelPositionFonts, false},
        {"subpixel-position-on", CGContextSetShouldSubpixelPositionFonts, true},
        {"subpixel-quantize-off", CGContextSetShouldSubpixelQuantizeFonts, false},
        {"subpixel-quantize-on", CGContextSetShouldSubpixelQuantizeFonts, true},
        {"smooth-off", CGContextSetShouldSmoothFonts, false},
        {"smooth-on", CGContextSetShouldSmoothFonts, true},
        {"antialias-off", CGContextSetShouldAntialias, false},
        {"antialias-on", CGContextSetShouldAntialias, true},
    };
    static const double xs[] = {4.0, 4.25, 4.5, 4.75};
    static const double ys[] = {8.0, 8.5};
    CTFontRef font = testfont_font(NULL, 13.0);

    if (font == NULL) {
        probe_note("font", "status=refused upm=1000 size=13");
        return;
    }
    for (size_t f = 0; f < COUNT(formats); f++) {
        for (size_t s = 0; s < COUNT(settings); s++) {
            for (size_t y = 0; y < COUNT(ys); y++) {
                for (size_t x = 0; x < COUNT(xs); x++)
                    report_render(font, &formats[f], &settings[s], xs[x], ys[y],
                                  s == 0 && y == 0 && (x == 0 || x == 2));
            }
        }
    }
    release(font);
}

int main(int argc, char **argv)
{
    probe_enter(argc, argv);
    report_paths();
    report_renders();
    return 0;
}
