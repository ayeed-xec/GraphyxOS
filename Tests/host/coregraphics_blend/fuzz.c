// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Fuzzer for src/blend: any colour, span and pixels give the same bytes by blend_span, by every
// table of this machine and by the scalar form.

#include <stdlib.h>
#include <string.h>

#include "blend.h"
#include "kernels.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    enum { WIDTH = 64, HEIGHT = 3, ROW = 4 * WIDTH + 1, HEADER = 8 + 4 * sizeof(double) };
    static const struct blend_kernels *const tables[] = {
#if defined(__x86_64__)
        &blend_kernels_sse2, &blend_kernels_avx2
#elif defined(__aarch64__)
        &blend_kernels_neon
#endif
    };
    uint8_t want[ROW * HEIGHT], bytes[ROW * HEIGHT], start[ROW * HEIGHT], mask[WIDTH];
    double color[4];

    if (size < HEADER)
        return 0;
    memcpy(color, data + 8, sizeof color);
    for (size_t i = 0; i < sizeof start; i++)
        start[i] = (uint8_t)(data[i % size] + i);
    for (size_t i = 0; i < sizeof mask; i++)
        mask[i] = data[(i + HEADER) % size];

    struct surface surface = {want, ROW, WIDTH, HEIGHT, (enum pixel_format)(data[0] % 4), {0}};
    for (int c = 0; c < 4; c++) { // a rotation, or its mirror image
        surface.position[c] = (uint8_t)((data[1] & 4 ? 3 - c : c) + data[1]) & 3;
        if (surface.format == PIXEL_GRAYA8) // 0 and 3 are the ones that count, and they differ
            surface.position[c] &= 1;
    }
    struct blend_paint paint = {&surface, blend_source_make(&surface, color, color[3]),
                                (enum blend_mode)(data[2] % 3)};
    struct span span = {data[3] % HEIGHT, data[4] % WIDTH, 0, data[6], NULL};
    span.length = data[5] % (WIDTH - span.x + 1);
    if (data[7] & 1)
        span.mask = mask;

    memcpy(want, start, sizeof want);
    blend_span_scalar(&paint, &span);
    surface.bytes = bytes;
    memcpy(bytes, start, sizeof bytes);
    blend_span(&paint, &span);
    if (memcmp(bytes, want, sizeof want) != 0)
        abort();
    for (size_t t = 0; t < sizeof tables / sizeof tables[0]; t++) {
#if defined(__x86_64__)
        if (tables[t] == &blend_kernels_avx2 && !blend_has_avx2())
            continue;
#endif
        memcpy(bytes, start, sizeof bytes);
        blend_span_with(tables[t], &paint, &span);
        if (memcmp(bytes, want, sizeof want) != 0)
            abort();
    }
    return 0;
}

#ifdef FUZZ_STANDALONE
int main(void)
{
    uint64_t state = 1;

    for (int run = 0; run < 100000; run++) {
        uint8_t data[96];
        for (size_t i = 0; i < sizeof data; i++) {
            state = state * 6364136223846793005u + 1442695040888963407u;
            data[i] = (uint8_t)(state >> 56);
        }
        LLVMFuzzerTestOneInput(data, sizeof data);
    }
    return 0;
}
#endif
