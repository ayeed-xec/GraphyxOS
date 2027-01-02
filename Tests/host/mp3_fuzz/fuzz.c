// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Any packets after one another, as libaudiofile finds them, or the whole input as one packet when
// it finds none: the decoder ends, stays in its memory, and gives every packet its frames.

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "audio_mp3.h"
#include "audio_packets.h"
#ifdef SEEDS
#include "../mp3/packets.h"
#endif

#define HAVE(condition)                                                                            \
    do {                                                                                           \
        if (!(condition)) {                                                                        \
            printf("line %d: " #condition "\n", __LINE__);                                         \
            abort();                                                                               \
        }                                                                                          \
    } while (0)

struct input {
    const uint8_t *bytes;
    size_t size;
};

static ptrdiff_t read_input(void *context, uint64_t place, void *bytes, size_t count)
{
    const struct input *input = context;
    const size_t left = place < input->size ? input->size - (size_t)place : 0;
    const size_t some = left < count ? left : count;
    if (some > 0) {
        memcpy(bytes, input->bytes + place, some);
    }
    return (ptrdiff_t)some;
}

static uint32_t decode(struct audio_mp3 *decoder, const uint8_t *bytes, size_t size,
                       uint32_t channels)
{
    uint8_t *exact = malloc(size > 0 ? size : 1);
    float *samples = malloc(AUDIO_MP3_FRAMES * 2 * sizeof *samples);
    bool whole;
    HAVE(exact != NULL && samples != NULL);
    memcpy(exact, bytes, size);
    const uint32_t frames = audio_mp3_decode(decoder, exact, size, channels, samples, &whole);
    HAVE(frames <= AUDIO_MP3_FRAMES && (!whole || frames > 0));
    for (size_t i = 0; i < (size_t)frames * channels; i++) {
        HAVE(whole ? isfinite(samples[i]) : samples[i] == 0);
    }
    free(samples);
    free(exact);
    return frames;
}

int LLVMFuzzerTestOneInput(const uint8_t *bytes, size_t size);
int LLVMFuzzerTestOneInput(const uint8_t *bytes, size_t size)
{
    struct input input = {bytes, size};
    struct audio_mp3 decoder = {0};
    struct audio_file file;
    const uint32_t channels = 1 + size % 2;
    if (audio_file_open(&file, (struct audio_store){.context = &input, .read = read_input}, size) !=
            AUDIO_FILE_OK ||
        file.description.format_id == AUDIO_ID_AAC || file.description.bytes_per_frame != 0) {
        decode(&decoder, bytes, size, channels);
        return 0;
    }
    struct audio_packet packet = {0};
    for (int i = 0; i < 64 && audio_file_next_packet(&file, &packet); i++) {
        const uint32_t frames = decode(&decoder, bytes + packet.place, packet.bytes, channels);
        HAVE(frames == packet.frames || file.type == AUDIO_FILE_CAF ||
             file.type == AUDIO_FILE_MPEG4 || file.type == AUDIO_FILE_M4A ||
             file.type == AUDIO_FILE_M4B || packet.bytes > 2304);
    }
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

int main(int count, char **words)
{
    static const uint32_t lines[][2] = {{20, 20}, {33, 100}, {250, 64}, {401, 11}};
    for (uint32_t i = 0; count == 2 && i < 8; i++) {
        uint8_t packets[5 * PACKET] = {0}, old[4 * PACKET1] = {0}, second[4 * 626] = {0};
        make_layer3(packets, 4, 1 + i % 2, lines[i / 2], 200, i * 5);
        for (uint32_t k = 0; k < 4; k++) {
            make_layer1(old + (size_t)k * PACKET1, 1 + i * 3);
            uint8_t *p = second + (size_t)k * 626;
            for (uint32_t b = 4; b < 626; b++) {
                p[b] = (uint8_t)(b * (i + 3) + k);
            }
            p[0] = 0xff;
            p[1] = 0xfd;
            p[2] = 0xa0;
            p[3] = (uint8_t)(i << 4);
        }
        if (!save(words[1], "three", i, packets, sizeof packets - PACKET) ||
            !save(words[1], "one", i, old, sizeof old) ||
            !save(words[1], "two", i, second, sizeof second)) {
            return 1;
        }
    }
    return count != 2;
}
#endif
