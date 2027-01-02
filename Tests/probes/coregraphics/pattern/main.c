// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// How does CGPattern become bytes?
//
// Apple's documentation says what the three tilings are for and not what they do to a pixel. Asked
// here: which patterns and pattern colours can be made, how often and with what context the code of
// a cell is called, in which space cells and phase lie, where a cell goes that is not on whole
// pixels, how each tiling treats steps that are not whole, what cells do that lie on each other,
// touch each other or are turned, and how alpha, blend mode, clip and colour take part. Contexts
// are sRGB with R, G, B, A in memory unless the case says otherwise. Every picture ends with the
// number of pixels that are not zero and the sum of all bytes; rows that are all zero, or the same
// as the row above, are not printed.

#include <ctype.h>

#include "../cg.h"

#define COUNT(a) (sizeof(a) / sizeof((a)[0]))

static const CGFloat opaque[1] = {1};

// Left out arguments. Variables, so that the compiler takes them for any header's nullability.
static const CGPatternCallbacks *no_callbacks;
static CGColorSpaceRef no_space;

// What the code of a cell draws and what it saw.
struct cell {
    void (*draw)(CGContextRef c, double width, double height);
    double width, height;
    const char *check, *name; // the calls are printed under these, when not NULL
    int calls, released;
};
static CGPatternRef itself_pattern;

static void cell_draw(void *info, CGContextRef c)
{
    struct cell *cell = info;
    char m[256], box[256];
    cell->calls++;
    if (cell->check != NULL && cell->calls <= 6)
        probe_note(cell->check, "case=%s call=%d ctm=%s clip=%s width=%zu height=%zu space=%d",
                   cell->name, cell->calls, cg_transform(m, CGContextGetCTM(c)),
                   cg_rect(box, CGContextGetClipBoundingBox(c)), CGBitmapContextGetWidth(c),
                   CGBitmapContextGetHeight(c),
                   (int)CGColorSpaceGetModel(CGBitmapContextGetColorSpace(c)));
    if (cell->draw != NULL)
        cell->draw(c, cell->width, cell->height);
}

static void cell_release(void *info)
{
    ((struct cell *)info)->released++;
}

static const CGPatternCallbacks callbacks = {0, cell_draw, cell_release};

// Red all over.
static void whole(CGContextRef c, double width, double height)
{
    CGContextSetRGBFillColor(c, 1, 0, 0, 1);
    CGContextFillRect(c, CGRectMake(0, 0, width, height));
}

// An L: a red column at the left and a green row at the bottom, one unit wide.
static void corner(CGContextRef c, double width, double height)
{
    CGContextSetRGBFillColor(c, 1, 0, 0, 1);
    CGContextFillRect(c, CGRectMake(0, 0, 1, height));
    CGContextSetRGBFillColor(c, 0, 1, 0, 1);
    CGContextFillRect(c, CGRectMake(1, 0, width - 1, 1));
}

// Half of the alpha on the left, all of it on the right.
static void halves(CGContextRef c, double width, double height)
{
    CGContextSetRGBFillColor(c, 1, 0, 0, 0.5);
    CGContextFillRect(c, CGRectMake(0, 0, width / 2, height));
    CGContextSetRGBFillColor(c, 0, 0, 1, 1);
    CGContextFillRect(c, CGRectMake(width / 2, 0, width / 2, height));
}

__attribute__((format(printf, 3, 4))) static void
print(const char *check, const struct cg_canvas *c, const char *fmt, ...)
{
    char name[160], text[2 * 4 * 64 + 1];
    unsigned pixels = 0;
    unsigned long sum = 0;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(name, sizeof(name), fmt, ap);
    va_end(ap);
    must(c->row <= 4 * 64, "a canvas of at most 64 pixels");
    for (size_t y = 0; y < c->height; y++) {
        const uint8_t *row = c->bytes + y * c->row;
        unsigned long here = 0;
        for (size_t x = 0; x < c->width; x++) {
            unsigned long pixel = 0;
            for (size_t i = 0; i < c->pixel; i++)
                pixel += row[x * c->pixel + i];
            pixels += pixel != 0;
            here += pixel;
        }
        sum += here;
        if (here != 0 && (y == 0 || memcmp(row, row - c->row, c->row) != 0))
            probe_note(check, "case=%s row=%zu hex=%s", name, y, cg_hex(text, row, c->row));
    }
    probe_note(check, "case=%s pixels=%u sum=%lu", name, pixels, sum);
}

static CGPatternRef make(struct cell *cell, CGAffineTransform m, double x, double y,
                         CGPatternTiling tiling, bool colored)
{
    CGPatternRef pattern = CGPatternCreate(cell, CGRectMake(0, 0, cell->width, cell->height), m, x,
                                           y, tiling, colored, &callbacks);
    must(pattern != NULL, "pattern");
    return pattern;
}

static void use(CGContextRef c, CGPatternRef pattern, const CGFloat *alpha)
{
    CGColorSpaceRef space = CGColorSpaceCreatePattern(no_space);
    must(space != NULL, "pattern space");
    CGContextSetFillColorSpace(c, space);
    CGContextSetStrokeColorSpace(c, space);
    CGContextSetFillPattern(c, pattern, alpha);
    CGContextSetStrokePattern(c, pattern, alpha);
    CGColorSpaceRelease(space);
}

static void fill_all(const struct cg_canvas *c)
{
    CGContextFillRect(c->context, CGRectMake(-1000, -1000, 2000, 2000));
}

// ---- objects ----

static void create(void)
{
    static const struct {
        const char *name;
        CGRect bounds;
        double x, y;
        int tiling;
    } cases[] = {
        {"usual", {{0, 0}, {4, 4}}, 4, 4, 0},
        {"step-0", {{0, 0}, {4, 4}}, 0, 4, 0},
        {"step-negative", {{0, 0}, {4, 4}}, -4, 4, 0},
        {"step-nan", {{0, 0}, {4, 4}}, NAN, 4, 0},
        {"step-inf", {{0, 0}, {4, 4}}, INFINITY, 4, 0},
        {"bounds-empty", {{0, 0}, {0, 0}}, 4, 4, 0},
        {"bounds-negative", {{4, 4}, {-4, -4}}, 4, 4, 0},
        {"bounds-nan", {{NAN, 0}, {4, 4}}, 4, 4, 0},
        {"tiling-3", {{0, 0}, {4, 4}}, 4, 4, 3},
        {"tiling-minus-1", {{0, 0}, {4, 4}}, 4, 4, -1},
    };
    for (size_t i = 0; i < COUNT(cases); i++) {
        struct cell cell = {whole, 4, 4, NULL, NULL, 0, 0};
        struct cg_canvas c = cg_canvas_rgba(12, 4);
        CGPatternRef pattern =
            CGPatternCreate(&cell, cases[i].bounds, CGAffineTransformIdentity, cases[i].x,
                            cases[i].y, (CGPatternTiling)cases[i].tiling, true, &callbacks);
        probe_note("create", "case=%s made=%d released=%d", cases[i].name, pattern != NULL,
                   cell.released);
        if (pattern != NULL) {
            use(c.context, pattern, opaque);
            fill_all(&c);
            print("create", &c, "%s", cases[i].name);
        }
        CGPatternRelease(pattern);
        cg_canvas_free(&c);
        probe_note("create", "case=%s calls=%d released-at-end=%d", cases[i].name, cell.calls,
                   cell.released);
    }
}

static void create_no_callbacks(void)
{
    probe_note("create", "case=no-callbacks made=%d",
               CGPatternCreate(NULL, CGRectMake(0, 0, 4, 4), CGAffineTransformIdentity, 4, 4, 0,
                               true, no_callbacks) != NULL);
}

static void create_version_1(void)
{
    const CGPatternCallbacks other = {1, cell_draw, cell_release};
    struct cell cell = {whole, 4, 4, NULL, NULL, 0, 0};
    probe_note("create", "case=version-1 made=%d",
               CGPatternCreate(&cell, CGRectMake(0, 0, 4, 4), CGAffineTransformIdentity, 4, 4, 0,
                               true, &other) != NULL);
}

static void create_no_draw(void)
{
    const CGPatternCallbacks other = {0, NULL, NULL};
    struct cg_canvas c = cg_canvas_rgba(8, 4);
    CGPatternRef pattern = CGPatternCreate(NULL, CGRectMake(0, 0, 4, 4), CGAffineTransformIdentity,
                                           4, 4, 0, true, &other);
    probe_note("create", "case=no-draw made=%d", pattern != NULL);
    if (pattern == NULL)
        return;
    use(c.context, pattern, opaque);
    fill_all(&c);
    print("create", &c, "no-draw");
}

static void describe(const char *name, CFTypeRef object)
{
    char text[512];
    CFStringRef words = object != NULL ? CFCopyDescription(object) : NULL;
    cg_string(text, sizeof(text), words);
    // Addresses differ from run to run, and a description may have several lines.
    for (char *at = text; *at != '\0'; at++)
        if (*at == '\n' || *at == '\t')
            *at = ' ';
    for (char *at = strstr(text, "0x"); at != NULL; at = strstr(at + 2, "0x"))
        for (char *digit = at + 2; isxdigit((unsigned char)*digit); digit++)
            *digit = '-';
    probe_note("space", "case=%s description=%s", name, text);
    if (words != NULL)
        CFRelease(words);
}

static void space(void)
{
    CGColorSpaceRef rgb = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGColorSpaceRef plain = CGColorSpaceCreatePattern(no_space);
    CGColorSpaceRef plain2 = CGColorSpaceCreatePattern(no_space);
    CGColorSpaceRef under = CGColorSpaceCreatePattern(rgb), under2 = CGColorSpaceCreatePattern(rgb);
    CGColorSpaceRef twice = CGColorSpaceCreatePattern(under);
    const struct {
        const char *name;
        CGColorSpaceRef space;
    } all[] = {{"plain", plain}, {"with-base", under}, {"with-pattern", twice}};
    for (size_t i = 0; i < COUNT(all); i++) {
        char name[128];
        CGColorSpaceRef s = all[i].space;
        probe_note("space", "case=%s made=%d", all[i].name, s != NULL);
        if (s == NULL)
            continue;
        probe_note("space", "case=%s model=%d components=%zu base=%d output=%d wide=%d name=%s",
                   all[i].name, (int)CGColorSpaceGetModel(s), CGColorSpaceGetNumberOfComponents(s),
                   CGColorSpaceGetBaseColorSpace(s) != NULL, CGColorSpaceSupportsOutput(s),
                   CGColorSpaceIsWideGamutRGB(s),
                   cg_string(name, sizeof(name), CGColorSpaceCopyName(s)));
        describe(all[i].name, s);
    }
    probe_note("space", "case=equal plain=%d with-base=%d mixed=%d same-object=%d",
               CFEqual(plain, plain2), CFEqual(under, under2), CFEqual(plain, under),
               plain == plain2);
}

static void color_of(const char *name, CGColorSpaceRef space, CGPatternRef pattern,
                     const CGFloat *numbers)
{
    char text[32];
    CGColorRef color = CGColorCreateWithPattern(space, pattern, numbers);
    probe_note("color", "case=%s made=%d", name, color != NULL);
    if (color == NULL)
        return;
    probe_note("color", "case=%s count=%zu pattern=%d alpha=%s", name,
               CGColorGetNumberOfComponents(color), CGColorGetPattern(color) == pattern,
               cg_num(text, CGColorGetAlpha(color)));
    for (size_t i = 0; i < CGColorGetNumberOfComponents(color); i++)
        probe_note("color", "case=%s component=%zu value=%s", name, i,
                   cg_num(text, CGColorGetComponents(color)[i]));
    CGColorRef again = CGColorCreateWithPattern(space, pattern, numbers);
    CGColorRef copy = CGColorCreateCopyWithAlpha(color, 0.5);
    CGColorSpaceRef rgb = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGColorRef match =
        CGColorCreateCopyByMatchingToColorSpace(rgb, kCGRenderingIntentDefault, color, NULL);
    probe_note("color", "case=%s equal=%d copy-pattern=%d matched=%d", name,
               CGColorEqualToColor(color, again), CGColorGetPattern(copy) == pattern,
               match != NULL);
}

static void color(void)
{
    static const CGFloat numbers[5] = {1.5, 0.25, -1, 0.75, 1};
    struct cell cell = {whole, 4, 4, NULL, NULL, 0, 0};
    CGColorSpaceRef rgb = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGColorSpaceRef plain = CGColorSpaceCreatePattern(no_space);
    CGColorSpaceRef under = CGColorSpaceCreatePattern(rgb);
    CGPatternRef colored = make(&cell, CGAffineTransformIdentity, 4, 4, 0, true);
    CGPatternRef stencil = make(&cell, CGAffineTransformIdentity, 4, 4, 0, false);
    color_of("colored-plain", plain, colored, numbers);
    color_of("stencil-base", under, stencil, numbers);
    color_of("colored-base", under, colored, numbers);
    color_of("stencil-plain", plain, stencil, numbers);
    color_of("colored-rgb", rgb, colored, numbers);
    probe_note("color", "case=no-pattern made=%d", CGColorCreate(plain, numbers) != NULL);
}

// Spaces, patterns and numbers that do not belong together, each after black was set.
static void set(void)
{
    static const CGFloat numbers[5] = {0, 0, 1, 1, 1};
    for (int i = 0; i < 6; i++) {
        static const char *const names[] = {"colored-in-gray",  "colored-in-base",
                                            "stencil-in-plain", "space-alone",
                                            "numbers-in-plain", "numbers-in-base"};
        struct cell cell = {whole, 4, 4, NULL, NULL, 0, 0};
        struct cg_canvas c = cg_canvas_rgba(4, 4);
        CGColorSpaceRef rgb = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
        CGColorSpaceRef plain = CGColorSpaceCreatePattern(no_space);
        CGColorSpaceRef under = CGColorSpaceCreatePattern(rgb);
        CGContextSetGrayFillColor(c.context, 0, 1);
        if (i > 0)
            CGContextSetFillColorSpace(c.context, i == 1 || i == 5 ? under : plain);
        if (i < 3)
            CGContextSetFillPattern(
                c.context, make(&cell, CGAffineTransformIdentity, 4, 4, 0, i != 2), numbers);
        if (i > 3)
            CGContextSetFillColor(c.context, numbers);
        fill_all(&c);
        print("set", &c, "%s", names[i]);
        cg_canvas_free(&c);
    }
}

// ---- the code of a cell ----

static void called(void)
{
    static const struct {
        const char *name;
        double scale, angle, width, step;
        size_t side;
    } cases[] = {
        {"one-cell", 1, 0, 32, 32, 16},  {"many", 1, 0, 4, 4, 32},
        {"scaled", 1.5, 0, 4, 4, 32},    {"odd", 1.04, 0, 10, 10, 32},
        {"overlap", 1, 0, 8, 4, 32},     {"turned", 1, 0.5, 8, 8, 32},
        {"large", 1, 0, 1000, 1000, 32}, {"small", 0.01, 0, 10, 10, 32},
    };
    for (size_t i = 0; i < COUNT(cases); i++)
        for (int colored = 0; colored < 2; colored++) {
            char name[64];
            snprintf(name, sizeof(name), "%s-%s", cases[i].name, colored ? "colored" : "stencil");
            struct cell cell = {whole, cases[i].width, cases[i].width, "called", name, 0, 0};
            struct cg_canvas c = cg_canvas_rgba(cases[i].side, cases[i].side);
            CGColorSpaceRef gray = CGColorSpaceCreateDeviceGray();
            CGColorSpaceRef s = CGColorSpaceCreatePattern(colored ? no_space : gray);
            CGAffineTransform m = CGAffineTransformRotate(
                CGAffineTransformMakeScale(cases[i].scale, cases[i].scale), cases[i].angle);
            CGPatternRef pattern = make(&cell, m, cases[i].step, cases[i].step,
                                        kCGPatternTilingConstantSpacing, colored);
            const CGFloat numbers[2] = {1, 1};
            CGContextSetFillColorSpace(c.context, s);
            CGContextSetFillPattern(c.context, pattern, numbers);
            CGContextFillRect(c.context, CGRectMake(3, 3, 10, 10));
            int first = cell.calls;
            CGContextFillRect(c.context, CGRectMake(3, 3, 10, 10));
            int second = cell.calls;
            fill_all(&c);
            probe_note("called", "case=%s first=%d second=%d all=%d", name, first, second - first,
                       cell.calls - second);
            CGPatternRelease(pattern);
            CGContextSetGrayFillColor(c.context, 0, 1);
            probe_note("called", "case=%s released-before-the-context=%d", name, cell.released);
            cg_canvas_free(&c);
            probe_note("called", "case=%s released=%d", name, cell.released);
        }
}

static void itself(CGContextRef c, double width, double height)
{
    (void)width, (void)height;
    static struct cell cell = {whole, 2, 2, NULL, NULL, 0, 0};
    use(c, make(&cell, CGAffineTransformIdentity, 4, 4, 0, true), opaque);
    CGContextFillRect(c, CGRectMake(0, 0, 8, 8));
}

// A pattern in a pattern: in whose space does it lie?
static void nested(void)
{
    struct cell cell = {itself, 12, 8, "nested", "calls", 0, 0};
    struct cg_canvas c = cg_canvas_rgba(32, 32);
    CGPatternRef pattern = make(&cell, CGAffineTransformMake(1, 0, 0, 1, 3, 1), 12, 10, 0, true);
    use(c.context, pattern, opaque);
    fill_all(&c);
    print("nested", &c, "in-another");
    cg_canvas_free(&c);
}

// The code of a cell that paints with the pattern of that cell. It counts, so that it ends.
static void again(CGContextRef c, double width, double height)
{
    static int depth;
    corner(c, width, height);
    if (depth >= 50)
        return;
    depth++;
    use(c, itself_pattern, opaque);
    CGContextFillRect(c, CGRectMake(2, 2, width - 3, height - 3));
    depth--;
}

static void nested_in_itself(void)
{
    struct cell cell = {again, 8, 8, NULL, NULL, 0, 0};
    struct cg_canvas c = cg_canvas_rgba(16, 16);
    itself_pattern = make(&cell, CGAffineTransformIdentity, 8, 8, 0, true);
    use(c.context, itself_pattern, opaque);
    fill_all(&c);
    probe_note("nested", "case=in-itself calls=%d", cell.calls);
    print("nested", &c, "in-itself");
    cg_canvas_free(&c);
}

// ---- where the cells lie ----

static void matrix(void)
{
    struct cell cell = {corner, 6, 5, NULL, NULL, 0, 0};
    for (int i = 0; i < 8; i++) {
        static const char *const names[] = {"none",       "moved", "scaled-before", "scaled-after",
                                            "own-matrix", "phase", "phase-scaled",  "phase-half"};
        struct cg_canvas c = cg_canvas_rgba(32, 20);
        CGPatternRef pattern = make(
            &cell, i == 4 ? CGAffineTransformMake(2, 0, 0, 1, 1, 2) : CGAffineTransformIdentity, 6,
            5, 0, true);
        if (i == 1)
            CGContextTranslateCTM(c.context, 2, 1);
        if (i == 2 || i == 6)
            CGContextScaleCTM(c.context, 2, 2);
        if (i >= 5)
            CGContextSetPatternPhase(c.context, i == 7 ? CGSizeMake(0.5, 0.5) : CGSizeMake(1, 2));
        use(c.context, pattern, opaque);
        if (i == 3)
            CGContextScaleCTM(c.context, 2, 2);
        fill_all(&c);
        print("matrix", &c, "%s", names[i]);
        CGPatternRelease(pattern);
        cg_canvas_free(&c);
    }
}

static const struct {
    const char *name;
    CGPatternTiling tiling;
} tilings[] = {{"none", kCGPatternTilingNoDistortion},
               {"minimal", kCGPatternTilingConstantSpacingMinimalDistortion},
               {"constant", kCGPatternTilingConstantSpacing}};

static void tiling(void)
{
    static const struct {
        const char *name;
        double scale, width, step, move;
    } cases[] = {
        {"whole", 1, 6, 6, 0},
        {"moved-quarter", 1, 6, 6, 0.25},
        {"moved-half", 1, 6, 6, 0.5},
        {"moved-most", 1, 6, 6, 0.75},
        {"step-6.25", 1, 6, 6.25, 0},
        {"step-6.5", 1, 6, 6.5, 0},
        {"step-6.75", 1, 6, 6.75, 0},
        {"cell-6.5", 1, 6.5, 6.5, 0},
        {"scaled-1.04", 1.04, 10, 10, 0},
        {"scaled-1.5", 1.5, 5, 5, 0},
        {"scaled-0.3", 0.3, 6, 6, 0},
        {"scaled-0.05", 0.05, 10, 10, 0},
        {"scaled-0.01", 0.01, 10, 10, 0},
        {"gap", 1, 3, 6.5, 0.25},
        {"overlap", 1, 8, 5, 0},
        {"overlap-odd", 1, 8, 5.5, 0},
    };
    for (size_t t = 0; t < COUNT(tilings); t++)
        for (size_t i = 0; i < COUNT(cases); i++)
            for (int shape = 0; shape < 2; shape++) {
                struct cell cell = {
                    shape ? corner : whole, cases[i].width, cases[i].width, NULL, NULL, 0, 0};
                struct cg_canvas c = cg_canvas_rgba(48, 24);
                CGAffineTransform m = {cases[i].scale, 0, 0, cases[i].scale, cases[i].move,
                                       cases[i].move};
                CGPatternRef pattern =
                    make(&cell, m, cases[i].step, cases[i].step, tilings[t].tiling, true);
                use(c.context, pattern, opaque);
                fill_all(&c);
                print("tiling", &c, "%s-%s-%s", tilings[t].name, cases[i].name,
                      shape ? "corner" : "whole");
                CGPatternRelease(pattern);
                cg_canvas_free(&c);
            }
}

static void turned(void)
{
    static const struct {
        const char *name;
        CGAffineTransform m;
    } cases[] = {
        {"flipped", {1, 0, 0, -1, 0, 0}},       {"quarter", {0, 1, -1, 0, 0, 0}},
        {"3-4-5", {0.8, 0.6, -0.6, 0.8, 0, 0}}, {"3-4-5-moved", {0.8, 0.6, -0.6, 0.8, 0.5, 0.25}},
        {"skewed", {1, 0, 0.5, 1, 0, 0}},       {"small", {0.08, 0.06, -0.06, 0.08, 0, 0}},
    };
    for (size_t t = 0; t < COUNT(tilings); t++)
        for (size_t i = 0; i < COUNT(cases); i++)
            for (int shape = 0; shape < 2; shape++) {
                struct cell cell = {shape ? corner : whole, 7, 5, NULL, NULL, 0, 0};
                struct cg_canvas c = cg_canvas_rgba(32, 32);
                CGPatternRef pattern =
                    make(&cell, cases[i].m, shape ? 9 : 7, shape ? 8 : 5, tilings[t].tiling, true);
                use(c.context, pattern, opaque);
                fill_all(&c);
                print("turned", &c, "%s-%s-%s", tilings[t].name, cases[i].name,
                      shape ? "corner" : "whole");
                CGPatternRelease(pattern);
                cg_canvas_free(&c);
            }
}

// ---- colour ----

static void stencil(void)
{
    static const CGFloat numbers[4] = {0.2, 0.6, 1, 0.75};
    struct cell cell = {halves, 4, 4, NULL, NULL, 0, 0};
    CGColorSpaceRef rgb = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGColorSpaceRef under = CGColorSpaceCreatePattern(rgb);
    CGPatternRef pattern = make(&cell, CGAffineTransformIdentity, 4, 4, 0, false);
    for (int i = 0; i < 3; i++) {
        struct cg_canvas c = cg_canvas_rgba(8, 4);
        if (i == 1)
            CGContextSetAlpha(c.context, 0.5);
        CGContextSetFillColorSpace(c.context, under);
        CGContextSetFillPattern(c.context, pattern, numbers);
        if (i == 2)
            CGContextFillEllipseInRect(c.context, CGRectMake(0, 0, 8, 4));
        else
            fill_all(&c);
        print("stencil", &c, "%s", i == 0 ? "plain" : i == 1 ? "alpha" : "ellipse");
        cg_canvas_free(&c);
    }
}

static void painted(void)
{
    static const CGFloat alphas[] = {0.25, 0.5, 1, 2};
    struct cell cell = {halves, 4, 4, NULL, NULL, 0, 0};
    CGPatternRef pattern = make(&cell, CGAffineTransformIdentity, 4, 4, 0, true);
    for (size_t i = 0; i < COUNT(alphas); i++) {
        struct cg_canvas c = cg_canvas_rgba(8, 4);
        use(c.context, pattern, &alphas[i]);
        fill_all(&c);
        print("painted", &c, "alpha-%g", alphas[i]);
        cg_canvas_clear(&c);
        CGContextSetAlpha(c.context, 0.5);
        fill_all(&c);
        print("painted", &c, "alpha-%g-times-half", alphas[i]);
        cg_canvas_free(&c);
    }
    for (int i = 0; i < 6; i++) {
        static const char *const names[] = {"over-white", "copy",   "clear",
                                            "ellipse",    "stroke", "thin-stroke"};
        struct cg_canvas c = cg_canvas_rgba(16, 16);
        if (i < 3) {
            CGContextSetGrayFillColor(c.context, 1, 1);
            fill_all(&c);
        }
        use(c.context, pattern, opaque);
        if (i == 1)
            CGContextSetBlendMode(c.context, kCGBlendModeCopy);
        if (i == 2)
            CGContextSetBlendMode(c.context, kCGBlendModeClear);
        CGContextSetLineWidth(c.context, i == 4 ? 3 : 1);
        if (i < 4)
            CGContextFillEllipseInRect(c.context, CGRectMake(1, 1, 13, 14));
        else
            CGContextStrokeEllipseInRect(c.context, CGRectMake(2, 2, 11, 12));
        print("painted", &c, "%s", names[i]);
        cg_canvas_free(&c);
    }
}

// A context of gray without alpha, and one of alpha alone.
static void formats(void)
{
    struct cell cell = {halves, 4, 4, NULL, NULL, 0, 0};
    CGPatternRef pattern = make(&cell, CGAffineTransformIdentity, 4, 4, 0, true);
    CGColorSpaceRef gray = CGColorSpaceCreateDeviceGray();
    struct cg_canvas c = cg_canvas_make(8, 4, 1, gray, kCGImageAlphaNone);
    must(c.context != NULL, "gray context");
    CGContextSetGrayFillColor(c.context, 1, 1);
    fill_all(&c);
    use(c.context, pattern, opaque);
    fill_all(&c);
    print("formats", &c, "gray");
    cg_canvas_free(&c);
    c = cg_canvas_alpha(8, 4);
    use(c.context, pattern, opaque);
    fill_all(&c);
    print("formats", &c, "alpha");
    cg_canvas_free(&c);
}

int main(int argc, char **argv)
{
    probe_enter(argc, argv);
    cg_child("create", "all", create);
    cg_child("create", "no-callbacks", create_no_callbacks);
    cg_child("create", "version-1", create_version_1);
    cg_child("create", "no-draw", create_no_draw);
    cg_child("space", "all", space);
    cg_child("color", "all", color);
    cg_child("set", "all", set);
    cg_child("called", "all", called);
    cg_child("nested", "in-another", nested);
    cg_child("nested", "in-itself", nested_in_itself);
    cg_child("matrix", "all", matrix);
    cg_child("tiling", "all", tiling);
    cg_child("turned", "all", turned);
    cg_child("stencil", "all", stencil);
    cg_child("painted", "all", painted);
    cg_child("formats", "all", formats);
    return 0;
}
