// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// ws_swap against a model of a device that keeps a copy of each buffer and is told only what
// changed (IOFramebufferSwap.h), and of a server that draws only what a buffer lacks (ADR-592).
// Whatever is seen must be one whole frame, and each one later than the last.

#include <stdio.h>
#include <string.h>

#include "testing.h"
#include "ws_swap.h"

#define CELLS 24u   // of a picture; a set of them is a mask
#define PAST_MAX 3u // frames whose damage the server keeps
#define REFRESH 1000u

struct model {
    struct ws_swap swap;
    uint32_t count;
    uint32_t scene[CELLS];
    uint32_t owed;
    uint32_t taking;         // what the frame now takes of it
    uint32_t past[PAST_MAX]; // newest first
    uint32_t past_count;
    uint32_t drawn[WS_SWAP_BUFFERS_MAX][CELLS];  // the buffers
    uint32_t device[WS_SWAP_BUFFERS_MAX][CELLS]; // the device's copies
    bool whole[WS_SWAP_BUFFERS_MAX];             // the next time it takes all of it
    uint32_t changed[WS_SWAP_BUFFERS_MAX];       // what end_frame said, for the send
    uint32_t taken[CELLS];                       // the scene as the frame was drawn
    uint32_t frames[WS_SWAP_BUFFERS_MAX][CELLS]; // what each buffer must show
    uint32_t wanted;                             // cells drawn in the frame now
    int drawing, sent, seen;                     // buffers, or -1
    uint64_t name, seen_name, told;
    uint64_t names[WS_SWAP_BUFFERS_MAX];
    uint32_t next_value;
};

static void renew(struct model *m)
{
    m->drawing = m->sent = m->seen = -1;
    m->owed = (1u << CELLS) - 1;
    m->past_count = 0;
    m->seen_name = m->told;
    for (uint32_t i = 0; i < WS_SWAP_BUFFERS_MAX; i++) {
        m->whole[i] = true;
        m->changed[i] = 0;
        memset(m->drawn[i], 0xEE, sizeof m->drawn[i]);
        memset(m->device[i], 0xDD, sizeof m->device[i]);
    }
}

static void start(struct model *m, uint32_t count)
{
    *m = (struct model){.count = count, .next_value = 1};
    ws_swap_init(&m->swap, count, count);
    renew(m);
}

static void change(struct model *m, uint32_t cells)
{
    for (uint32_t i = 0; i < CELLS; i++) {
        if (cells & 1u << i)
            m->scene[i] = m->next_value++;
    }
    m->owed |= cells & ((1u << CELLS) - 1);
}

static bool begin(struct model *m)
{
    uint32_t buffer = 99, age = 99;
    if (!ws_swap_begin(&m->swap, &buffer, &age))
        return false;
    CHECK(m->drawing == -1);
    CHECK(buffer < m->count && (int)buffer != m->sent && (int)buffer != m->seen);
    if (buffer >= m->count)
        return false;
    m->drawing = (int)buffer;
    m->wanted = m->owed;
    if (age == 0 || age - 1 > m->past_count)
        m->wanted = (1u << CELLS) - 1;
    else
        for (uint32_t i = 0; i < age - 1; i++)
            m->wanted |= m->past[i];
    memcpy(m->taken, m->scene, sizeof m->taken);
    m->taking = m->owed;
    m->owed = 0;
    return true;
}

static void end(struct model *m, bool good)
{
    const int b = m->drawing;
    CHECK(ws_swap_end(&m->swap, good ? m->name + REFRESH : 0) == (b != -1));
    if (b == -1)
        return;
    m->drawing = -1;
    if (!good) {
        m->owed |= m->taking;
        memset(m->drawn[b], 0xEE, sizeof m->drawn[b]);
        return;
    }
    m->name += REFRESH;
    m->names[b] = m->name;
    for (uint32_t i = 0; i < CELLS; i++) {
        if (m->wanted & 1u << i)
            m->drawn[b][i] = m->taken[i];
    }
    CHECK(memcmp(m->drawn[b], m->taken, sizeof m->taken) == 0);
    m->changed[b] = m->wanted;
    memcpy(m->frames[b], m->taken, sizeof m->taken);
    for (uint32_t i = PAST_MAX - 1; i > 0; i--)
        m->past[i] = m->past[i - 1];
    m->past[0] = m->taking;
    if (m->past_count < PAST_MAX)
        m->past_count++;
}

static bool send(struct model *m)
{
    uint32_t b = 99;
    if (!ws_swap_next(&m->swap, &b))
        return false;
    CHECK(m->sent == -1);
    CHECK(b < m->count && (int)b != m->seen && (int)b != m->drawing);
    if (b >= m->count)
        return false;
    ws_swap_sent(&m->swap, b);
    m->sent = (int)b;
    for (uint32_t i = 0; i < CELLS; i++) {
        if (m->whole[b] || m->changed[b] & 1u << i)
            m->device[b][i] = m->drawn[b][i];
    }
    m->whole[b] = false;
    return true;
}

static void answer(struct model *m, bool shown)
{
    const int b = m->sent;
    CHECK(ws_swap_answer(&m->swap, shown) == (b != -1));
    if (b == -1)
        return;
    m->sent = -1;
    if (!shown) {
        m->whole[b] = true;
        memset(m->device[b], 0xDD, sizeof m->device[b]);
        return;
    }
    m->seen = m->count == 1 ? -1 : b;
    CHECK(memcmp(m->device[b], m->frames[b], sizeof m->device[b]) == 0);
    CHECK(m->names[b] > m->seen_name);
    m->seen_name = m->names[b];
}

static void refresh(struct model *m)
{
    const uint64_t shown = ws_swap_refresh(&m->swap, m->name, REFRESH);
    CHECK(shown == (m->seen_name > m->told ? m->seen_name : 0));
    if (shown != 0)
        m->told = shown;
}

// From any state: when the device answers, all that was drawn is seen and told, and a buffer is
// free.
static void settles(struct model m)
{
    if (m.drawing != -1)
        end(&m, true);
    for (uint32_t i = 0; i < 2 * WS_SWAP_BUFFERS_MAX && ws_swap_waits(&m.swap); i++) {
        send(&m);
        if (m.sent != -1)
            answer(&m, true);
        refresh(&m);
    }
    CHECK(!ws_swap_waits(&m.swap));
    CHECK(m.told == m.name || m.told == 0 || m.seen_name == m.told);
    change(&m, 5);
    CHECK(begin(&m));
    end(&m, true);
    CHECK(send(&m));
    answer(&m, true);
    CHECK(m.seen_name == m.name);
}

enum { CHANGE, BEGIN, END, FAIL, SEND, SHOWN, LOST, TICK, RENEW, AGAIN, STEPS };

static void step(struct model *m, unsigned what, uint32_t cells)
{
    switch (what) {
    case CHANGE:
        change(m, cells);
        break;
    case BEGIN:
        begin(m);
        break;
    case END:
        end(m, true);
        break;
    case FAIL:
        end(m, false);
        break;
    case SEND:
        send(m);
        break;
    case SHOWN:
        answer(m, true);
        break;
    case LOST:
        answer(m, false);
        break;
    case TICK:
        refresh(m);
        break;
    case RENEW:
        ws_swap_init(&m->swap, m->count, m->count);
        renew(m);
        break;
    case AGAIN: { // the mode there is was set again: the device still shows what it showed
        const int seen = m->seen;
        ws_swap_init(&m->swap, m->count, seen == -1 ? m->count : (uint32_t)seen);
        renew(m);
        m->seen = seen;
        break;
    }
    default:
        break;
    }
}

// Every order of `depth` events.
static void every(const struct model *m, unsigned depth)
{
    for (unsigned what = BEGIN; what < STEPS; what++) {
        struct model next = *m;
        change(&next, 1u << depth);
        step(&next, what, 0);
        if (depth > 1)
            every(&next, depth - 1);
        else
            settles(next);
    }
}

static uint32_t random_next(uint32_t *state)
{
    *state ^= *state << 13;
    *state ^= *state >> 17;
    *state ^= *state << 5;
    return *state;
}

static void at_random(uint32_t seed)
{
    struct model m;
    start(&m, 1 + seed % WS_SWAP_BUFFERS_MAX);
    for (unsigned i = 0; i < 2000; i++) {
        const uint32_t r = random_next(&seed);
        unsigned what = r >> 8 & 15;
        // Renewing and failing are rare, or nothing old would ever be drawn on.
        what = what >= STEPS ? CHANGE + (r >> 12) % (FAIL - CHANGE) : what;
        if ((what == RENEW || what == AGAIN || what == FAIL || what == LOST) && (r >> 16) % 8 != 0)
            what = SHOWN;
        step(&m, what, 1u << (r >> 20) % CELLS | 1u << (r >> 25) % CELLS);
    }
    settles(m);
}

// The usual course: one is seen, one is on its way, one is drawn, and each lacks two frames.
static void ages(void)
{
    struct ws_swap swap;
    uint32_t buffer, age;
    ws_swap_init(&swap, 3, 3);
    CHECK(!ws_swap_waits(&swap));
    CHECK(!ws_swap_end(&swap, 5) && !ws_swap_next(&swap, &buffer) && !ws_swap_answer(&swap, true));
    for (uint32_t i = 0; i < 12; i++) {
        CHECK(ws_swap_begin(&swap, &buffer, &age));
        CHECK(!ws_swap_begin(&swap, &buffer, &age));
        CHECK(age == (i < 2 ? 0 : 2));
        CHECK(ws_swap_end(&swap, 100 * (i + 1)));
        CHECK(ws_swap_next(&swap, &buffer));
        ws_swap_sent(&swap, buffer);
        CHECK(!ws_swap_next(&swap, &buffer));
        CHECK(ws_swap_waits(&swap));
        CHECK(ws_swap_answer(&swap, true));
        // Seen before its refresh: told at that one, and only once.
        CHECK(ws_swap_refresh(&swap, 100 * i, 100) == 0 && ws_swap_waits(&swap));
        CHECK(ws_swap_refresh(&swap, 100 * i + 50, 100) == 100 * (i + 1));
        CHECK(ws_swap_refresh(&swap, 100 * (i + 1), 100) == 0 && !ws_swap_waits(&swap));
    }
    // One buffer that is copied always lacks the last frame alone.
    ws_swap_init(&swap, 1, 1);
    for (uint32_t i = 0; i < 4; i++) {
        CHECK(ws_swap_begin(&swap, &buffer, &age) && buffer == 0 && age == (i == 0 ? 0 : 1));
        CHECK(ws_swap_end(&swap, i + 1) && ws_swap_next(&swap, &buffer));
        CHECK(!ws_swap_begin(&swap, &buffer, &age));
        ws_swap_sent(&swap, 0);
        CHECK(ws_swap_answer(&swap, true));
    }
}

int main(void)
{
    ages();
    for (uint32_t count = 1; count <= WS_SWAP_BUFFERS_MAX; count++) {
        struct model m;
        start(&m, count);
        every(&m, 6);
        // And from the middle of the usual course.
        for (uint32_t i = 0; i < 4; i++) {
            change(&m, 7u << i);
            begin(&m);
            end(&m, true);
            send(&m);
            answer(&m, true);
            refresh(&m);
        }
        every(&m, 6);
    }
    for (uint32_t seed = 1; seed <= 600; seed++)
        at_random(seed * 2654435761u);
    printf("skylight_swap: %lu checks, %lu failed\n", checks, failures);
    return failures != 0;
}
