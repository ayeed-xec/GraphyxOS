// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The line through the times of a card, against a card whose true time is known; the page that
// shows it, and the ring of a program, each with a writer that never rests.

#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "audio_clock.h"
#include "audio_ring.h"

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

static uint64_t state = 0x9e3779b97f4a7c15;
static uint32_t any(void)
{
    state ^= state << 13;
    state ^= state >> 7;
    state ^= state << 17;
    return (uint32_t)(state >> 16);
}
static double any_part(void) // from -1 to 1
{
    return (double)any() / 0x1p31 - 1.0;
}

// A card that runs at its own speed, and whose times are read with an error.
struct card {
    double rate;
    double ticks_per_second;
    double drift; // 1e-4: a hundred in a million too slow
    double error; // in seconds, at most
    uint64_t start;
};

static double true_ticks(const struct card *card, double frame)
{
    return frame / card->rate * card->ticks_per_second * (1 + card->drift);
}

static enum audio_clock_step pair(struct audio_clock *clock, const struct card *card,
                                  uint64_t frame)
{
    const double wrong = any_part() * card->error * card->ticks_per_second;
    return audio_clock_add(clock, frame,
                           card->start + (uint64_t)(true_ticks(card, (double)frame) + wrong + 1e6));
}

// Off the truth, in microseconds, at a frame.
static double off(const struct audio_clock *clock, const struct card *card, double frame)
{
    const uint64_t line = audio_line_ticks(&clock->line, frame);
    const double truth = true_ticks(card, frame) + 1e6;
    return fabs((double)(int64_t)(line - card->start) - truth) / card->ticks_per_second * 1e6;
}

static void check_following(void)
{
    static const double rates[] = {8000, 44100, 48000, 96000, 192000};
    static const double speeds[] = {1e9, 24e6}; // of a PC, and of an arm64 machine
    static const double drifts[] = {0, 1e-4, -3e-4};
    for (size_t r = 0; r < 5; r++) {
        for (size_t s = 0; s < 2; s++) {
            for (size_t d = 0; d < 3; d++) {
                // Ten months after the computer was started, when ticks no longer fit a double.
                const struct card card = {rates[r], speeds[s], drifts[d], 20e-6, 25920000000000000};
                struct audio_clock clock;
                audio_clock_init(&clock, card.rate, card.ticks_per_second);
                const uint64_t step = (uint64_t)(card.rate * 2048 / 48000);
                double worst = 0, turn = 0;
                unsigned wrong = 0;
                uint64_t last = 0;
                bool forward = true;
                for (uint64_t n = 0; n < 3000; n++) {
                    const uint64_t frame = n * step;
                    wrong +=
                        pair(&clock, &card, frame) != (n ? AUDIO_CLOCK_MOVED : AUDIO_CLOCK_JUMPED);
                    const uint64_t now = audio_line_ticks(&clock.line, (double)frame);
                    forward &= now > last;
                    last = now;
                    if (n >= 250) { // ten seconds
                        worst = fmax(worst, off(&clock, &card, (double)(frame + step)));
                        turn = fmax(turn, fabs(clock.line.ticks_per_frame / clock.line.nominal - 1 -
                                               card.drift));
                    }
                }
                CHECK(wrong == 0, "%g Hz: %u pairs did not count", card.rate, wrong);
                CHECK(forward, "%g Hz: time went back", card.rate);
                CHECK(worst < 10, "%g Hz, drift %g: %g microseconds off", card.rate, card.drift,
                      worst);
                CHECK(turn < 10e-6, "%g Hz, drift %g: the rate is off by %g", card.rate, card.drift,
                      turn);
            }
        }
    }
}

// An emulated card, whose time moves in jumps, and one whose interrupts are lost.
static void check_rough(void)
{
    const struct card card = {48000, 1e9, 2e-5, 2e-3, 1000000000};
    struct audio_clock clock;
    audio_clock_init(&clock, card.rate, card.ticks_per_second);
    double worst = 0;
    unsigned jumps = 0;
    for (uint64_t n = 0; n < 5000; n++) {
        if (n % 7 == 3 || (n > 2000 && n < 2100)) {
            continue;
        }
        jumps += pair(&clock, &card, n * 2048) == AUDIO_CLOCK_JUMPED;
        worst = n < 300 ? 0 : fmax(worst, off(&clock, &card, (double)(n + 1) * 2048));
    }
    CHECK(jumps == 1, "%u jumps", jumps);
    CHECK(worst < 1000, "%g microseconds off", worst);
}

static void check_strays(void)
{
    const struct card card = {48000, 1e9, 0, 0, 5000000000};
    struct audio_clock clock;
    audio_clock_init(&clock, card.rate, card.ticks_per_second);
    CHECK(!clock.line.running, "no line before the first pair");
    for (uint64_t n = 0; n < 100; n++) {
        pair(&clock, &card, n * 2048);
    }
    const struct audio_line before = clock.line;
    CHECK(before.jumps == 1, "one beginning");
    struct card late = card;
    late.start += 30000000;
    CHECK(pair(&clock, &late, 100 * 2048) == AUDIO_CLOCK_LEFT_OUT, "one pair far off");
    CHECK(pair(&clock, &card, 99 * 2048) == AUDIO_CLOCK_LEFT_OUT, "one that is not later");
    CHECK(memcmp(&clock.line, &before, sizeof before) == 0, "the line stays");
    CHECK(pair(&clock, &card, 101 * 2048) == AUDIO_CLOCK_MOVED, "a good one");
    CHECK(pair(&clock, &late, 102 * 2048) == AUDIO_CLOCK_LEFT_OUT, "the first");
    CHECK(pair(&clock, &late, 103 * 2048) == AUDIO_CLOCK_LEFT_OUT, "the second");
    CHECK(pair(&clock, &late, 104 * 2048) == AUDIO_CLOCK_JUMPED, "the third");
    CHECK(clock.line.jumps == 2 && off(&clock, &late, 104 * 2048) < 0.01, "the new line");

    // A card that says anything does not turn the line to where no card runs.
    audio_clock_init(&clock, 48000, 1e9);
    bool sane = true;
    for (uint64_t n = 0; n < 20000; n++) {
        const uint64_t frame = any() % 4 ? n * 2048 : (uint64_t)any() << (any() % 33);
        audio_clock_add(&clock, frame, any() % 4 ? n * 42666667 : (uint64_t)any() << (any() % 33));
        const double turn = clock.line.ticks_per_frame / clock.line.nominal;
        sane &= turn >= 0.99 && turn <= 1.01 && clock.fraction >= 0 && clock.fraction < 1;
    }
    CHECK(sane, "the line of a card that lies");
}

static void check_line(void)
{
    const struct audio_line line = {1000, 1000000, 20.5, 20, 1, true};
    CHECK(audio_line_ticks(&line, 1000) == 1000000, "its own frame");
    CHECK(audio_line_ticks(&line, 1002) == 1000041, "two later");
    CHECK(audio_line_ticks(&line, 998) == 999959, "two before");
    CHECK(audio_line_ticks(&line, -1e9) == 0, "before the computer was there");
    CHECK(audio_line_frame(&line, 1000041) == 1002, "back");
    CHECK(audio_line_frame(&line, 999959) == 998, "back again");
}

// A writer that changes the page as fast as it can. All members say the same number.
static struct audio_clock_page page;
static _Atomic bool done;

static void *write_page(void *unused)
{
    for (uint32_t n = 1; !atomic_load(&done); n++) {
        const struct audio_line line = {n, n, n, n, n, true};
        audio_clock_page_write(&page, &line);
    }
    return unused;
}

static void check_page(void)
{
    struct audio_line line;
    CHECK(audio_clock_page_read(&page, &line) && !line.running, "a new page is at rest");
    pthread_t writer;
    CHECK(pthread_create(&writer, NULL, write_page, NULL) == 0, "a thread");
    unsigned torn = 0, backwards = 0;
    uint32_t last = 0;
    for (unsigned n = 0; n < 200000; n++) {
        if (!audio_clock_page_read(&page, &line) || !line.running) {
            continue; // the writer is being moved to another processor
        }
        const uint32_t jumps = line.jumps;
        torn += line.frame != jumps || line.ticks != jumps || line.ticks_per_frame != jumps ||
                line.nominal != jumps;
        backwards += jumps < last;
        last = jumps;
    }
    atomic_store(&done, true);
    pthread_join(writer, NULL);
    CHECK(torn == 0, "%u lines are of two times", torn);
    CHECK(backwards == 0, "%u lines are older than the one before", backwards);
    atomic_fetch_or(&page.turn, 1);
    CHECK(!audio_clock_page_read(&page, &line), "a writer that stopped in the middle");
    const struct audio_line other = {7, 7, 7, 7, 7, true};
    audio_clock_page_write(&page, &other);
    CHECK(audio_clock_page_read(&page, &line) && line.frame == 7, "and the next one");
}

// The sample of a frame, which says where it belongs.
static float sample_of(uint64_t frame, uint32_t channel)
{
    return (float)((frame * 7 + channel) & 0xfffff);
}

static void put(struct audio_ring *ring, uint64_t at, size_t frames)
{
    float samples[66 * 3];
    for (size_t i = 0; i < frames * ring->channels; i++) {
        samples[i] = sample_of(at + i / ring->channels, (uint32_t)(i % ring->channels));
    }
    audio_ring_write(ring, at, samples, frames);
}

// What the ring gives of `frames` from `at`, as missing * 1000 + given; below 0 when a sample is
// wrong.
static long get(const struct audio_ring *ring, uint64_t at, size_t frames)
{
    float samples[66 * 3];
    size_t before;
    const size_t count = audio_ring_read(ring, at, samples, frames, &before);
    for (size_t i = 0; i < count * ring->channels; i++) {
        if (samples[i] !=
            sample_of(at + before + i / ring->channels, (uint32_t)(i % ring->channels))) {
            return -1;
        }
    }
    return (long)(before * 1000 + count);
}

static void check_ring(void)
{
    CHECK(audio_ring_size(2, 128) == 64 + 1024, "its size");
    CHECK(audio_ring_size(0, 128) == 0 && audio_ring_size(1025, 128) == 0, "channels");
    CHECK(audio_ring_size(2, 0) == 0 && audio_ring_size(2, 100) == 0, "frames");
    CHECK(audio_ring_size(2, 131072) == 0, "too many frames");

    void *memory = calloc(1, audio_ring_size(3, 128));
    struct audio_ring ring = audio_ring_at(memory, 3, 128);
    CHECK(get(&ring, 0, 64) == 64000, "a new one is empty");
    for (uint64_t at = 1000; at < 3000; at += 48) {
        put(&ring, at, 48);
        CHECK(get(&ring, at, 48) == 48, "what was just written");
        CHECK(get(&ring, at + 16, 48) == 32, "the end is missing");
        CHECK(get(&ring, at + 48, 48) == 48000, "nothing yet");
    }
    put(&ring, 5000, 64); // the program left frames out
    CHECK(get(&ring, 4990, 64) == 10054, "the start is missing");
    CHECK(get(&ring, 2990, 20) == 20000, "what was before is gone");
    put(&ring, 5064, 64);
    CHECK(get(&ring, 5060, 64) == 4060, "half of the ring can be read");
    CHECK(get(&ring, 5064, 64) == 64, "the newer half");
    put(&ring, 5128, 65);
    CHECK(get(&ring, 5128, 64) == 64000, "more than half at once is not taken");
    CHECK(get(&ring, 5064, 65) == 65000, "nor given");
    put(&ring, 100, 10); // back in time, as after a new start
    CHECK(get(&ring, 90, 64) == 10010, "only what is new");

    // Numbers that no honest program writes.
    bool safe = true;
    for (unsigned n = 0; n < 100000; n++) {
        const uint64_t some[] = {0, any(), 5064, UINT64_MAX - any() % 200, (uint64_t)any() << 32};
        atomic_store(&ring.head->first, some[any() % 5]);
        atomic_store(&ring.head->end, some[any() % 5]);
        float samples[66 * 3];
        size_t before;
        const size_t frames = any() % 65;
        const size_t count = audio_ring_read(&ring, 5000 + any() % 200, samples, frames, &before);
        safe &= count + before <= frames;
    }
    CHECK(safe, "pieces that lie outside of what was asked for");
    audio_ring_miss(&ring);
    CHECK(atomic_load(&ring.head->missed) == 1, "a count");
    free(memory);
}

static struct audio_ring busy;
static _Atomic uint64_t reached;

static void *fill(void *unused)
{
    for (uint64_t at = 0; !atomic_load(&done);) {
        const size_t frames = 1 + at % 64;
        put(&busy, at, frames);
        at += frames + (at % 1000 == 0 ? 500 : 0);
        atomic_store(&reached, at);
    }
    return unused;
}

// Any frame that is given is the right one, however fast the program runs round its ring.
static void check_busy_ring(void)
{
    atomic_store(&done, false);
    void *memory = calloc(1, audio_ring_size(2, 128));
    busy = audio_ring_at(memory, 2, 128);
    pthread_t writer;
    CHECK(pthread_create(&writer, NULL, fill, NULL) == 0, "a thread");
    unsigned wrong = 0;
    for (unsigned n = 0; n < 300000; n++) {
        const uint64_t at = atomic_load(&reached);
        wrong += get(&busy, at > 40 ? at - n % 40 : at, 48) < 0;
    }
    atomic_store(&done, true);
    pthread_join(writer, NULL);
    CHECK(wrong == 0, "%u pieces have samples of other frames", wrong);
    free(memory);
}

int main(void)
{
    check_line();
    check_following();
    check_rough();
    check_strays();
    check_page();
    check_ring();
    check_busy_ring();
    printf("audiocore_clock: %lu checks, %lu failed\n", checks, failures);
    return failures != 0;
}
