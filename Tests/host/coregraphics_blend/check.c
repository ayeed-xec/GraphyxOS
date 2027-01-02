// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Host test for src/blend: the formulas of blend.h written again with exact rounding, and every
// SIMD table of this machine against the scalar form.

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "blend.h"
#include "kernels.h"
#if defined(__aarch64__)
#include "neon_div255.h"
#endif

static unsigned long checks;

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        checks++;                                                                                  \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                        \
            exit(1);                                                                               \
        }                                                                                          \
    } while (0)

static const enum pixel_format formats[] = {PIXEL_ALPHA8, PIXEL_GRAY8, PIXEL_GRAYA8, PIXEL_RGBA8};
static const enum blend_mode modes[] = {BLEND_NORMAL, BLEND_COPY, BLEND_CLEAR};
enum { FORMATS = 4, MODES = 3 };

static const uint8_t edges[] = {0, 1, 127, 128, 129, 254, 255};
enum { EDGES = sizeof edges };

static uint64_t random_state = 1;

static uint32_t next_random(void)
{
    random_state = random_state * 6364136223846793005u + 1442695040888963407u;
    return (uint32_t)(random_state >> 33);
}

// Half of the bytes are boundary values.
static uint8_t random_byte(void)
{
    uint32_t r = next_random();
    return r & 1 ? edges[(r >> 1) % EDGES] : (uint8_t)(r >> 8);
}

// The tables this machine can run.
static const struct blend_kernels *tables[2];
static int table_count;

static void find_tables(void)
{
#if defined(__x86_64__)
    tables[table_count++] = &blend_kernels_sse2;
    if (blend_has_avx2())
        tables[table_count++] = &blend_kernels_avx2;
    else
        printf("coregraphics_blend: PARTIAL SKIP AVX2: this machine has none\n");
#elif defined(__aarch64__)
    tables[table_count++] = &blend_kernels_neon;
#endif
}

// The reference. exact[a][b] is a b / 255 to the nearest: floor(a b / 255 + 1 / 2).
static uint8_t exact[256][256];

static void make_reference(void)
{
    for (int a = 0; a < 256; a++)
        for (int b = 0; b < 256; b++)
            exact[a][b] = (uint8_t)((2 * a * b + 255) / 510);
}

// blend.h's formulas with whole divisions, as the Mac's lines gave them.
static uint8_t reference(enum blend_mode mode, size_t size, int s, int a, int k, int d)
{
    if (mode == BLEND_CLEAR)
        return exact[d][255 - k];
    if (mode == BLEND_NORMAL && size == 1)
        return (uint8_t)((s * k + 254) / 255 + d * (255 - (a * k + 254) / 255) / 255);
    if (mode == BLEND_NORMAL && a < 255)
        return (uint8_t)((s * k + d * (255 - exact[a][k]) + 127) / 255);
    return (uint8_t)((s * k + d * (255 - k)) / 255);
}

static size_t pixel_size(enum pixel_format format)
{
    switch (format) {
    case PIXEL_ALPHA8:
    case PIXEL_GRAY8:
        return 1;
    case PIXEL_GRAYA8:
        return 2;
    default:
        return 4;
    }
}

// What the span should leave in a whole surface.
static void reference_span(const struct blend_paint *paint, const struct span *span, uint8_t *bytes)
{
    const struct surface *surface = paint->surface;
    size_t size = pixel_size(surface->format);

    for (int i = 0; i < span->length; i++) {
        uint8_t *p = bytes + (size_t)span->y * surface->row + (size_t)(span->x + i) * size;
        int k = span->mask ? span->mask[i] : span->coverage;

        for (size_t c = 0; c < size; c++)
            p[c] =
                reference(paint->mode, size, paint->source.pixel[c], paint->source.alpha, k, p[c]);
    }
}

// Paints copies of `before` by every form and compares all `size` bytes with `want`. The copies
// lie `align` bytes after a 64-byte boundary and end where their allocation ends.
static bool all_forms_give(const struct blend_paint *paint, const struct span *span,
                           const uint8_t *before, const uint8_t *want, size_t size, size_t align)
{
    bool right = true;

    for (int form = -2; form < table_count; form++) {
        uint8_t *memory = NULL, *bytes;
        struct surface surface = *paint->surface;
        struct blend_paint copy = *paint;

        if (posix_memalign((void **)&memory, 64, align + size) != 0)
            abort();
        bytes = memory + align;
        memcpy(bytes, before, size);
        surface.bytes = bytes;
        copy.surface = &surface;
        if (form == -2)
            blend_span_scalar(&copy, span);
        else if (form == -1)
            blend_span(&copy, span);
        else
            blend_span_with(tables[form], &copy, span);
        right = right && memcmp(bytes, want, size) == 0;
        free(memory);
    }
    return right;
}

static void check_mul(void)
{
    bool right = true;

    for (uint32_t a = 0; a < 256; a++)
        for (uint32_t b = 0; b < 256; b++)
            right = right && blend_mul(a, b) == exact[a][b];
    CHECK(right);
    right = true;
    for (uint32_t a = 0; a < 256; a++)
        for (uint32_t b = 0; b < 256; b++)
            right = right && blend_mul_up(a, b) == (a * b + 254) / 255;
    CHECK(right);
    right = true;
    for (uint32_t x = 0; x <= 65279; x++)
        right = right && blend_div255(x) == x / 255;
    CHECK(right);
    right = true;
#if defined(__aarch64__)
    for (uint32_t x = 0; x <= 65279; x++)
        right = right && vget_lane_u8(div255(vdupq_n_u16((uint16_t)x)), 0) == x / 255;
#endif
    CHECK(right);
}

static void check_source(void)
{
    struct surface surface = {NULL, 0, 0, 0, PIXEL_RGBA8, {2, 1, 0, 3}};
    const double wild[3] = {NAN, INFINITY, -INFINITY}, more[3] = {1.5, -1, 0.5};
    struct blend_source s;
    bool gray = true, gray_alpha = true, rgba = true, alpha_only = true;

    // round(i / 255 * j / 255 * 255) has no ties, so the exact product says all of it.
    for (int i = 0; i < 256; i++)
        for (int j = 0; j < 256; j++) {
            double color[3] = {i / 255.0, (255 - i) / 255.0, 1}, alpha = j / 255.0;

            surface.format = PIXEL_GRAY8;
            s = blend_source_make(&surface, color, alpha);
            gray = gray && s.pixel[0] == exact[i][j] && s.alpha == j;
            for (uint8_t last = 0; last < 2; last++) { // the alpha first, and last
                surface.format = PIXEL_GRAYA8;
                surface.position[0] = !last;
                surface.position[3] = last;
                s = blend_source_make(&surface, color, alpha);
                gray_alpha = gray_alpha && s.pixel[!last] == exact[i][j] && s.pixel[last] == j &&
                             s.alpha == j;
            }
            surface.position[0] = 2;
            surface.position[3] = 3;
            surface.format = PIXEL_ALPHA8;
            s = blend_source_make(&surface, color, alpha);
            alpha_only = alpha_only && s.pixel[0] == j && s.alpha == j;
            surface.format = PIXEL_RGBA8;
            s = blend_source_make(&surface, color, alpha);
            rgba = rgba && s.pixel[2] == exact[i][j] && s.pixel[1] == exact[255 - i][j] &&
                   s.pixel[0] == j && s.pixel[3] == j && s.alpha == j;
        }
    CHECK(gray);
    CHECK(gray_alpha);
    CHECK(alpha_only);
    CHECK(rgba);

    surface.format = PIXEL_RGBA8;
    s = blend_source_make(&surface, wild, 1);
    CHECK(s.pixel[2] == 0 && s.pixel[1] == 255 && s.pixel[0] == 0 && s.pixel[3] == 255);
    s = blend_source_make(&surface, more, 1e308);
    CHECK(s.pixel[2] == 255 && s.pixel[1] == 0 && s.pixel[0] == 128 && s.alpha == 255);
    s = blend_source_make(&surface, more, NAN);
    CHECK(s.pixel[2] == 0 && s.pixel[0] == 0 && s.pixel[3] == 0 && s.alpha == 0);
    s = blend_source_make(&surface, more, -INFINITY);
    CHECK(s.pixel[2] == 0 && s.pixel[0] == 0 && s.pixel[3] == 0 && s.alpha == 0);
    // The product is rounded once: 0.5 * 0.5 * 255 = 63.75, where 128 / 255 would give 64.25.
    s = blend_source_make(&surface, (const double[3]){0.5, 0.01, 0}, 0.5);
    CHECK(s.pixel[2] == 64 && s.pixel[1] == 1 && s.alpha == 128);
}

// Every format and mode at every order of the channels, over all boundary values of source,
// alpha, coverage and destination. A source has no byte above its alpha.
static void check_formulas(void)
{
    for (int order = 0; order < 24; order++) {
        uint8_t position[4] = {0, 1, 2, 3};

        // The order-th permutation.
        for (int i = 0, rest = order, radix = 6; i < 3; rest %= radix, radix /= 3 - i, i++) {
            int pick = i + rest / radix;
            uint8_t taken = position[pick];
            memmove(position + i + 1, position + i, (size_t)(pick - i));
            position[i] = taken;
        }
        for (int f = 0; f < FORMATS; f++)
            for (int m = 0; m < MODES; m++) {
                bool right = true;

                for (int n = 0; n < EDGES * EDGES * EDGES; n++) {
                    enum { WIDTH = EDGES };
                    uint8_t before[4 * WIDTH], want[4 * WIDTH];
                    size_t size = pixel_size(formats[f]);
                    struct surface surface = {NULL, size * WIDTH, WIDTH, 1, formats[f], {0}};
                    struct blend_paint paint = {&surface, {{0}, 0}, modes[m]};
                    struct span span = {0, 0, WIDTH, edges[n / EDGES / EDGES], NULL};

                    memcpy(surface.position, position, sizeof position);
                    paint.source.alpha = edges[n / EDGES % EDGES];
                    for (int c = 0; c < 4; c++)
                        paint.source.pixel[position[c]] =
                            exact[edges[(n + c) % EDGES]][paint.source.alpha];
                    for (size_t i = 0; i < sizeof before; i++)
                        before[i] = edges[(i / size + i % size * 2) % EDGES];
                    memcpy(want, before, sizeof want);
                    reference_span(&paint, &span, want);
                    right = right && all_forms_give(&paint, &span, before, want, size * WIDTH, 0);
                }
                CHECK(right);
            }
    }
}

// One-byte formats: every destination with every coverage for every source alpha, as masks and
// as constant coverage. That is every input there is when the value is the alpha (PIXEL_ALPHA8);
// for gray a second value below the alpha follows.
static void check_one_byte(void)
{
    static uint8_t before[65536], want[65536], mask[65536], bytes[65536];

    for (int i = 0; i < 65536; i++) {
        before[i] = (uint8_t)i;
        mask[i] = (uint8_t)(i >> 8);
    }
    for (int f = 0; f < 2; f++)
        for (int m = 0; m < MODES; m++) {
            bool masks = true, constants = true;

            for (int alpha = 0; alpha < 256; alpha++) {
                struct surface surface = {bytes, 256, 65536, 1, formats[f], {0}};
                struct blend_paint paint = {&surface, {{0}, (uint8_t)alpha}, modes[m]};
                int s = formats[f] == PIXEL_GRAY8 ? alpha * 5 / 7 : alpha;

                paint.source.pixel[0] = (uint8_t)s;
                for (int i = 0; i < 65536; i++)
                    want[i] = reference(modes[m], 1, s, alpha, mask[i], before[i]);
                for (int form = -1; form < table_count; form++) {
                    struct span whole = {0, 0, 65536, 255, mask};

                    memcpy(bytes, before, sizeof bytes);
                    if (form < 0)
                        blend_span_scalar(&paint, &whole);
                    else
                        blend_span_with(tables[form], &paint, &whole);
                    masks = masks && memcmp(bytes, want, sizeof bytes) == 0;

                    memcpy(bytes, before, sizeof bytes);
                    for (int k = 0; k < 256; k++) {
                        struct span row = {k, 0, 256, (uint8_t)k, NULL};
                        if (form < 0)
                            blend_span_scalar(&paint, &row);
                        else
                            blend_span_with(tables[form], &paint, &row);
                    }
                    constants = constants && memcmp(bytes, want, sizeof bytes) == 0;
                }
            }
            CHECK(masks);
            CHECK(constants);
        }
}

// All lengths and alignments, with guard bytes on both sides.
static void check_lengths(void)
{
    enum { GUARD = 32, LONGEST = 130, SIZE = 2 * GUARD + 4 * LONGEST };

    for (int f = 0; f < FORMATS; f++)
        for (int m = 0; m < MODES; m++)
            for (int kind = 0; kind < 3; kind++) { // full, constant, mask
                bool right = true;

                for (int length = 0; length <= LONGEST; length++)
                    for (size_t align = 0; align < 32; align++) {
                        uint8_t before[SIZE], want[SIZE], mask[LONGEST + 32];
                        size_t size = pixel_size(formats[f]);
                        size_t used = 2 * GUARD + (size_t)length * size;
                        struct surface surface = {NULL, used,       GUARD + LONGEST,
                                                  1,    formats[f], {2, 1, 0, 3}};
                        struct blend_paint paint = {&surface, {{0}, random_byte()}, modes[m]};
                        struct span span = {0, (int32_t)(GUARD / size), length, 255, NULL};

                        for (size_t i = 0; i < used; i++)
                            before[i] = random_byte();
                        for (size_t i = 0; i < sizeof mask; i++)
                            mask[i] = random_byte();
                        if (kind == 0 && align % 2)
                            paint.source.alpha = 255; // the fill
                        for (int c = 0; c < 4; c++)
                            paint.source.pixel[c] = exact[random_byte()][paint.source.alpha];
                        if (kind == 1)
                            span.coverage = (uint8_t)(random_byte() | 1);
                        if (kind == 2)
                            span.mask = mask + next_random() % 32;
                        memcpy(want, before, used);
                        reference_span(&paint, &span, want);
                        right = right && all_forms_give(&paint, &span, before, want, used, align);
                    }
                CHECK(right);
            }
}

// Rows of any size, also odd ones, where the pixels of most rows are not aligned.
static void check_rows(void)
{
    enum { WIDTH = 37, HEIGHT = 7 };

    for (int f = 0; f < FORMATS; f++)
        for (size_t extra = 0; extra < 8; extra++) {
            uint8_t before[(4 * WIDTH + 8) * HEIGHT], want[sizeof before], mask[WIDTH];
            size_t row = WIDTH * pixel_size(formats[f]) + extra;
            struct surface surface = {NULL, row, WIDTH, HEIGHT, formats[f], {1, 2, 3, 0}};
            bool right = true;

            for (int run = 0; run < 300; run++) {
                struct blend_paint paint = {&surface, {{0}, random_byte()}, modes[run % MODES]};
                int x = (int)(next_random() % WIDTH);
                struct span span = {(int)(next_random() % HEIGHT), x,
                                    1 + (int)(next_random() % (uint32_t)(WIDTH - x)),
                                    (uint8_t)(random_byte() | 1), NULL};

                for (int c = 0; c < 4; c++)
                    paint.source.pixel[c] = exact[random_byte()][paint.source.alpha];
                for (size_t i = 0; i < sizeof before; i++)
                    before[i] = random_byte();
                for (size_t i = 0; i < sizeof mask; i++)
                    mask[i] = random_byte();
                if (run % 2) {
                    span.mask = mask;
                    span.coverage = 255;
                }
                memcpy(want, before, sizeof want);
                reference_span(&paint, &span, want);
                right = right && all_forms_give(&paint, &span, before, want, row * HEIGHT, 0);
            }
            CHECK(right);
        }
}

// A row of pixels: what reference() says for each pixel with its own source and alpha.
static bool row_forms_give(const struct surface *surface, enum blend_mode mode,
                           const struct span *span, const struct blend_row *row,
                           const uint8_t *before, size_t size)
{
    size_t pixel = pixel_size(surface->format);
    bool right = true;
    uint8_t *want = malloc(size), *bytes = malloc(size);

    if (!want || !bytes)
        abort();
    memcpy(want, before, size);
    for (size_t i = 0; i < (size_t)span->length; i++) {
        uint8_t *p = want + (size_t)span->y * surface->row + ((size_t)span->x + i) * pixel;
        int k = span->mask ? span->mask[i] : span->coverage;
        int a = surface->format == PIXEL_ALPHA8  ? row->pixels[i]
                : surface->format == PIXEL_GRAY8 ? row->alpha[i]
                                                 : row->pixels[i * pixel + surface->position[3]];
        for (size_t c = 0; c < pixel; c++)
            p[c] = reference(mode, pixel, row->pixels[i * pixel + c], a, k, p[c]);
    }
    for (int form = -2; form < table_count; form++) {
        struct surface copy = *surface;

        copy.bytes = bytes;
        memcpy(bytes, before, size);
        if (form == -2)
            blend_row_scalar(&copy, mode, span, row);
        else if (form == -1)
            blend_row(&copy, mode, span, row);
        else
            blend_row_with(tables[form], &copy, mode, span, row);
        right = right && memcmp(bytes, want, size) == 0;
    }
    free(want);
    free(bytes);
    return right;
}

// Every alpha with every coverage and destination, in every format; the colour is a part of the
// alpha that changes with it.
static void check_row_values(void)
{
    enum { COUNT = 65536 };
    static uint8_t before[4 * COUNT], pixels[4 * COUNT], alphas[COUNT], mask[COUNT];

    for (int i = 0; i < COUNT; i++)
        mask[i] = (uint8_t)(i >> 8);
    for (int f = 0; f < FORMATS; f++)
        for (int m = 0; m < MODES; m++) {
            size_t size = pixel_size(formats[f]);
            uint8_t last = (uint8_t)(size - 1);
            struct surface surface = {NULL, size * COUNT, COUNT, 1, formats[f], {0, 1, 2, last}};
            bool right = true;

            for (int alpha = 0; alpha < 256; alpha++) {
                struct blend_row row = {pixels, alphas, alpha == 255};
                struct span span = {0, 0, COUNT, 255, mask};

                memset(alphas, alpha, sizeof alphas);
                for (size_t i = 0; i < COUNT * size; i++) {
                    bool is_alpha = formats[f] != PIXEL_GRAY8 && i % size == last;
                    before[i] = (uint8_t)(i / size + i % size * 85);
                    pixels[i] = is_alpha ? (uint8_t)alpha
                                         : exact[((size_t)alpha * 7 + i * 31) % 256][alpha];
                }
                right =
                    right && row_forms_give(&surface, modes[m], &span, &row, before, COUNT * size);
            }
            CHECK(right);
        }
}

// Every pixel with an alpha of its own, at all lengths and starts, with what lies around the span
// unchanged. The rows end where their allocations end, so that reading further is found.
static void check_row_lengths(void)
{
    enum { WIDTH = 300 };
    static const uint8_t orders[3][4] = {{0, 1, 2, 3}, {2, 1, 0, 3}, {1, 2, 3, 0}};

    for (int f = 0; f < FORMATS; f++)
        for (int m = 0; m < MODES; m++)
            for (int kind = 0; kind < 4; kind++) { // full, constant, mask, opaque with a mask
                size_t size = pixel_size(formats[f]), bytes = 2 * size * WIDTH + 1;
                bool right = true;

                for (int length = 0; length < WIDTH; length++) {
                    size_t count = (size_t)length;
                    uint8_t *before = malloc(bytes), *pixels = malloc(count * size + 1);
                    uint8_t *alphas = malloc(count + 1), *mask = malloc(count + 1);
                    struct surface surface = {NULL, size * WIDTH + 1, WIDTH, 2, formats[f], {0}};
                    struct span span = {1, (int32_t)(next_random() % (uint32_t)(WIDTH - length)),
                                        length, 255, NULL};
                    struct blend_row row = {pixels + 1, alphas + 1, kind == 3};

                    if (!before || !pixels || !alphas || !mask)
                        abort();
                    memcpy(surface.position, orders[length % 3], 4);
                    if (size == 2) {
                        surface.position[0] = length & 1;
                        surface.position[3] = !(length & 1);
                    }
                    for (size_t i = 0; i < bytes; i++)
                        before[i] = random_byte();
                    for (size_t i = 0; i < count; i++) {
                        uint8_t a = kind == 3 ? 255 : random_byte();

                        alphas[i + 1] = a;
                        mask[i + 1] = random_byte();
                        for (size_t c = 0; c < size; c++)
                            pixels[i * size + c + 1] = exact[random_byte()][a];
                        if (size == 1 && formats[f] == PIXEL_ALPHA8)
                            pixels[i + 1] = a;
                        else if (size > 1)
                            pixels[i * size + surface.position[3] + 1] = a;
                    }
                    if (kind == 1)
                        span.coverage = (uint8_t)(random_byte() | 1);
                    if (kind >= 2)
                        span.mask = mask + 1;
                    right = right && row_forms_give(&surface, modes[m], &span, &row, before,
                                                    surface.row * 2 - 1);
                    free(before);
                    free(pixels);
                    free(alphas);
                    free(mask);
                }
                CHECK(right);
            }
}

static void check_choice(void)
{
    const struct blend_kernels *best = blend_kernels_best();

    CHECK(best == (table_count ? tables[table_count - 1] : NULL));
    CHECK(blend_kernels_best() == best);
}

int main(void)
{
    find_tables();
    make_reference();
    check_mul();
    check_source();
    check_formulas();
    check_one_byte();
    check_lengths();
    check_rows();
    check_row_values();
    check_row_lengths();
    check_choice();
    printf("coregraphics_blend: %lu checks, 0 failed\n", checks);
    return 0;
}
