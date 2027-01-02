// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The decoder of Apple Lossless against packets of Apple's encoder, against packets with choices
// drawn by lot, and against damage.

#include "encoder.h"
#include "packets.h"
#include "signal.h"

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

// Decodes from memory that ends where the packet does, so that reading on is found.
static uint32_t decode(const struct audio_alac_info *info, const uint8_t *bytes, size_t size,
                       int32_t *samples)
{
    uint8_t *exact = malloc(size > 0 ? size : 1);
    int32_t *work = malloc(audio_alac_work(info) * sizeof *work);
    if (exact == NULL || work == NULL) {
        abort();
    }
    memcpy(exact, bytes, size);
    const uint32_t frames = audio_alac_decode(info, exact, size, work, samples);
    free(work);
    free(exact);
    return frames;
}

static void check_apple(void)
{
    static const uint32_t tags[9] = {0, 100, 101, 0, 0, 0, 0, 0, 127};
    for (size_t i = 0; i < sizeof packets / sizeof *packets; i++) {
        const uint32_t channels = packets[i].channels, bits = packets[i].bits;
        struct audio_alac_info info;
        int32_t samples[PACKET_FRAMES * 8], wanted[PACKET_FRAMES * 8];
        const size_t numbers = (size_t)PACKET_FRAMES * channels;
        CHECK(audio_alac_read_info(packets[i].cookie, packets[i].cookie_size, &info), "cookie");
        CHECK(info.channels == channels && info.bits == bits && info.rate == 48000 &&
                  info.frames == PACKET_FRAMES &&
                  (channels <= 2 || info.layout_tag == (tags[channels] << 16 | channels)),
              "what the cookie says");
        make_signal(wanted, PACKET_FRAMES, channels, bits);
        CHECK(decode(&info, packets[i].packet, packets[i].packet_size, samples) == PACKET_FRAMES &&
                  memcmp(samples, wanted, numbers * sizeof *samples) == 0,
              "%u channels, %u bits", channels, bits);
    }
}

static void check_lots(void)
{
    static uint8_t bytes[MOST_BYTES];
    static int32_t wanted[MOST_FRAMES * 8], samples[MOST_FRAMES * 8];
    for (uint32_t round = 0; round < 1500; round++) {
        struct audio_alac_info info = any_info();
        const uint32_t frames = any(3) ? info.frames : 1 + any(info.frames);
        const uint32_t written = any(6) ? info.channels : 1 + any(info.channels);
        any_samples(wanted, &info, frames);
        for (uint32_t i = 0; i < frames * info.channels; i++) {
            wanted[i] = i % info.channels < written ? wanted[i] : 0;
        }
        const size_t size = write_packet(bytes, &info, frames, wanted, written);
        memset(samples, 0x55, sizeof samples);
        CHECK(decode(&info, bytes, size, samples) == frames &&
                  memcmp(samples, wanted, (size_t)frames * info.channels * 4) == 0,
              "packet %u: %u channels, %u bits, %u frames", round, info.channels, info.bits,
              frames);
        // Cut short it is damaged. The end may be missing, and with it some zeros.
        const uint32_t some = any((uint32_t)size);
        const uint32_t got = decode(&info, bytes, some, samples);
        CHECK(got == 0 || (got == frames && some + 1 == size), "packet %u cut off at %u of %zu",
              round, some, size);
        for (int i = 0; i < 20; i++) { // with any damage there is something, or nothing
            bytes[any((uint32_t)size)] ^= (uint8_t)(1u << any(8));
            CHECK(decode(&info, bytes, size, samples) <= info.frames, "damage");
        }
    }
}

static void check_cookies(void)
{
    const struct audio_alac_info good = {.frames = 4096,
                                         .bits = 24,
                                         .channels = 2,
                                         .rate = 48000,
                                         .history = 40,
                                         .first_history = 10,
                                         .most_bits = 14};
    uint8_t cookie[24 + 24 + 24] = {0};
    struct audio_alac_info info;
    write_cookie(cookie, &good);
    for (size_t size = 0; size <= 24; size++) {
        CHECK(audio_alac_read_info(cookie, size, &info) == (size == 24), "%zu bytes", size);
    }
    CHECK(info.frames == 4096 && info.bits == 24 && info.channels == 2 && info.rate == 48000 &&
              info.history == 40 && info.first_history == 10 && info.most_bits == 14,
          "what a cookie says");
    static const struct {
        size_t place;
        uint8_t byte;
    } wrong[] = {{0, 1}, {1, 2}, {2, 0}, {4, 1}, {5, 17}, {5, 0}, {5, 8}, {8, 0}, {9, 0}, {9, 9}};
    for (size_t i = 0; i < sizeof wrong / sizeof *wrong; i++) {
        uint8_t other[24];
        memcpy(other, cookie, sizeof other);
        other[wrong[i].place] = wrong[i].byte;
        CHECK(!audio_alac_read_info(other, sizeof other, &info), "byte %zu: %u", wrong[i].place,
              wrong[i].byte);
    }

    // As older files have it.
    uint8_t wrapped[48] = {0, 0, 0, 12, 'f', 'r', 'm', 'a', 'a', 'l', 'a', 'c',
                           0, 0, 0, 36, 'a', 'l', 'a', 'c', 0,   0,   0,   0};
    memcpy(wrapped + 24, cookie, 24);
    for (size_t size = 0; size <= 48; size++) {
        CHECK(audio_alac_read_info(wrapped, size, &info) == (size == 48), "%zu bytes, wrapped",
              size);
    }
    CHECK(info.bits == 24, "a wrapped cookie");
}

int main(void)
{
    check_apple();
    check_lots();
    check_cookies();
    printf("alac: %lu checks, %lu failed\n", checks, failures);
    return failures != 0;
}
