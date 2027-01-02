// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// What every function of CGGeometry.h and CGAffineTransform.h answers, as exact doubles,
// on ordinary rectangles and on odd ones: negative and zero sizes, the null and the
// infinite rectangle, NaN, infinities, huge, denormal and negative-zero fields.

#include "../cg.h"

#define COUNT(array) (sizeof(array) / sizeof((array)[0]))

static const double pi = 3.14159265358979323846;

struct named_rect {
    const char *name;
    CGRect rect;
};

static struct named_rect table[32];
static size_t table_count;
// The rectangles that the pair checks run over, as indices into the table.
static size_t pairs[16];
static size_t pair_count;

static void add(const char *name, CGRect rect, bool in_pairs)
{
    table[table_count].name = name;
    table[table_count].rect = rect;
    if (in_pairs)
        pairs[pair_count++] = table_count;
    table_count++;
}

static CGRect R(double x, double y, double w, double h)
{
    CGRect rect = {{x, y}, {w, h}};
    return rect;
}

static void fill_table(void)
{
    const double denormal = 0x1p-1070;

    add("ordinary", R(10, 20, 30, 40), true);
    add("inner", R(15, 25, 5, 5), true);
    add("touching", R(40, 20, 10, 40), true);
    add("overlap", R(25, 40, 30, 40), true);
    add("fractional", R(1.25, -2.75, 3.5, 4.125), true);
    add("fractional-2", R(-0.5, 0.5, 0.1, 2.5), false);
    add("neg-width", R(10, 20, -30, 40), false);
    add("neg-height", R(10, 20, 30, -40), false);
    add("neg-both", R(40, 60, -30, -40), true);
    add("zero-width", R(20, 30, 0, 10), true);
    add("zero-height", R(20, 30, 10, 0), false);
    add("zero-both", R(20, 30, 0, 0), true);
    add("null", CGRectNull, true);
    add("infinite", CGRectInfinite, true);
    add("nan-x", R(NAN, 20, 30, 40), true);
    add("nan-width", R(10, 20, NAN, 40), true);
    add("inf-width", R(10, 20, INFINITY, 40), false);
    add("neginf-origin", R(-INFINITY, -INFINITY, 10, 10), false);
    add("inf-origin", R(INFINITY, INFINITY, 10, 10), false);
    add("huge", R(1e308, -1e308, 1e308, 1e308), false);
    add("tiny", R(1, 2, denormal, 3 * denormal), false);
    add("neg-zero", R(-0.0, -0.0, -0.0, -0.0), false);
    add("large-offset", R(1e15 + 0.25, 1e15 + 0.75, 2.625, 3.375), false);
}

static void check_make(void)
{
    static const double values[][4] = {
        {1, 2, 3, 4},
        {-1.5, 2.25, -3.125, 0},
        {-0.0, 0.0, -0.0, 0.0},
        {NAN, INFINITY, -INFINITY, NAN},
        {1e308, -1e308, 0x1p-1074, 0.1},
    };
    char a[256], b[256], c[256], d[256], e[256];

    for (size_t i = 0; i < COUNT(values); i++) {
        const double *v = values[i];
        CGVector vector = CGVectorMake(v[0], v[1]);
        CGPoint as_point = {vector.dx, vector.dy};
        probe_note("make", "case=%zu in=%s point=%s size=%s vector=%s rect=%s", i,
                   cg_rect(a, R(v[0], v[1], v[2], v[3])), cg_point(b, CGPointMake(v[0], v[1])),
                   cg_size(c, CGSizeMake(v[0], v[1])), cg_point(d, as_point),
                   cg_rect(e, CGRectMake(v[0], v[1], v[2], v[3])));
    }
    probe_note("make", "case=constants point-zero=%s size-zero=%s rect-zero=%s null=%s infinite=%s",
               cg_point(a, CGPointZero), cg_size(b, CGSizeZero), cg_rect(c, CGRectZero),
               cg_rect(d, CGRectNull), cg_rect(e, CGRectInfinite));
}

static void check_unary(void)
{
    char a[256], b[256], n[8][32];

    for (size_t i = 0; i < table_count; i++) {
        CGRect r = table[i].rect;
        probe_note("rect-get",
                   "case=%s rect=%s minx=%s midx=%s maxx=%s miny=%s midy=%s maxy=%s width=%s "
                   "height=%s",
                   table[i].name, cg_rect(a, r), cg_num(n[0], CGRectGetMinX(r)),
                   cg_num(n[1], CGRectGetMidX(r)), cg_num(n[2], CGRectGetMaxX(r)),
                   cg_num(n[3], CGRectGetMinY(r)), cg_num(n[4], CGRectGetMidY(r)),
                   cg_num(n[5], CGRectGetMaxY(r)), cg_num(n[6], CGRectGetWidth(r)),
                   cg_num(n[7], CGRectGetHeight(r)));
    }
    for (size_t i = 0; i < table_count; i++) {
        CGRect r = table[i].rect;
        probe_note("rect-standardize", "case=%s rect=%s result=%s", table[i].name, cg_rect(a, r),
                   cg_rect(b, CGRectStandardize(r)));
    }
    for (size_t i = 0; i < table_count; i++) {
        CGRect r = table[i].rect;
        probe_note("rect-is", "case=%s rect=%s empty=%d null=%d infinite=%d", table[i].name,
                   cg_rect(a, r), (int)CGRectIsEmpty(r), (int)CGRectIsNull(r),
                   (int)CGRectIsInfinite(r));
    }
    for (size_t i = 0; i < table_count; i++) {
        CGRect r = table[i].rect;
        probe_note("rect-integral", "case=%s rect=%s result=%s", table[i].name, cg_rect(a, r),
                   cg_rect(b, CGRectIntegral(r)));
    }
    // Edges that lie exactly on, just below and just above an integer.
    static const double edges[][4] = {
        {0.5, 0.5, 1, 1},           {-0.5, -0.5, 1, 1},   {0.25, 0.75, 0.5, 0.125},
        {1, 1, 0.0000001, 2},       {0.9999999, 2, 1, 1}, {-1.0000001, -2, 1, 1},
        {2.5, 3.5, -1, -1},         {2.5, 3.5, 0, 0},     {2.5, 3.5, 0, 2},
        {0x1p52 + 1, 0, 1.5, 1},    {0x1p53, 0, 1.5, 1},  {-0x1p31 - 0.5, 0x1p31 + 0.5, 1, 1},
        {0x1p63, 0x1p64, 1.5, 1.5},
    };
    for (size_t i = 0; i < COUNT(edges); i++) {
        CGRect r = R(edges[i][0], edges[i][1], edges[i][2], edges[i][3]);
        probe_note("rect-integral", "case=edge-%zu rect=%s result=%s", i, cg_rect(a, r),
                   cg_rect(b, CGRectIntegral(r)));
    }
}

static void check_inset_offset(void)
{
    static const double insets[][2] = {
        {1, 2}, {-1, -2}, {0, 0}, {15, 20}, {16, 1}, {1, 21}, {100, 100}, {NAN, 1}, {1, INFINITY},
    };
    static const double offsets[][2] = {{1, 2}, {-0.5, 0.25}, {NAN, 1}, {INFINITY, -INFINITY}};
    char a[256], b[256], dx[32], dy[32];

    for (size_t i = 0; i < table_count; i++) {
        for (size_t k = 0; k < COUNT(insets); k++) {
            // The odd rectangles get the first three and the NaN inset only.
            if (i >= 12 && k >= 3 && k != 7)
                continue;
            probe_note("rect-inset", "case=%s/%zu rect=%s dx=%s dy=%s result=%s", table[i].name, k,
                       cg_rect(a, table[i].rect), cg_num(dx, insets[k][0]),
                       cg_num(dy, insets[k][1]),
                       cg_rect(b, CGRectInset(table[i].rect, insets[k][0], insets[k][1])));
        }
    }
    for (size_t i = 0; i < table_count; i++) {
        for (size_t k = 0; k < COUNT(offsets); k++)
            probe_note("rect-offset", "case=%s/%zu rect=%s dx=%s dy=%s result=%s", table[i].name, k,
                       cg_rect(a, table[i].rect), cg_num(dx, offsets[k][0]),
                       cg_num(dy, offsets[k][1]),
                       cg_rect(b, CGRectOffset(table[i].rect, offsets[k][0], offsets[k][1])));
    }
}

static void check_pairs(void)
{
    char a[256], b[256], c[256], list[512];

    for (size_t i = 0; i < pair_count; i++) {
        for (size_t k = 0; k < pair_count; k++) {
            const struct named_rect *one = &table[pairs[i]], *two = &table[pairs[k]];
            probe_note("rect-union", "case=%s+%s a=%s b=%s result=%s", one->name, two->name,
                       cg_rect(a, one->rect), cg_rect(b, two->rect),
                       cg_rect(c, CGRectUnion(one->rect, two->rect)));
        }
    }
    for (size_t i = 0; i < pair_count; i++) {
        for (size_t k = 0; k < pair_count; k++) {
            const struct named_rect *one = &table[pairs[i]], *two = &table[pairs[k]];
            probe_note("rect-intersection", "case=%s+%s a=%s b=%s result=%s", one->name, two->name,
                       cg_rect(a, one->rect), cg_rect(b, two->rect),
                       cg_rect(c, CGRectIntersection(one->rect, two->rect)));
        }
    }
    // One line per first rectangle: the answer for every second rectangle, by name.
    for (int what = 0; what < 3; what++) {
        static const char *const checks[] = {"rect-intersects", "rect-contains-rect", "rect-equal"};
        for (size_t i = 0; i < pair_count; i++) {
            size_t used = 0;
            list[0] = '\0';
            for (size_t k = 0; k < pair_count; k++) {
                CGRect one = table[pairs[i]].rect, two = table[pairs[k]].rect;
                bool answer = what == 0   ? CGRectIntersectsRect(one, two)
                              : what == 1 ? CGRectContainsRect(one, two)
                                          : CGRectEqualToRect(one, two);
                used += (size_t)snprintf(list + used, sizeof(list) - used, " %s=%d",
                                         table[pairs[k]].name, (int)answer);
            }
            probe_note(checks[what], "case=%s a=%s with%s", table[pairs[i]].name,
                       cg_rect(a, table[pairs[i]].rect), list);
        }
    }
}

static void check_contains_point(void)
{
    static const double points[][2] = {
        {10, 20},       {40, 20},        {10, 60},
        {40, 60},       {25, 20},        {25, 60},
        {10, 40},       {40, 40},        {25, 40},
        {9, 40},        {41, 40},        {25, 19},
        {25, 61},       {NAN, 40},       {25, NAN},
        {20, 30},       {20, 35},        {25, 30},
        {0, 0},         {1e308, -1e308}, {INFINITY, INFINITY},
        {-INFINITY, 0},
    };
    static const char *const names[] = {"ordinary",    "neg-width", "neg-both", "zero-width",
                                        "zero-height", "zero-both", "null",     "infinite",
                                        "nan-width",   "inf-width"};
    char a[256], b[256];

    for (size_t n = 0; n < COUNT(names); n++) {
        for (size_t i = 0; i < table_count; i++) {
            if (strcmp(table[i].name, names[n]) != 0)
                continue;
            for (size_t k = 0; k < COUNT(points); k++) {
                CGPoint p = {points[k][0], points[k][1]};
                // Past the first three rectangles, fewer points: the corners, the inside,
                // the zero-size origin and the far ones.
                if (n >= 3 && !(k < 4 || k == 8 || k >= 13))
                    continue;
                probe_note("rect-contains-point", "case=%s/%zu rect=%s point=%s result=%d",
                           table[i].name, k, cg_rect(a, table[i].rect), cg_point(b, p),
                           (int)CGRectContainsPoint(table[i].rect, p));
            }
        }
    }
}

static void check_divide(void)
{
    static const struct {
        const char *name;
        CGRectEdge edge;
    } edges[] = {{"minx", CGRectMinXEdge},
                 {"miny", CGRectMinYEdge},
                 {"maxx", CGRectMaxXEdge},
                 {"maxy", CGRectMaxYEdge}};
    static const double amounts[] = {0, 10, 30, 40, 100, -5, NAN, INFINITY};
    static const char *const names[] = {"ordinary",   "neg-both", "neg-width",
                                        "zero-width", "null",     "infinite"};
    char a[256], b[256], c[256], amount[32];

    for (size_t n = 0; n < COUNT(names); n++) {
        for (size_t i = 0; i < table_count; i++) {
            if (strcmp(table[i].name, names[n]) != 0)
                continue;
            for (size_t e = 0; e < COUNT(edges); e++) {
                for (size_t k = 0; k < COUNT(amounts); k++) {
                    CGRect slice = R(7, 7, 7, 7), remainder = R(7, 7, 7, 7);
                    if (n >= 2 && (k == 2 || k == 3 || k == 7))
                        continue;
                    CGRectDivide(table[i].rect, &slice, &remainder, amounts[k], edges[e].edge);
                    probe_note("rect-divide", "case=%s/%s/%s rect=%s slice=%s remainder=%s",
                               table[i].name, edges[e].name, cg_num(amount, amounts[k]),
                               cg_rect(a, table[i].rect), cg_rect(b, slice), cg_rect(c, remainder));
                }
            }
        }
    }
}

static void check_equal(void)
{
    static const double values[][4] = {
        {1, 2, 1, 2},
        {1, 2, 1, 2.0000000000000004},
        {1, 2, 2, 1},
        {0.0, 0.0, -0.0, -0.0},
        {NAN, 2, NAN, 2},
        {1, NAN, 1, NAN},
        {INFINITY, 1, INFINITY, 1},
        {INFINITY, 1, -INFINITY, 1},
        {-3, -4, 3, 4},
        {0x1p-1074, 0, 0, 0},
    };
    char a[256], b[256];

    for (size_t i = 0; i < COUNT(values); i++) {
        const double *v = values[i];
        CGPoint p1 = {v[0], v[1]}, p2 = {v[2], v[3]};
        probe_note("point-equal", "case=%zu a=%s b=%s result=%d", i, cg_point(a, p1),
                   cg_point(b, p2), (int)CGPointEqualToPoint(p1, p2));
    }
    for (size_t i = 0; i < COUNT(values); i++) {
        const double *v = values[i];
        CGSize s1 = {v[0], v[1]}, s2 = {v[2], v[3]};
        probe_note("size-equal", "case=%zu a=%s b=%s result=%d", i, cg_size(a, s1), cg_size(b, s2),
                   (int)CGSizeEqualToSize(s1, s2));
    }
}

// The keys of a dictionary in sorted order, each with the kind of its value and, for a
// number, its CFNumberType and value.
#define MOST_KEYS 8

static CFIndex sorted_keys(CFDictionaryRef dictionary, CFStringRef keys[MOST_KEYS],
                           CFTypeRef values[MOST_KEYS], char names[MOST_KEYS][64])
{
    CFIndex count = CFDictionaryGetCount(dictionary);

    if (count > MOST_KEYS)
        return -1;
    CFDictionaryGetKeysAndValues(dictionary, (const void **)keys, (const void **)values);
    for (CFIndex i = 0; i < count; i++) {
        if (CFGetTypeID(keys[i]) != CFStringGetTypeID())
            return -1;
        cg_string(names[i], 64, keys[i]);
    }
    for (CFIndex i = 0; i < count; i++) {
        for (CFIndex k = i + 1; k < count; k++) {
            if (strcmp(names[k], names[i]) < 0) {
                char name[64];
                CFStringRef key = keys[i];
                CFTypeRef value = values[i];
                memcpy(name, names[i], 64);
                memcpy(names[i], names[k], 64);
                memcpy(names[k], name, 64);
                keys[i] = keys[k];
                keys[k] = key;
                values[i] = values[k];
                values[k] = value;
            }
        }
    }
    return count;
}

static void dump_dictionary(const char *name, CFDictionaryRef dictionary)
{
    CFStringRef keys[MOST_KEYS];
    CFTypeRef values[MOST_KEYS];
    char names[MOST_KEYS][64], number[32];

    if (dictionary == NULL) {
        probe_note("dictionary", "case=%s dictionary=null", name);
        return;
    }
    CFIndex count = sorted_keys(dictionary, keys, values, names);
    probe_note("dictionary", "case=%s keys=%ld", name, (long)count);
    for (CFIndex i = 0; i < count; i++) {
        CFTypeID kind = CFGetTypeID(values[i]);
        if (kind == CFNumberGetTypeID()) {
            double value = 7;
            Boolean exact = CFNumberGetValue((CFNumberRef)values[i], kCFNumberFloat64Type, &value);
            probe_note("dictionary", "case=%s key=%s kind=number type=%ld value=%s exact=%d", name,
                       names[i], (long)CFNumberGetType((CFNumberRef)values[i]),
                       cg_num(number, value), (int)exact);
        }
        else {
            probe_note("dictionary", "case=%s key=%s kind=%s", name, names[i],
                       kind == CFStringGetTypeID()       ? "string"
                       : kind == CFDictionaryGetTypeID() ? "dictionary"
                                                         : "other");
        }
    }
}

// What the three readers answer for one dictionary. Each output is filled with 7 first,
// which shows whether a reader that answers false has written to it.
static CFDictionaryRef read_dictionary;
static const char *read_name;

static void read_all(void)
{
    char a[256];
    CGPoint point = {7, 7};
    CGSize size = {7, 7};
    CGRect rect = R(7, 7, 7, 7);
    bool ok;

    ok = CGPointMakeWithDictionaryRepresentation(read_dictionary, &point);
    probe_note("dictionary", "case=%s reader=point result=%d out=%s", read_name, (int)ok,
               cg_point(a, point));
    ok = CGSizeMakeWithDictionaryRepresentation(read_dictionary, &size);
    probe_note("dictionary", "case=%s reader=size result=%d out=%s", read_name, (int)ok,
               cg_size(a, size));
    ok = CGRectMakeWithDictionaryRepresentation(read_dictionary, &rect);
    probe_note("dictionary", "case=%s reader=rect result=%d out=%s", read_name, (int)ok,
               cg_rect(a, rect));
}

static void read_in_child(const char *name, CFDictionaryRef dictionary)
{
    read_name = name;
    read_dictionary = dictionary;
    cg_child("dictionary", name, read_all);
}

// Variants of a dictionary that a Create function made, with the same keys: every value a
// string, the last key missing, every value an integer CFNumber, every value a 32-bit
// float CFNumber.
static void read_variants(const char *kind, CFDictionaryRef made)
{
    CFStringRef keys[MOST_KEYS];
    CFTypeRef values[MOST_KEYS], other[MOST_KEYS];
    char names[MOST_KEYS][64], name[64];
    CFIndex count;
    CFDictionaryRef variant;

    if (made == NULL)
        return;
    count = sorted_keys(made, keys, values, names);
    if (count <= 0)
        return;

    snprintf(name, sizeof(name), "%s-made", kind);
    read_in_child(name, made);

    for (CFIndex i = 0; i < count; i++)
        other[i] = CFSTR("3");
    variant =
        CFDictionaryCreate(kCFAllocatorDefault, (const void **)keys, (const void **)other, count,
                           &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    must(variant != NULL, "dictionary of strings");
    snprintf(name, sizeof(name), "%s-strings", kind);
    read_in_child(name, variant);
    CFRelease(variant);

    variant = CFDictionaryCreate(kCFAllocatorDefault, (const void **)keys, (const void **)values,
                                 count - 1, &kCFTypeDictionaryKeyCallBacks,
                                 &kCFTypeDictionaryValueCallBacks);
    must(variant != NULL, "dictionary with a key missing");
    snprintf(name, sizeof(name), "%s-missing-%s", kind, names[count - 1]);
    read_in_child(name, variant);
    CFRelease(variant);

    for (CFIndex i = 0; i < count; i++) {
        int32_t integer = (int32_t)(i + 1) * 11;
        other[i] = CFNumberCreate(kCFAllocatorDefault, kCFNumberSInt32Type, &integer);
        must(other[i] != NULL, "integer number");
    }
    variant =
        CFDictionaryCreate(kCFAllocatorDefault, (const void **)keys, (const void **)other, count,
                           &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    must(variant != NULL, "dictionary of integers");
    snprintf(name, sizeof(name), "%s-integers", kind);
    dump_dictionary(name, variant);
    read_in_child(name, variant);
    CFRelease(variant);
    for (CFIndex i = 0; i < count; i++)
        CFRelease(other[i]);

    for (CFIndex i = 0; i < count; i++) {
        float single = (float)(i + 1) + 0.1f;
        other[i] = CFNumberCreate(kCFAllocatorDefault, kCFNumberFloat32Type, &single);
        must(other[i] != NULL, "float number");
    }
    variant =
        CFDictionaryCreate(kCFAllocatorDefault, (const void **)keys, (const void **)other, count,
                           &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    must(variant != NULL, "dictionary of floats");
    snprintf(name, sizeof(name), "%s-floats", kind);
    read_in_child(name, variant);
    CFRelease(variant);
    for (CFIndex i = 0; i < count; i++)
        CFRelease(other[i]);
}

static void check_dictionary(void)
{
    CFDictionaryRef point = CGPointCreateDictionaryRepresentation(CGPointMake(1.5, -2.25));
    CFDictionaryRef size = CGSizeCreateDictionaryRepresentation(CGSizeMake(3.5, -4.75));
    CFDictionaryRef rect = CGRectCreateDictionaryRepresentation(R(1.5, -2.25, 3.5, -4.75));
    CFDictionaryRef odd;
    CFDictionaryRef empty =
        CFDictionaryCreate(kCFAllocatorDefault, NULL, NULL, 0, &kCFTypeDictionaryKeyCallBacks,
                           &kCFTypeDictionaryValueCallBacks);

    must(empty != NULL, "empty dictionary");
    dump_dictionary("point", point);
    dump_dictionary("size", size);
    dump_dictionary("rect", rect);

    odd = CGPointCreateDictionaryRepresentation(CGPointMake(NAN, -0.0));
    dump_dictionary("point-nan-negzero", odd);
    read_in_child("point-nan-negzero", odd);
    if (odd != NULL)
        CFRelease(odd);
    odd = CGPointCreateDictionaryRepresentation(CGPointMake(3, INFINITY));
    dump_dictionary("point-integral-inf", odd);
    if (odd != NULL)
        CFRelease(odd);
    odd = CGRectCreateDictionaryRepresentation(CGRectNull);
    dump_dictionary("rect-null", odd);
    read_in_child("rect-null", odd);
    if (odd != NULL)
        CFRelease(odd);
    odd = CGRectCreateDictionaryRepresentation(CGRectInfinite);
    dump_dictionary("rect-infinite", odd);
    read_in_child("rect-infinite", odd);
    if (odd != NULL)
        CFRelease(odd);

    read_variants("point", point);
    read_variants("size", size);
    read_variants("rect", rect);
    read_in_child("empty", empty);
    read_in_child("null", NULL);

    CFRelease(empty);
    if (point != NULL)
        CFRelease(point);
    if (size != NULL)
        CFRelease(size);
    if (rect != NULL)
        CFRelease(rect);
}

static void note_transform(const char *check, const char *name, CGAffineTransform t)
{
    char a[256];
    probe_note(check, "case=%s result=%s", name, cg_transform(a, t));
}

static void check_transform_make(void)
{
    static const struct {
        const char *name;
        double angle;
    } angles[] = {
        {"0", 0},
        {"pi/6", 3.14159265358979323846 / 6},
        {"pi/4", 3.14159265358979323846 / 4},
        {"pi/3", 3.14159265358979323846 / 3},
        {"pi/2", 3.14159265358979323846 / 2},
        {"pi", 3.14159265358979323846},
        {"3pi/2", 3 * 3.14159265358979323846 / 2},
        {"2pi", 2 * 3.14159265358979323846},
        {"-pi/2", -3.14159265358979323846 / 2},
        {"-pi", -3.14159265358979323846},
        {"-0", -0.0},
        {"1", 1},
        {"1e-20", 1e-20},
        {"1e20", 1e20},
        {"nan", NAN},
        {"inf", INFINITY},
        {"-inf", -INFINITY},
    };
    static const double pairs_of[][2] = {
        {3, 4}, {0, 0}, {-0.0, -0.0}, {-1, 1}, {NAN, 1}, {INFINITY, -INFINITY}, {1e308, 1e-308},
    };
    char name[64], x[32], y[32];
    uint8_t bytes[sizeof(CGAffineTransform)];
    char hex[2 * sizeof(CGAffineTransform) + 1];

    memcpy(bytes, &CGAffineTransformIdentity, sizeof(bytes));
    probe_note("transform-make", "case=identity-bits size=%zu hex=%s", sizeof(CGAffineTransform),
               cg_hex(hex, bytes, sizeof(bytes)));
    note_transform("transform-make", "identity", CGAffineTransformIdentity);
    note_transform("transform-make", "make", CGAffineTransformMake(1, 2, 3, 4, 5, 6));
    note_transform("transform-make", "make-odd",
                   CGAffineTransformMake(NAN, -0.0, INFINITY, -INFINITY, 1e308, 0x1p-1074));
    for (size_t i = 0; i < COUNT(pairs_of); i++) {
        snprintf(name, sizeof(name), "translation(%s,%s)", cg_num(x, pairs_of[i][0]),
                 cg_num(y, pairs_of[i][1]));
        note_transform("transform-make", name,
                       CGAffineTransformMakeTranslation(pairs_of[i][0], pairs_of[i][1]));
    }
    for (size_t i = 0; i < COUNT(pairs_of); i++) {
        snprintf(name, sizeof(name), "scale(%s,%s)", cg_num(x, pairs_of[i][0]),
                 cg_num(y, pairs_of[i][1]));
        note_transform("transform-make", name,
                       CGAffineTransformMakeScale(pairs_of[i][0], pairs_of[i][1]));
    }
    for (size_t i = 0; i < COUNT(angles); i++) {
        snprintf(name, sizeof(name), "rotation(%s)", angles[i].name);
        note_transform("transform-make", name, CGAffineTransformMakeRotation(angles[i].angle));
    }
    // The same angles through the C library, to compare the last bit.
    for (size_t i = 0; i < COUNT(angles); i++)
        probe_note("transform-make", "case=libm(%s) cos=%s sin=%s", angles[i].name,
                   cg_num(x, cos(angles[i].angle)), cg_num(y, sin(angles[i].angle)));
}

static void check_transform_op(void)
{
    const CGAffineTransform m = {2, 3, 5, 7, 11, 13};
    const CGAffineTransform n = {17, 19, 23, 29, 31, 37};
    const CGAffineTransform identity = CGAffineTransformIdentity;

    note_transform("transform-op", "m", m);
    note_transform("transform-op", "n", n);
    note_transform("transform-op", "translate(m,10,100)", CGAffineTransformTranslate(m, 10, 100));
    note_transform("transform-op", "translate(m,0,0)", CGAffineTransformTranslate(m, 0, 0));
    note_transform("transform-op", "translate(m,nan,1)", CGAffineTransformTranslate(m, NAN, 1));
    note_transform("transform-op", "scale(m,10,100)", CGAffineTransformScale(m, 10, 100));
    note_transform("transform-op", "scale(m,0,0)", CGAffineTransformScale(m, 0, 0));
    note_transform("transform-op", "scale(m,-1,inf)", CGAffineTransformScale(m, -1, INFINITY));
    note_transform("transform-op", "rotate(m,pi/2)", CGAffineTransformRotate(m, pi / 2));
    note_transform("transform-op", "rotate(m,pi/6)", CGAffineTransformRotate(m, pi / 6));
    note_transform("transform-op", "rotate(m,0)", CGAffineTransformRotate(m, 0));
    note_transform("transform-op", "rotate(m,nan)", CGAffineTransformRotate(m, NAN));
    note_transform("transform-op", "concat(m,n)", CGAffineTransformConcat(m, n));
    note_transform("transform-op", "concat(n,m)", CGAffineTransformConcat(n, m));
    note_transform("transform-op", "concat(m,identity)", CGAffineTransformConcat(m, identity));
    note_transform("transform-op", "concat(m,translation(10,100))",
                   CGAffineTransformConcat(m, CGAffineTransformMakeTranslation(10, 100)));
    note_transform("transform-op", "concat(translation(10,100),m)",
                   CGAffineTransformConcat(CGAffineTransformMakeTranslation(10, 100), m));
    note_transform("transform-op", "concat(m,scale(10,100))",
                   CGAffineTransformConcat(m, CGAffineTransformMakeScale(10, 100)));
    note_transform("transform-op", "concat(scale(10,100),m)",
                   CGAffineTransformConcat(CGAffineTransformMakeScale(10, 100), m));
    note_transform("transform-op", "concat(rotation(pi/6),m)",
                   CGAffineTransformConcat(CGAffineTransformMakeRotation(pi / 6), m));
    note_transform("transform-op", "concat(m,rotation(pi/6))",
                   CGAffineTransformConcat(m, CGAffineTransformMakeRotation(pi / 6)));
    note_transform("transform-op", "translate(identity,3,4)",
                   CGAffineTransformTranslate(identity, 3, 4));
    note_transform("transform-op", "scale(identity,3,4)", CGAffineTransformScale(identity, 3, 4));
    note_transform("transform-op", "rotate(identity,pi/2)",
                   CGAffineTransformRotate(identity, pi / 2));
    // Fractional values, to show the order of the floating-point operations.
    const CGAffineTransform f = {0.1, 0.2, 0.3, 0.7, 1.1, 1.3};
    const CGAffineTransform g = {0.9, 0.6, 0.7, 0.3, 0.13, 0.17};
    note_transform("transform-op", "concat(f,g)", CGAffineTransformConcat(f, g));
    note_transform("transform-op", "concat(g,f)", CGAffineTransformConcat(g, f));
    note_transform("transform-op", "translate(f,0.7,0.9)", CGAffineTransformTranslate(f, 0.7, 0.9));
    note_transform("transform-op", "scale(f,0.7,0.9)", CGAffineTransformScale(f, 0.7, 0.9));
    note_transform("transform-op", "rotate(f,1)", CGAffineTransformRotate(f, 1));
    note_transform("transform-op", "concat(m,nan-matrix)",
                   CGAffineTransformConcat(m, CGAffineTransformMake(NAN, 0, 0, 1, 0, 0)));
    note_transform("transform-op", "concat(m,inf-zero)",
                   CGAffineTransformConcat(m, CGAffineTransformMake(INFINITY, 0, 0, 0, 0, 0)));
}

static void check_transform_invert(void)
{
    static const struct {
        const char *name;
        CGAffineTransform t;
    } cases[] = {
        {"identity", {1, 0, 0, 1, 0, 0}},
        {"general", {2, 3, 5, 7, 11, 13}},
        {"fractional", {0.1, 0.2, 0.3, 0.7, 1.1, 1.3}},
        {"translation", {1, 0, 0, 1, 3, 4}},
        {"scale", {2, 0, 0, 4, 0, 0}},
        {"zero", {0, 0, 0, 0, 0, 0}},
        {"zero-translated", {0, 0, 0, 0, 5, 6}},
        {"rank-1", {1, 2, 2, 4, 5, 6}},
        {"rank-1-zero-row", {1, 2, 0, 0, 5, 6}},
        {"det-1e-300", {1e-150, 0, 0, 1e-150, 1, 2}},
        {"det-1e-320", {1e-160, 0, 0, 1e-160, 1, 2}},
        {"det-denormal-smallest", {0x1p-537, 0, 0, 0x1p-537, 1, 2}},
        {"det-underflows", {1e-170, 0, 0, 1e-170, 1, 2}},
        {"det-1e-15-general", {1, 1, 1, 1.000000000000001, 1, 2}},
        {"det-negative", {0, 1, 1, 0, 5, 6}},
        {"det-negative-general", {2, 3, 5, 7.25, 11, 13}},
        {"det-overflows", {1e200, 0, 0, 1e200, 1, 2}},
        {"nan-a", {NAN, 0, 0, 1, 0, 0}},
        {"nan-tx", {1, 0, 0, 1, NAN, 0}},
        {"inf-a", {INFINITY, 0, 0, 1, 0, 0}},
        {"inf-tx", {2, 0, 0, 2, INFINITY, 0}},
        {"neg-zero", {-0.0, -0.0, -0.0, -0.0, -0.0, -0.0}},
    };
    char a[256], b[256], c[256];

    for (size_t i = 0; i < COUNT(cases); i++) {
        CGAffineTransform inverse = CGAffineTransformInvert(cases[i].t);
        probe_note("transform-invert", "case=%s in=%s result=%s in*result=%s", cases[i].name,
                   cg_transform(a, cases[i].t), cg_transform(b, inverse),
                   cg_transform(c, CGAffineTransformConcat(cases[i].t, inverse)));
    }
}

static void check_transform_is(void)
{
    static const struct {
        const char *name;
        CGAffineTransform t;
    } cases[] = {
        {"identity", {1, 0, 0, 1, 0, 0}},
        {"neg-zero-b", {1, -0.0, 0, 1, 0, 0}},
        {"neg-zero-all", {1, -0.0, -0.0, 1, -0.0, -0.0}},
        {"a-plus-ulp", {1.0000000000000002, 0, 0, 1, 0, 0}},
        {"tx-denormal", {1, 0, 0, 1, 0x1p-1074, 0}},
        {"nan-a", {NAN, 0, 0, 1, 0, 0}},
        {"nan-tx", {1, 0, 0, 1, NAN, 0}},
        {"general", {2, 3, 5, 7, 11, 13}},
        {"zero", {0, 0, 0, 0, 0, 0}},
    };
    char a[256], list[512];

    probe_note("transform-is", "case=identity-constant is-identity=%d",
               (int)CGAffineTransformIsIdentity(CGAffineTransformIdentity));
    probe_note("transform-is", "case=rotation(2pi) is-identity=%d",
               (int)CGAffineTransformIsIdentity(CGAffineTransformMakeRotation(2 * pi)));
    for (size_t i = 0; i < COUNT(cases); i++) {
        size_t used = 0;
        list[0] = '\0';
        for (size_t k = 0; k < COUNT(cases); k++)
            used +=
                (size_t)snprintf(list + used, sizeof(list) - used, " %s=%d", cases[k].name,
                                 (int)CGAffineTransformEqualToTransform(cases[i].t, cases[k].t));
        probe_note("transform-is", "case=%s t=%s is-identity=%d equal-to%s", cases[i].name,
                   cg_transform(a, cases[i].t), (int)CGAffineTransformIsIdentity(cases[i].t), list);
    }
}

static void check_transform_apply(void)
{
    struct {
        const char *name;
        CGAffineTransform t;
    } transforms[] = {
        {"identity", CGAffineTransformIdentity},
        {"translation(5,7)", CGAffineTransformMakeTranslation(5, 7)},
        {"scale(-1,-1)", CGAffineTransformMakeScale(-1, -1)},
        {"scale(2,-3)", CGAffineTransformMakeScale(2, -3)},
        {"rotation(pi/4)", CGAffineTransformMakeRotation(pi / 4)},
        {"rotation(pi/2)", CGAffineTransformMakeRotation(pi / 2)},
        {"exact-quarter-turn", CGAffineTransformMake(0, 1, -1, 0, 0, 0)},
        {"general", CGAffineTransformMake(2, 3, 5, 7, 11, 13)},
        {"fractional", CGAffineTransformMake(0.1, 0.2, 0.3, 0.7, 1.1, 1.3)},
        {"zero", CGAffineTransformMake(0, 0, 0, 0, 1, 2)},
        {"rank-1", CGAffineTransformMake(1, 2, 2, 4, 0, 0)},
        {"nan-a", CGAffineTransformMake(NAN, 0, 0, 1, 0, 0)},
    };
    static const char *const names[] = {"ordinary",   "fractional", "neg-both", "neg-width",
                                        "zero-width", "zero-both",  "null",     "infinite",
                                        "nan-x",      "inf-width",  "huge"};
    static const double points[][2] = {{3, 4}, {0, 0}, {-0.1, 0.7}, {NAN, 1}, {INFINITY, 1}};
    char a[256], b[256], c[256];

    for (size_t t = 0; t < COUNT(transforms); t++) {
        note_transform("transform-apply", transforms[t].name, transforms[t].t);
        for (size_t k = 0; k < COUNT(points); k++) {
            CGPoint p = {points[k][0], points[k][1]};
            CGSize s = {points[k][0], points[k][1]};
            probe_note("transform-apply", "case=%s/point-%zu in=%s point=%s size=%s",
                       transforms[t].name, k, cg_point(a, p),
                       cg_point(b, CGPointApplyAffineTransform(p, transforms[t].t)),
                       cg_size(c, CGSizeApplyAffineTransform(s, transforms[t].t)));
        }
        for (size_t n = 0; n < COUNT(names); n++) {
            for (size_t i = 0; i < table_count; i++) {
                if (strcmp(table[i].name, names[n]) != 0)
                    continue;
                probe_note("transform-apply", "case=%s/%s rect=%s result=%s", transforms[t].name,
                           table[i].name, cg_rect(a, table[i].rect),
                           cg_rect(b, CGRectApplyAffineTransform(table[i].rect, transforms[t].t)));
            }
        }
    }
}

static void note_components(const char *name, const char *key, CGAffineTransformComponents c)
{
    char s[256], shear[32], rotation[32], x[32], y[32];
    probe_note("transform-decompose", "case=%s %s scale=%s shear=%s rotation=%s translation=%s,%s",
               name, key, cg_size(s, c.scale), cg_num(shear, c.horizontalShear),
               cg_num(rotation, c.rotation), cg_num(x, c.translation.dx),
               cg_num(y, c.translation.dy));
}

static void check_transform_decompose(void)
{
    struct {
        const char *name;
        CGAffineTransform t;
    } cases[] = {
        {"identity", CGAffineTransformIdentity},
        {"translation(5,7)", CGAffineTransformMakeTranslation(5, 7)},
        {"scale(2,3)", CGAffineTransformMakeScale(2, 3)},
        {"scale(-2,3)", CGAffineTransformMakeScale(-2, 3)},
        {"scale(2,-3)", CGAffineTransformMakeScale(2, -3)},
        {"scale(-2,-3)", CGAffineTransformMakeScale(-2, -3)},
        {"rotation(pi/6)", CGAffineTransformMakeRotation(pi / 6)},
        {"rotation(pi/2)", CGAffineTransformMakeRotation(pi / 2)},
        {"rotation(pi)", CGAffineTransformMakeRotation(pi)},
        {"rotation(-3pi/4)", CGAffineTransformMakeRotation(-3 * pi / 4)},
        {"shear-c", CGAffineTransformMake(1, 0, 0.5, 1, 0, 0)},
        {"shear-b", CGAffineTransformMake(1, 0.5, 0, 1, 0, 0)},
        {"rotated-scale", CGAffineTransformScale(CGAffineTransformMakeRotation(pi / 6), 2, 3)},
        {"scaled-rotation", CGAffineTransformRotate(CGAffineTransformMakeScale(2, 3), pi / 6)},
        {"general", CGAffineTransformMake(2, 3, 5, 7, 11, 13)},
        {"general-flipped", CGAffineTransformMake(2, 3, 5, 7.75, 11, 13)},
        {"zero", CGAffineTransformMake(0, 0, 0, 0, 1, 2)},
        {"rank-1", CGAffineTransformMake(1, 2, 2, 4, 5, 6)},
        {"zero-first-row", CGAffineTransformMake(0, 0, 3, 4, 5, 6)},
        {"nan-a", CGAffineTransformMake(NAN, 0, 0, 1, 0, 0)},
        {"inf-a", CGAffineTransformMake(INFINITY, 0, 0, 1, 0, 0)},
    };
    static const struct {
        const char *name;
        CGAffineTransformComponents c;
    } made[] = {
        {"made-neutral", {{1, 1}, 0, 0, {0, 0}}},
        {"made-scale", {{2, 3}, 0, 0, {0, 0}}},
        {"made-shear", {{1, 1}, 0.5, 0, {0, 0}}},
        {"made-rotation", {{1, 1}, 0, 3.14159265358979323846 / 6, {0, 0}}},
        {"made-translation", {{1, 1}, 0, 0, {5, 7}}},
        {"made-scale-shear", {{2, 3}, 0.5, 0, {0, 0}}},
        {"made-scale-rotation", {{2, 3}, 0, 3.14159265358979323846 / 6, {0, 0}}},
        {"made-shear-rotation", {{1, 1}, 0.5, 3.14159265358979323846 / 6, {0, 0}}},
        {"made-all", {{2, 3}, 0.5, 3.14159265358979323846 / 6, {5, 7}}},
        {"made-negative-scale", {{-2, 3}, 0.5, 1, {5, 7}}},
        {"made-zero-scale", {{0, 0}, 0.5, 1, {5, 7}}},
        {"made-nan-shear", {{2, 3}, NAN, 1, {5, 7}}},
    };
    char a[256], b[256];

    if (__builtin_available(macOS 13.0, *)) {
        for (size_t i = 0; i < COUNT(cases); i++) {
            CGAffineTransformComponents c = CGAffineTransformDecompose(cases[i].t);
            probe_note("transform-decompose", "case=%s in=%s", cases[i].name,
                       cg_transform(a, cases[i].t));
            note_components(cases[i].name, "out=components", c);
            probe_note("transform-decompose", "case=%s remade=%s", cases[i].name,
                       cg_transform(b, CGAffineTransformMakeWithComponents(c)));
        }
        for (size_t i = 0; i < COUNT(made); i++) {
            CGAffineTransform t = CGAffineTransformMakeWithComponents(made[i].c);
            note_components(made[i].name, "in=components", made[i].c);
            probe_note("transform-decompose", "case=%s transform=%s", made[i].name,
                       cg_transform(a, t));
            note_components(made[i].name, "out=decomposed-again", CGAffineTransformDecompose(t));
        }
    }
    else {
        probe_note("transform-decompose", "case=unavailable");
    }
}

int main(int argc, char **argv)
{
    probe_enter(argc, argv);
    fill_table();
    check_make();
    check_unary();
    check_inset_offset();
    check_pairs();
    check_contains_point();
    check_divide();
    check_equal();
    check_dictionary();
    check_transform_make();
    check_transform_op();
    check_transform_invert();
    check_transform_is();
    check_transform_apply();
    check_transform_decompose();
    return 0;
}
