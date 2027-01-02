// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The service's mixer between programs and a card, all on a clock that the test turns. The card
// plays its ring, erases what it has played, and every frame that it played is compared with what
// it has to be. Programs wake, work and write as CoreAudio does, or do not.

#include "mixer.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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

enum {
    CARD = 4096,
    RING = 16384,
    MARGIN = 48,
    SAFETY = MARGIN + AUDIO_GRID,
    PROGRAMS = 40,
    LENGTH = 200000,
    NEVER = 0
};
#define TICKS 1e9 // in a second

struct program {
    bool there;
    uint32_t cycle;
    uint64_t next; // the cycle that it works on next
    uint64_t wake; // when it does; NEVER: not at all
    uint32_t work; // ticks that it needs
    uint32_t more; // and up to so many more
    bool writes;   // it is working, and writes at `wake`
    uint64_t first;
    void *memory;
    struct audio_ring ring;
};

static struct {
    struct mixer mixer;
    struct audio_line line;
    uint64_t now;
    uint64_t service; // when it wakes
    uint64_t late;    // ticks that it is late, at most
    uint64_t played;  // frames
    uint8_t ring[CARD * 8];
    float heard[LENGTH * 2]; // frame by frame from the start of the card
    struct program programs[PROGRAMS];
    unsigned wakes;
} at;

// What a program plays: whole steps of 16 bits, so that sums are exact.
static float sample(unsigned program, uint64_t frame, uint32_t channel)
{
    const uint32_t mixed = (uint32_t)(frame * 2654435761u + program * 40503u + channel * 977u);
    return (float)((int32_t)(mixed >> 20) - 2048) * 0x1p-15f;
}

static void begin(enum audio_encoding encoding, uint8_t bytes, uint8_t bits, double rate)
{
    for (unsigned p = 0; p < PROGRAMS; p++) {
        free(at.programs[p].memory);
    }
    memset(&at, 0, sizeof at);
    const struct audio_format format = {.encoding = encoding,
                                        .bytes = bytes,
                                        .bits = bits,
                                        .interleaved = true,
                                        .channels = 2,
                                        .frame_bytes = bytes * 2u,
                                        .rate = rate};
    CHECK(mixer_init(&at.mixer, &format, at.ring, CARD, MARGIN, 1), "a mixer");
    at.line = (struct audio_line){0, 1000000, TICKS / rate * 1.0001, TICKS / rate, 1, true};
    at.now = 1000000;
    at.service = at.now;
}

static void join(unsigned p, uint32_t cycle)
{
    struct program *one = &at.programs[p];
    free(one->memory);
    *one = (struct program){.there = true, .cycle = cycle, .work = 1000};
    one->memory = calloc(1, audio_ring_size(2, RING));
    one->ring = audio_ring_at(one->memory, 2, RING);
    const uint64_t from = mixer_add(&at.mixer, p, &one->ring, cycle, true);
    one->next = one->first = audio_cycle_first(&at.line, at.now, from, cycle, SAFETY);
    one->wake = audio_cycle_wake(&at.line, one->next, cycle, SAFETY);
}

static void run_program(unsigned p)
{
    struct program *one = &at.programs[p];
    if (!one->writes) {
        one->writes = true;
        one->wake = at.now + one->work + (one->more ? any() % one->more : 0);
        return;
    }
    float samples[4096 * 2];
    for (uint32_t i = 0; i < one->cycle * 2; i++) {
        samples[i] = sample(p, one->next + i / 2, i % 2);
    }
    audio_ring_write(&one->ring, one->next, samples, one->cycle);
    one->writes = false;
    one->next += one->cycle;
    one->wake = audio_cycle_wake(&at.line, one->next, one->cycle, SAFETY);
    if (one->wake < at.now) { // it was late, and goes on with what it can still do
        one->next = audio_cycle_first(&at.line, at.now, 0, one->cycle, SAFETY);
        one->wake = audio_cycle_wake(&at.line, one->next, one->cycle, SAFETY);
    }
}

// The card plays up to now.
static void play(void)
{
    const double frame = audio_line_frame(&at.line, at.now);
    while ((double)at.played < frame) {
        uint8_t *place = at.ring + (at.played % CARD) * at.mixer.format.frame_bytes;
        if (at.played < LENGTH) {
            for (uint32_t c = 0; c < 2; c++) {
                const uint8_t *one = place + c * at.mixer.format.bytes;
                float value;
                if (at.mixer.format.bits == 16) {
                    int16_t whole;
                    memcpy(&whole, one, 2);
                    value = (float)whole * 0x1p-15f;
                }
                else {
                    memcpy(&value, one, 4);
                }
                at.heard[at.played * 2 + c] = value;
            }
        }
        memset(place, 0, at.mixer.format.frame_bytes);
        at.played++;
    }
}

// Turns the clock to the next thing that happens, until this frame is played.
static void run(uint64_t frame)
{
    const uint64_t end = audio_line_ticks(&at.line, (double)frame);
    for (;;) {
        uint64_t next = at.service;
        int who = -1;
        for (int p = 0; p < PROGRAMS; p++) {
            if (at.programs[p].there && at.programs[p].wake != NEVER &&
                at.programs[p].wake < next) {
                next = at.programs[p].wake;
                who = p;
            }
        }
        if (next > end) {
            at.now = end;
            play();
            return;
        }
        at.now = next > at.now ? next : at.now;
        play();
        if (who >= 0) {
            run_program((unsigned)who);
        }
        else {
            at.wakes++;
            at.service = mixer_cycle(&at.mixer, &at.line, at.now);
            CHECK(at.service > at.now, "the next wake is not later");
            at.service += at.late ? any() % at.late : 0;
        }
    }
}

// Frames from `from` to `to` that are not the sum of these programs.
static unsigned wrong(uint64_t from, uint64_t to, uint64_t programs)
{
    unsigned count = 0;
    for (uint64_t frame = from; frame < to; frame++) {
        for (uint32_t c = 0; c < 2; c++) {
            float sum = 0;
            for (unsigned p = 0; p < PROGRAMS; p++) {
                if (programs >> p & 1 && frame >= at.programs[p].first) {
                    sum += sample(p, frame, c);
                }
            }
            count += at.heard[frame * 2 + c] != sum;
        }
    }
    return count;
}

static void check_alone(void)
{
    static const uint32_t cycles[] = {32, 33, 64, 100, 441, 512, 1000, 1024, 4096};
    for (size_t k = 0; k < sizeof cycles / sizeof *cycles; k++) {
        begin(AUDIO_SIGNED, 2, 16, 48000);
        at.late = 400000;
        run(3000);
        join(0, cycles[k]);
        run(60000);
        CHECK(wrong(100, 59000, 1) == 0, "cycles of %u: %u samples are wrong", cycles[k],
              wrong(100, 59000, 1));
        CHECK(at.programs[0].first < 3000 + 2 * cycles[k] + 700, "it begins soon");
        CHECK(at.mixer.skipped == 0 && atomic_load(&at.programs[0].ring.head->missed) == 0,
              "whole");
        CHECK(at.wakes < 60000 / cycles[k] + 200, "cycles of %u: %u wakes", cycles[k], at.wakes);
    }
}

// Whenever one begins, its first frame is the first one that is heard.
static void check_starts(void)
{
    begin(AUDIO_SIGNED, 2, 16, 44100);
    uint64_t start = 1000;
    for (unsigned k = 0; k < 150; k++) {
        run(start);
        const uint32_t cycle = 32 + any() % 700;
        join(0, cycle);
        const uint64_t end = at.programs[0].first + 3 * cycle;
        run(end - 60); // its last cycle is written
        CHECK(wrong(start + 1, end - 61, 1) == 0, "start %u with cycles of %u", k, cycle);
        mixer_remove(&at.mixer, 0);
        at.programs[0].wake = NEVER;
        start = end + 900 + any() % 600;
        if (start > LENGTH - 5000) {
            break;
        }
    }
}

static void check_many(void)
{
    begin(AUDIO_FLOAT, 4, 32, 44100);
    uint64_t all = 0;
    for (unsigned p = 0; p < PROGRAMS; p++) {
        join(p, 32 + any() % 1000);
        at.programs[p].work = 100 + any() % 100000;
        all |= 1ull << p;
        run(at.played + any() % 500);
    }
    run(150000);
    CHECK(wrong(0, 149000, all) == 0, "%u samples of forty programs are wrong",
          wrong(0, 149000, all));
    CHECK(at.wakes < 150000 / AUDIO_GRID + 10, "%u wakes", at.wakes);
    CHECK(at.mixer.skipped == 0, "nothing was skipped");
}

// The largest step from a frame to the next: programs here play one value, so each edge is seen.
static float largest_step(uint64_t from, uint64_t to)
{
    float step = 0;
    for (uint64_t frame = from + 1; frame < to; frame++) {
        step = fmaxf(step, fabsf(at.heard[frame * 2] - at.heard[frame * 2 - 2]));
    }
    return step;
}

static void write_level(struct audio_ring *ring, uint64_t frame, uint32_t frames, float level)
{
    float samples[4096 * 2];
    for (uint32_t i = 0; i < frames * 2; i++) {
        samples[i] = level;
    }
    audio_ring_write(ring, frame, samples, frames);
}

// One that hangs is silent and hurts nobody.
static void check_hanging(void)
{
    begin(AUDIO_FLOAT, 4, 32, 48000);
    join(0, 512);
    join(1, 128);
    run(20000);
    at.programs[1].wake = NEVER;
    const uint64_t stopped = at.programs[1].next;
    run(40000);
    CHECK(wrong(0, stopped, 3) == 0, "both are heard");
    CHECK(wrong(stopped + AUDIO_TAIL, 39000, 1) == 0, "then only the other, as if nothing was");
    CHECK(atomic_load(&at.programs[1].ring.head->missed) == 1, "one gap");
    at.programs[1].next = audio_cycle_first(&at.line, at.now, 0, 128, SAFETY);
    at.programs[1].wake = audio_cycle_wake(&at.line, at.programs[1].next, 128, SAFETY);
    const uint64_t again = at.programs[1].next;
    run(60000);
    CHECK(wrong(39000, again, 1) == 0 && wrong(again + AUDIO_TAIL, 59000, 3) == 0, "it comes back");

    // One that often needs longer than it has.
    begin(AUDIO_FLOAT, 4, 32, 48000);
    join(0, 256);
    join(1, 256);
    at.programs[1].work = 5000000; // it has 6000000
    at.programs[1].more = 3000000;
    run(100000);
    unsigned others = 0;
    for (uint64_t frame = 1000; frame < 99000; frame++) {
        others += fabsf(at.heard[frame * 2] - sample(0, frame, 0)) > 0.0626f;
    }
    CHECK(others == 0, "%u frames have more than both programs can give", others);
    CHECK(atomic_load(&at.programs[1].ring.head->missed) > 50, "its gaps are counted");
    CHECK(atomic_load(&at.programs[0].ring.head->missed) == 0, "the other has none");
}

// Edges: a stop, an end, a new start, a volume.
static void check_edges(void)
{
    begin(AUDIO_FLOAT, 4, 32, 48000);
    void *memory = calloc(1, audio_ring_size(2, RING));
    struct audio_ring ring = audio_ring_at(memory, 2, RING);
    run(1000);
    mixer_add(&at.mixer, 0, &ring, 512, true);
    write_level(&ring, 2048, 1000, 0.5f); // ends within a block
    run(5000);
    CHECK(at.heard[2047 * 2] == 0 && at.heard[2048 * 2] == 0.5f,
          "the start is as the program wants it");
    CHECK(at.heard[3047 * 2] == 0.5f && at.heard[3120 * 2] == 0, "the end");
    CHECK(largest_step(2048, 5000) < 0.009f, "goes down in %g", (double)largest_step(2048, 5000));
    write_level(&ring, 6000, 700, 0.5f);
    write_level(&ring, 6700, 3300, 0.5f);
    write_level(&ring, 10000, 3000, 0.5f);
    run(7000);
    CHECK(largest_step(5000, 7000) < 0.009f, "comes back softly");
    const uint64_t quiet = at.mixer.next;
    mixer_set_gain(&at.mixer, 0.25f, 480);
    run(8000);
    CHECK(at.heard[7900 * 2] == 0.125f, "the volume");
    CHECK(largest_step(quiet, 8000) < 0.001f, "moves in steps of %g",
          (double)largest_step(quiet, 8000));
    mixer_set_gain(&at.mixer, 1, 0);
    run(8300);
    mixer_set_audible(&at.mixer, 0, false);
    run(9000);
    CHECK(at.heard[8990 * 2] == 0, "another user's program");
    mixer_set_audible(&at.mixer, 0, true);
    run(9700);
    CHECK(at.heard[9690 * 2] == 0.5f, "and heard again");
    CHECK(largest_step(8300, 9700) < 0.009f, "both without a step");
    mixer_remove(&at.mixer, 0);
    free(memory); // it may go at once
    run(10500);
    CHECK(at.heard[10400 * 2] == 0 && largest_step(9700, 10500) < 0.009f, "the end of the program");
    CHECK(at.mixer.streams_end == 0, "nothing is left of it");
}

// Gaps, again and again, shorter than what hides them: no step is larger than a fade is steep.
static void check_ragged(void)
{
    begin(AUDIO_FLOAT, 4, 32, 48000);
    void *memory = calloc(1, audio_ring_size(2, RING));
    struct audio_ring ring = audio_ring_at(memory, 2, RING);
    mixer_add(&at.mixer, 0, &ring, 32, true);
    uint64_t frame = 2000;
    while (frame < 100000) {
        const uint32_t frames = 1 + any() % 90;
        run(frame - 100);
        write_level(&ring, frame, frames, 0.5f);
        frame += frames + (any() % 2 ? 1 + any() % 70 : 0);
    }
    uint64_t start = 1;
    while (at.heard[start * 2] == 0) {
        start++;
    }
    CHECK(start < 2500, "it begins at %llu", (unsigned long long)start);
    const float step = largest_step(start, 99000);
    CHECK(step < 0.02f, "a step of %g", (double)step);
    mixer_remove(&at.mixer, 0);
    free(memory);
}

static void check_late_service(void)
{
    begin(AUDIO_FLOAT, 4, 32, 48000);
    join(0, 512);
    run(10000);
    at.service += 20000000; // 960 frames
    run(30000);
    CHECK(at.mixer.skipped > 800 && at.mixer.skipped < 1100, "%llu frames are lost",
          (unsigned long long)at.mixer.skipped);
    CHECK(wrong(0, 9900, 1) == 0 && wrong(11500, 29000, 1) == 0, "and no others");

    // The clock of the card begins anew somewhere else.
    at.line.frame += 5000;
    at.line.jumps++;
    at.played += 5000;
    at.programs[0].next = audio_cycle_first(&at.line, at.now, 0, 512, SAFETY);
    at.programs[0].wake = audio_cycle_wake(&at.line, at.programs[0].next, 512, SAFETY);
    at.service = at.now;
    run(60000);
    CHECK(wrong(38000, 59000, 1) == 0, "after a jump, %u samples are wrong",
          wrong(38000, 59000, 1));
}

static void check_16_bits(void)
{
    // Two programs, or a volume: then there is noise below one step, and its mean is right.
    begin(AUDIO_SIGNED, 2, 16, 48000);
    void *memory = calloc(1, audio_ring_size(2, RING));
    struct audio_ring ring = audio_ring_at(memory, 2, RING);
    mixer_add(&at.mixer, 0, &ring, 512, true);
    mixer_set_gain(&at.mixer, 0.5f, 0);
    for (uint64_t frame = 1024; frame < 100000; frame += 512) {
        run(frame - 1000);
        write_level(&ring, frame, 512, 100.5f * 0x1p-15f);
    }
    double mean = 0, most = 0;
    for (uint64_t frame = 2000; frame < 98000; frame++) {
        const double value = (double)at.heard[frame * 2] * 32768;
        mean += value / 96000;
        most = fmax(most, fabs(value - 50.25));
    }
    CHECK(fabs(mean - 50.25) < 0.01, "the mean is %g", mean);
    CHECK(most < 1.6, "%g steps off", most);
    at.mixer.mono = true;
    float both[8] = {0.5f, 0, 0.5f, 0, 0.5f, 0, 0.5f, 0};
    const uint64_t place = at.mixer.next + 2000;
    audio_ring_write(&ring, place, both, 4);
    mixer_set_gain(&at.mixer, 1, 0);
    run(place + 10);
    CHECK(fabsf(at.heard[place * 2 + 1] - at.heard[place * 2]) < 1e-4f, "both sides hear the same");
    mixer_remove(&at.mixer, 0);
    free(memory);
}

static void check_limits(void)
{
    struct audio_format format = at.mixer.format;
    static struct mixer mixer;
    CHECK(!mixer_init(&mixer, &format, at.ring, 1000, 48, 1), "no power of two");
    CHECK(!mixer_init(&mixer, &format, at.ring, 512, 48, 1), "too short");
    CHECK(!mixer_init(&mixer, &format, at.ring, CARD, CARD, 1), "too large a margin");
    format.channels = 65;
    CHECK(!mixer_init(&mixer, &format, at.ring, CARD, 48, 1), "too many channels");

    // A program that changes its ring as it likes: whatever is in it, the sum is a sound.
    begin(AUDIO_FLOAT, 4, 32, 48000);
    join(0, 64);
    join(1, 64);
    at.programs[1].wake = NEVER;
    bool sane = true;
    for (uint64_t frame = 1000; frame < 100000; frame += 50) {
        run(frame);
        uint32_t *words = at.programs[1].memory;
        for (unsigned i = 0; i < 40; i++) {
            words[any() % 2 ? any() % 6 : any() % (RING * 2 + 16)] =
                any() % 3 ? any() : (uint32_t)at.mixer.next;
        }
    }
    for (uint64_t frame = 0; frame < 99000 * 2; frame++) {
        sane &= fabsf(at.heard[frame]) <= 4 * AUDIO_LOUDEST;
    }
    CHECK(sane, "what a hostile program leaves");
    CHECK(atomic_load(&at.programs[0].ring.head->missed) == 0, "the other one played on");
}

int main(void)
{
    check_alone();
    check_starts();
    check_many();
    check_hanging();
    check_edges();
    check_ragged();
    check_late_service();
    check_16_bits();
    check_limits();
    printf("coreaudiod_mixer: %lu checks, %lu failed\n", checks, failures);
    return failures != 0;
}
