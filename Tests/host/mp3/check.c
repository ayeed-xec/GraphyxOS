// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// libmp3: packets of each layer with a known sound, packets that lean on those before them, every
// number of channels, and damage. The recordings of ISO 11172-4 are not here, as nobody says under
// which licence they are; Docs/spec/audio-progress.md has what comparing with them gave.

#include "packets.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>

#include "audio_mp3.h"

static unsigned long checks, failures;
#define CHECK(condition, ...)                                                                      \
    do {                                                                                           \
        checks++;                                                                                  \
        if (!(condition)) {                                                                        \
            failures++;                                                                            \
            if (failures <= 20) {                                                                  \
                printf("line %d: ", __LINE__);                                                     \
                printf(__VA_ARGS__);                                                               \
                printf("\n");                                                                      \
            }                                                                                      \
        }                                                                                          \
    } while (0)

#define PACKETS 20u
#define FRAMES (PACKETS * AUDIO_MP3_FRAMES)
static uint8_t packets[(PACKETS + 1) * PACKET];
static float sound[FRAMES * 2], other[FRAMES * 2];

// From memory that ends where the packet does.
static uint32_t decode(struct audio_mp3 *decoder, const uint8_t *bytes, size_t size,
                       uint32_t channels, float *samples, bool *whole)
{
    uint8_t *exact = malloc(size > 0 ? size : 1);
    float *room = malloc(AUDIO_MP3_FRAMES * 2 * sizeof *room);
    if (exact == NULL || room == NULL) {
        abort();
    }
    memcpy(exact, bytes, size);
    const uint32_t frames = audio_mp3_decode(decoder, exact, size, channels, room, whole);
    memcpy(samples, room, (size_t)frames * channels * sizeof *samples);
    free(exact);
    free(room);
    return frames;
}

// How many of the packets were whole.
static uint32_t decode_all(uint32_t first, uint32_t channels, float *samples)
{
    struct audio_mp3 decoder = {0};
    uint32_t good = 0;
    for (uint32_t i = first; i < PACKETS; i++) {
        bool whole;
        CHECK(decode(&decoder, packets + (size_t)i * PACKET, PACKET, channels,
                     samples + (size_t)(i - first) * AUDIO_MP3_FRAMES * channels,
                     &whole) == AUDIO_MP3_FRAMES,
              "the frames of packet %u", i);
        good += whole;
    }
    return good;
}

// The pitch, from how often the sound crosses zero.
static double pitch(const float *samples, uint32_t frames, uint32_t channels)
{
    uint32_t crossed = 0;
    for (uint32_t i = 1; i < frames; i++) {
        crossed += (samples[i * channels] < 0) != (samples[(i - 1) * channels] < 0);
    }
    return crossed * 44100.0 / 2 / frames;
}

static double loudness(const float *samples, uint32_t frames, uint32_t channels)
{
    double sum = 0;
    for (uint32_t i = 0; i < frames; i++) {
        sum += (double)samples[i * channels] * samples[i * channels];
    }
    return sqrt(sum / frames);
}

static void check_layer3(void)
{
    static const uint32_t lines[][2] = {{20, 20}, {33, 100}, {250, 64}, {401, 11}};
    const uint32_t begin = 2 * AUDIO_MP3_FRAMES, length = FRAMES - begin;
    for (uint32_t channels = 1; channels <= 2; channels++) {
        for (size_t k = 0; k < sizeof lines / sizeof *lines; k++) {
            double loud[2] = {0};
            for (uint32_t quiet = 0; quiet < 2; quiet++) {
                memset(packets, 0, sizeof packets);
                make_layer3(packets, PACKETS, channels, lines[k], 200 - 8 * quiet, 0);
                CHECK(decode_all(0, channels, sound) == PACKETS, "line %zu", k);
                for (uint32_t c = 0; c < channels; c++) {
                    const double expected = (lines[k][c] + 0.5) * 44100 / 1152;
                    const double found =
                        pitch(sound + (size_t)begin * channels + c, length, channels);
                    CHECK(fabs(found / expected - 1) < 0.1, "line %u: %.1f Hz, not %.1f",
                          lines[k][c], found, expected);
                }
                loud[quiet] = loudness(sound + (size_t)begin * channels, length, channels);
            }
            // Eight steps of the gain are a factor of four.
            CHECK(loud[0] > 0.01 && fabs(loud[0] / loud[1] - 4) < 1e-3, "loudness %f and %f",
                  loud[0], loud[1]);
        }
    }
}

static void check_early(void)
{
    static const uint32_t lines[2] = {100, 37};
    memset(packets, 0, sizeof packets);
    make_layer3(packets, PACKETS, 2, lines, 200, 0);
    decode_all(0, 2, sound);
    for (uint32_t early = 1; early < 40; early += 6) {
        memset(packets, 0, sizeof packets);
        make_layer3(packets, PACKETS, 2, lines, 200, early);
        CHECK(decode_all(0, 2, other) == PACKETS && memcmp(sound, other, sizeof sound) == 0,
              "%u bytes in the packet before", early);
        // From the middle: the first packet lacks them, and the sound is right again soon.
        CHECK(decode_all(5, 2, other) == PACKETS - 6, "begun in the middle");
        CHECK(loudness(other, AUDIO_MP3_FRAMES * 2, 1) == 0, "a packet that lacks bytes is silent");
        const size_t from = (size_t)AUDIO_MP3_BEFORE * AUDIO_MP3_FRAMES * 2;
        CHECK(memcmp(other + from, sound + from + (size_t)5 * AUDIO_MP3_FRAMES * 2,
                     (sizeof sound - (from + (size_t)5 * AUDIO_MP3_FRAMES * 2) * sizeof *sound)) ==
                  0,
              "the same sound after %u packets", AUDIO_MP3_BEFORE);
    }
}

static void check_channels(void)
{
    static const uint32_t lines[2] = {100, 37};
    memset(packets, 0, sizeof packets);
    make_layer3(packets, PACKETS, 2, lines, 200, 0);
    decode_all(0, 2, sound);
    decode_all(0, 1, other);
    bool same = true;
    for (uint32_t i = 0; i < FRAMES; i++) {
        same = same && other[i] == (sound[2 * i] + sound[2 * i + 1]) * 0.5f;
    }
    CHECK(same, "two channels into one");
    memset(packets, 0, sizeof packets);
    make_layer3(packets, PACKETS, 1, lines, 200, 0);
    decode_all(0, 1, sound);
    decode_all(0, 2, other);
    same = true;
    for (uint32_t i = 0; i < FRAMES; i++) {
        same = same && other[2 * i] == sound[i] && other[2 * i + 1] == sound[i];
    }
    CHECK(same, "one channel into two");
}

static void check_old_layers(void)
{
    for (uint32_t band = 1; band < 30; band += 4) {
        struct audio_mp3 decoder = {0};
        uint8_t packet[PACKET1] = {0};
        bool whole;
        make_layer1(packet, band);
        for (uint32_t i = 0; i < 8; i++) {
            CHECK(decode(&decoder, packet, sizeof packet, 2, sound + (size_t)i * 384 * 2, &whole) ==
                          384 &&
                      whole,
                  "layer 1, band %u", band);
        }
        // A constant in a band is its edge: the lower one in even bands, the upper in odd ones.
        const double expected = (band + band % 2) * 44100.0 / 64;
        const double found = pitch(sound + 384 * 2 * 2, 384 * 6, 2);
        CHECK(fabs(found / expected - 1) < 0.02, "band %u: %.1f Hz, not %.1f", band, found,
              expected);
        CHECK(memcmp(sound, sound + 1, sizeof *sound) == 0, "both channels are the same");
    }
    struct audio_mp3 decoder = {0};
    uint8_t packet[626] = {0xff, 0xfd, 0xa0}; // layer 2 at 192 kbit/s, without any bits in a band
    bool whole;
    CHECK(decode(&decoder, packet, sizeof packet, 2, sound, &whole) == 1152 && whole &&
              loudness(sound, 2304, 1) == 0,
          "layer 2");
}

static void check_damaged(void)
{
    static const uint32_t lines[2] = {100, 37};
    struct audio_mp3 decoder = {0};
    bool whole;
    memset(packets, 0, sizeof packets);
    make_layer3(packets, PACKETS, 2, lines, 200, 20);
    CHECK(decode(&decoder, packets, PACKET - 1, 2, sound, &whole) == 0 && !whole &&
              decode(&decoder, packets, 3, 2, sound, &whole) == 0 &&
              decode(&decoder, packets, 0, 2, sound, &whole) == 0 &&
              decode(&decoder, packets + 1, PACKET, 2, sound, &whole) == 0 &&
              decode(&decoder, packets, PACKET, 3, sound, &whole) == 0 &&
              decode(&decoder, packets, PACKET, 0, sound, &whole) == 0,
          "what is no packet, or not for so many channels");
    static uint8_t big[70000] = {0xff, 0xfb, 0x00};
    CHECK(decode(&decoder, big, 2304, 2, sound, &whole) == 1152 &&
              decode(&decoder, big, 2305, 2, sound, &whole) == 0 &&
              decode(&decoder, big, sizeof big, 2, sound, &whole) == 0,
          "the longest packet whose header does not say how long it is");

    uint64_t state = 88172645463325252;
    for (uint32_t round = 0; round < 1500; round++) {
        uint8_t packet[PACKET];
        memcpy(packet, packets + (size_t)(round % PACKETS) * PACKET, PACKET);
        for (int k = 0; k < 6; k++) {
            state ^= state << 13;
            state ^= state >> 7;
            state ^= state << 17;
            packet[4 + state % (k < 3 ? 32 : PACKET - 4)] = (uint8_t)(state >> 32);
        }
        CHECK(decode(&decoder, packet, PACKET, 2, sound, &whole) == AUDIO_MP3_FRAMES,
              "a damaged packet has its frames");
    }
}

int main(void)
{
    check_layer3();
    check_early();
    check_channels();
    check_old_layers();
    check_damaged();
    printf("mp3: %lu checks, %lu failed\n", checks, failures);
    return failures != 0;
}
