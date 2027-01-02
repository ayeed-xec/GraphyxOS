// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include "dither.h"

#include "../blend/kernels.h"

// Made by the void-and-cluster method (R. Ulichney, "The void-and-cluster method for dither array
// generation", 1993) on a torus with a Gaussian of 1.5 pixels: each number once, and the pixels
// below any threshold are spread evenly.
const uint8_t dither_matrix[DITHER_SIDE][DITHER_SIDE] = {
    {201, 179, 42, 101, 147, 33, 237, 12, 217, 139, 229, 126, 34, 234, 163, 57},
    {23, 140, 212, 16, 226, 80, 135, 59, 159, 24, 102, 174, 87, 142, 14, 112},
    {231, 94, 63, 118, 165, 206, 105, 185, 89, 191, 49, 249, 65, 207, 183, 79},
    {48, 172, 247, 192, 52, 5, 254, 37, 233, 117, 219, 0, 129, 41, 243, 151},
    {215, 11, 127, 32, 150, 77, 128, 170, 17, 74, 143, 167, 198, 100, 26, 124},
    {106, 161, 86, 232, 107, 181, 220, 56, 153, 209, 29, 85, 54, 223, 176, 67},
    {187, 44, 208, 64, 203, 20, 93, 120, 240, 104, 182, 252, 113, 149, 7, 235},
    {30, 253, 138, 1, 160, 248, 39, 196, 10, 68, 43, 133, 22, 213, 92, 130},
    {73, 98, 177, 115, 50, 132, 70, 168, 144, 205, 227, 166, 78, 195, 53, 158},
    {199, 19, 221, 82, 230, 184, 96, 236, 27, 90, 121, 3, 242, 35, 178, 238},
    {119, 148, 45, 193, 25, 152, 6, 211, 114, 47, 188, 154, 99, 141, 110, 9},
    {62, 245, 164, 108, 69, 244, 123, 60, 175, 251, 72, 218, 58, 228, 83, 210},
    {136, 91, 15, 216, 137, 36, 200, 84, 146, 13, 134, 31, 202, 18, 171, 40},
    {189, 225, 55, 173, 88, 224, 156, 21, 186, 222, 109, 81, 180, 116, 255, 155},
    {103, 28, 125, 204, 2, 111, 51, 246, 97, 38, 162, 241, 145, 46, 71, 4},
    {239, 76, 157, 250, 66, 190, 169, 122, 75, 197, 61, 8, 194, 95, 214, 131},
};

const uint8_t dither_none[DITHER_SIDE] = {128, 128, 128, 128, 128, 128, 128, 128,
                                          128, 128, 128, 128, 128, 128, 128, 128};

// A flat loop over blocks of one turn of the pattern, which a compiler makes vectors of.
static inline __attribute__((always_inline)) void dither(const uint16_t *restrict values,
                                                         const uint8_t *thresholds, int32_t x,
                                                         size_t count, uint8_t *restrict pixels)
{
    enum { PART = DITHER_SIDE * 4 };
    uint16_t each[PART];
    size_t at = 0;

    for (size_t i = 0; i < PART; i++)
        each[i] = thresholds[((size_t)x + i / 4) % DITHER_SIDE];
    for (; at + PART <= 4 * count; at += PART)
        for (size_t i = 0; i < PART; i++)
            pixels[at + i] = (uint8_t)((values[at + i] + each[i]) >> 8);
    for (size_t i = 0; at + i < 4 * count; i++)
        pixels[at + i] = (uint8_t)((values[at + i] + each[i]) >> 8);
}

void dither_pixels_plain(const uint16_t *restrict values, const uint8_t *thresholds, int32_t x,
                         size_t count, uint8_t *restrict pixels)
{
    dither(values, thresholds, x, count, pixels);
}

#if defined(__x86_64__)
__attribute__((target("avx2"))) static void dither_avx2(const uint16_t *restrict values,
                                                        const uint8_t *thresholds, int32_t x,
                                                        size_t count, uint8_t *restrict pixels)
{
    dither(values, thresholds, x, count, pixels);
}
#endif

void dither_pixels(const uint16_t *restrict values, const uint8_t *thresholds, int32_t x,
                   size_t count, uint8_t *restrict pixels)
{
#if defined(__x86_64__)
    if (blend_kernels_best() == &blend_kernels_avx2) {
        dither_avx2(values, thresholds, x, count, pixels);
        return;
    }
#endif
    dither_pixels_plain(values, thresholds, x, count, pixels);
}
