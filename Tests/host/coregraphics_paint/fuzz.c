// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Fuzzer for src/paint: whatever the numbers are, a place is between 0 and 1, beyond an end
// that goes on, or NaN; its colour is inside the table; and a part of a row is the same as the
// whole.

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "paint/place.h"
#include "paint/ramp.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    enum { COUNT = 40 };
    double n[13], whole[COUNT], part[COUNT], plain[COUNT];
    int32_t x, y;
    struct place place;
    bool made;

    if (size < 12 + sizeof n)
        return 0;
    memcpy(&x, data + 4, sizeof x);
    memcpy(&y, data + 8, sizeof y);
    memcpy(n, data + 12, sizeof n);
    for (int i = 0; i < 13; i++)
        if (data[2] >> (i % 8) & 1) // numbers of a usual size, often whole
            n[i] = (double)(int8_t)data[12 + 8 * i] / (1 + (data[3] & 3));
    if (x > INT32_MAX - COUNT)
        x -= COUNT;

    struct affine matrix = {n[0], n[1], n[2], n[3], n[4], n[5]};
    struct point start = {n[6], n[7]}, end = {n[8], n[9]};
    if (data[0] % 3 == 0)
        made = place_linear(&place, &matrix, start, end, data[1] & 1, data[1] & 2);
    else if (data[0] % 3 == 1)
        made = place_circles(&place, &matrix, start, n[10], end, n[11], data[1] & 1, data[1] & 2);
    else
        made = place_around(&place, &matrix, start, n[12]);
    if (!made)
        return 0;

    size_t colors = ramp_size(place.length);
    if (colors < 16 || colors > RAMP_MOST)
        abort();

    size_t from = data[1] % COUNT, count = COUNT - from;
    place_row(&place, y, x, COUNT, whole);
    place_row(&place, y, x + (int32_t)from, count, part);
    place_row_plain(&place, y, x, COUNT, plain);
    for (size_t i = 0; i < COUNT; i++)
        if (!isnan(whole[i]) && !(place.before && whole[i] == PLACE_BEFORE) &&
            !(place.after && whole[i] == PLACE_AFTER) &&
            !(whole[i] >= 0 && whole[i] <= 1 && ramp_step(whole[i], colors) < (int32_t)colors))
            abort();
    for (size_t i = 0; i < COUNT; i++)
        if (isnan(plain[i]) != isnan(whole[i]) || (!isnan(plain[i]) && plain[i] != whole[i]))
            abort();
    int32_t steps[COUNT], plain_steps[COUNT];
    place_steps(&place, y, x, COUNT, colors, steps);
    place_steps_plain(&place, y, x, COUNT, colors, plain_steps);
    for (size_t i = 0; i < COUNT; i++)
        if (steps[i] != plain_steps[i] || (steps[i] < 0) != isnan(whole[i]) ||
            steps[i] >= (int32_t)colors)
            abort();
    for (size_t i = 0; i < count; i++)
        if (isnan(part[i]) != isnan(whole[from + i]) ||
            (!isnan(part[i]) && part[i] != whole[from + i]))
            abort();
    return 0;
}

#ifdef FUZZ_STANDALONE
int main(void)
{
    uint64_t state = 1;

    for (int run = 0; run < 300000; run++) {
        uint8_t data[116];
        for (size_t i = 0; i < sizeof data; i++) {
            state = state * 6364136223846793005u + 1442695040888963407u;
            data[i] = (uint8_t)(state >> 56);
        }
        LLVMFuzzerTestOneInput(data, sizeof data);
    }
    return 0;
}
#endif
