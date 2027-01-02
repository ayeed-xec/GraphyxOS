// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Fuzzer for src/color: any values between any two spaces give finite values in range, and the
// same again.

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "color.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    double in[4], out[4], again[4];

    if (size < 2 + sizeof in)
        return 0;
    const struct color_space *from = color_named((enum color_name)(data[0] % COLOR_NAME_COUNT));
    const struct color_space *to = color_named((enum color_name)(data[1] % COLOR_NAME_COUNT));
    memcpy(in, data + 2, sizeof in);
    color_convert(from, in, to, out);
    color_convert(from, in, to, again);
    for (size_t i = 0; i < color_component_count(to); i++) {
        if (!isfinite(out[i]) || (!to->extended && (out[i] < 0 || out[i] > 1)))
            abort();
        if (out[i] != again[i])
            abort();
        if (!isfinite(color_decode(to, in[i])) || !isfinite(color_encode(to, in[i])))
            abort();
    }
    return 0;
}

#ifdef FUZZ_STANDALONE
int main(void)
{
    uint64_t state = 1;

    for (int run = 0; run < 200000; run++) {
        uint8_t data[2 + 4 * sizeof(double)];
        for (size_t i = 0; i < sizeof data; i++) {
            state = state * 6364136223846793005u + 1442695040888963407u;
            data[i] = (uint8_t)(state >> 56);
        }
        LLVMFuzzerTestOneInput(data, sizeof data);
    }
    return 0;
}
#endif
