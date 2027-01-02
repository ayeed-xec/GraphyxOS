// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The GRAPHYX Authors

// Any cookie, and any packets: the decoder ends, stays in its memory, and gives numbers. The first
// byte chooses channels and rate, and each packet follows two bytes with its length.

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "audio_aac.h"
#ifdef SEEDS
#include "../aac/encoder.h"
#endif

#define HAVE(condition)                                                                            \
    do {                                                                                           \
        if (!(condition)) {                                                                        \
            printf("line %d: " #condition "\n", __LINE__);                                         \
            abort();                                                                               \
        }                                                                                          \
    } while (0)

static const uint32_t hertz[16] = {96000, 88200, 64000, 48000, 44100, 32000, 24000, 22050,
                                   16000, 12000, 11025, 8000,  7350,  37800, 1,     192000};

int LLVMFuzzerTestOneInput(const uint8_t *bytes, size_t size);
int LLVMFuzzerTestOneInput(const uint8_t *bytes, size_t size)
{
    struct audio_aac_info info;
    if (audio_aac_read_info(bytes, size, &info)) {
        HAVE(info.channels > 0 && info.channels <= AUDIO_AAC_CHANNELS && info.rate > 0);
    }
    if (size == 0) {
        return 0;
    }
    info = (struct audio_aac_info){
        .object = AUDIO_AAC_LOW, .rate = hertz[bytes[0] >> 4], .config = 1 + (bytes[0] & 15) % 7};
    HAVE(audio_aac_complete(&info));
    const size_t room = (audio_aac_size(&info) + 63) / 64 * 64;
    void *memory = aligned_alloc(64, room);
    const size_t count = (size_t)AUDIO_AAC_FRAMES * info.channels;
    float *samples = malloc(count * sizeof *samples);
    HAVE(memory != NULL && samples != NULL);
    struct audio_aac *aac = audio_aac_init(memory, &info);
    for (size_t at = 1; at + 2 <= size;) {
        size_t length = (size_t)bytes[at] << 8 | bytes[at + 1];
        at += 2;
        length = length < size - at ? length : size - at;
        uint8_t *exact = malloc(length > 0 ? length : 1);
        bool whole;
        HAVE(exact != NULL);
        memcpy(exact, bytes + at, length);
        HAVE(audio_aac_decode(aac, exact, length, samples, &whole) <= length);
        for (size_t i = 0; i < count; i++) {
            HAVE(isfinite(samples[i]));
        }
        free(exact);
        at += length;
    }
    free(samples);
    free(memory);
    return 0;
}

#ifdef SEEDS
static bool save(const char *directory, const char *name, uint32_t number, const void *bytes,
                 size_t size)
{
    char path[1024];
    snprintf(path, sizeof path, "%s/%s%u", directory, name, number);
    FILE *out = fopen(path, "wb");
    return out != NULL && fwrite(bytes, 1, size, out) == size && fclose(out) == 0;
}

int main(int words, char **word)
{
    static uint8_t bytes[65536];
    static const uint8_t cookies[][6] = {{0x12, 0x10},
                                         {0x17, 0x80, 0x2b, 0x11, 0x10},
                                         {0x13, 0x90, 0x56, 0xe5, 0xa0},
                                         {4, 0x80, 15, 0x40}};
    with_noise = true;
    for (uint32_t i = 0; words == 2 && i < 64; i++) {
        static struct pen pen;
        static struct sound sounds[AUDIO_AAC_CHANNELS];
        struct audio_aac_info info = {.object = AUDIO_AAC_LOW, .rate = 44100, .config = 1 + i % 2};
        audio_aac_complete(&info);
        memset(sounds, 0, sizeof sounds);
        size_t at = 1;
        bytes[0] = (uint8_t)(i % 13 << 4 | i % 2);
        for (uint32_t k = 0; k < 3; k++) {
            const size_t size = draw_packet(&pen, &info, &rates[i % 13], sounds);
            bytes[at] = (uint8_t)(size >> 8);
            bytes[at + 1] = (uint8_t)size;
            memcpy(bytes + at + 2, pen.bytes, size);
            at += 2 + size;
        }
        if (!save(word[1], "packets", i, bytes, at) ||
            (i < 4 && !save(word[1], "cookie", i, cookies[i], sizeof cookies[i]))) {
            return 1;
        }
    }
    return words != 2;
}
#endif
