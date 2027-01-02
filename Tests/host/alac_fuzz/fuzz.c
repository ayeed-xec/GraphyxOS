// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Any cookie and any packet: the decoder ends, stays in its memory, and gives samples that fit
// into the bits it was told. The first 48 bytes are the cookie, the rest is the packet.

#include <stdio.h>
#include <stdlib.h>

#include "audio_alac.h"
#ifdef SEEDS
#include "../alac/encoder.h"
#endif

#define HAVE(condition)                                                                            \
    do {                                                                                           \
        if (!(condition)) {                                                                        \
            printf("line %d: " #condition "\n", __LINE__);                                         \
            abort();                                                                               \
        }                                                                                          \
    } while (0)

enum { COOKIE = 48 };

int LLVMFuzzerTestOneInput(const uint8_t *bytes, size_t size);
int LLVMFuzzerTestOneInput(const uint8_t *bytes, size_t size)
{
    struct audio_alac_info info;
    if (!audio_alac_read_info(bytes, size < COOKIE ? size : COOKIE, &info) || size < COOKIE) {
        return 0;
    }
    int32_t *work = malloc(audio_alac_work(&info) * sizeof *work);
    int32_t *samples = malloc((size_t)info.frames * info.channels * sizeof *samples);
    HAVE(work != NULL && samples != NULL);
    const uint32_t frames = audio_alac_decode(&info, bytes + COOKIE, size - COOKIE, work, samples);
    HAVE(frames <= info.frames);
    for (size_t i = 0; i < (size_t)frames * info.channels; i++) {
        const int64_t half = 1ll << (info.bits - 1);
        HAVE(samples[i] >= -half && samples[i] < half);
    }
    free(samples);
    free(work);
    return 0;
}

#ifdef SEEDS
// Writes what the fuzzer begins with into a directory.
static int write_seeds(const char *directory)
{
    static uint8_t bytes[COOKIE + MOST_BYTES];
    static int32_t samples[MOST_FRAMES * AUDIO_ALAC_CHANNELS];
    for (uint32_t i = 0; i < 64; i++) {
        struct audio_alac_info info = any_info();
        info.frames = 1 + info.frames % 120;
        any_samples(samples, &info, info.frames);
        write_cookie(bytes, &info);
        const size_t size =
            write_packet(bytes + COOKIE, &info, info.frames, samples, info.channels);
        char path[1024];
        snprintf(path, sizeof path, "%s/packet%u", directory, i);
        FILE *out = fopen(path, "wb");
        if (out == NULL || fwrite(bytes, 1, COOKIE + size, out) != COOKIE + size ||
            fclose(out) != 0) {
            return 1;
        }
    }
    return 0;
}

int main(int count, char **words)
{
    return count != 2 || write_seeds(words[1]) != 0;
}
#endif
