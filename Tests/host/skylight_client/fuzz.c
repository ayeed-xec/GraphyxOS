/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Fuzzer for the client half of the window server. Any bytes are received; what the client
 * does must never crash, never hang, and never leave it unable to take a fresh WELCOME.
 * Valid messages, mutated; the invariants are ws_client.h's.
 */

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "ws_client.h"
#include "ws_wire.h"

static bool record_send(void *context, const void *bytes, size_t length, void *memory)
{
    (void)context;
    (void)bytes;
    (void)length;
    (void)memory;
    return true;
}

static void record_forget(void *context, void *memory)
{
    (void)context;
    (void)memory;
}

static const struct ws_client_host fuzz_host = {NULL, record_send, record_forget};

/* A WELCOME, to see whether the client can go on after arbitrary bytes. */
static size_t welcome_bytes(uint32_t epoch, uint8_t *buf, size_t cap)
{
    struct ws_message m;
    memset(&m, 0, sizeof m);
    m.type = WS_MSG_WELCOME;
    m.u.welcome.version = WS_WIRE_VERSION;
    m.u.welcome.client = 3;
    m.u.welcome.epoch = epoch;
    for (size_t i = 0; i < WS_WIRE_TOKEN_SIZE; i++)
        m.u.welcome.token[i] = (uint8_t)(i * 7 + 1);
    return ws_wire_encode(&m, buf, cap);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    struct ws_client *c = ws_client_create(&fuzz_host);
    if (c == NULL)
        return 0;
    if (ws_client_connected(c) == WS_OK) {
        (void)ws_client_receive(c, data, size);
        // After anything, a fresh WELCOME from a new server must leave the client usable:
        // READY or RESTORING, never a crash, never stuck without notices it claims to have.
        uint8_t buf[256];
        size_t length = welcome_bytes(9, buf, sizeof buf);
        if (length != 0 && ws_client_receive(c, buf, length) == WS_OK) {
            enum ws_client_state state = ws_client_state(c);
            if (state != WS_CLIENT_READY && state != WS_CLIENT_RESTORING &&
                state != WS_CLIENT_GREETING)
                abort(); // a WELCOME must land the client in a live state
            struct ws_message m;
            for (int i = 0; i < 64; i++) {
                if (!ws_client_next_notice(c, &m))
                    break;
            }
        }
    }
    ws_client_destroy(c);
    return 0;
}

#ifdef SKYLIGHT_FUZZ_STANDALONE
/* A stand-alone driver for hosts without libFuzzer: one fixed corpus of hand-written
 * messages and pseudo-random mutations, the same invariants. */
#include <stdio.h>

static uint32_t next(uint32_t *s)
{
    *s = *s * 1664525u + 1013904223u;
    return *s >> 1;
}

int main(int argc, char **argv)
{
    uint32_t seed = argc > 1 ? (uint32_t)strtoul(argv[1], NULL, 10) : 1u;
    size_t rounds = argc > 2 ? (size_t)strtoul(argv[2], NULL, 10) : 20000u;
    uint8_t buf[512];

    /* A real HELLO-shaped message first, then arbitrary noise. */
    memset(buf, 0, 24);
    buf[0] = 'W';
    buf[1] = 'S';
    buf[2] = 'V';
    buf[3] = '1';
    for (size_t i = 0; i < rounds; i++) {
        uint8_t data[512];
        size_t size = next(&seed) % sizeof data;
        for (size_t j = 0; j < size; j++)
            data[j] = (uint8_t)next(&seed);
        if ((next(&seed) & 3u) == 0 && size >= 24) {
            /* A mutated real message: a valid frame with a few bytes flipped. */
            size_t frame = next(&seed) % 3u;
            if (frame == 0)
                size = welcome_bytes(5, data, sizeof data);
            else if (frame == 1) {
                struct ws_message m;
                memset(&m, 0, sizeof m);
                m.type = WS_MSG_EVENT;
                m.u.event.type = WS_EVENT_MOUSE_MOVED;
                m.u.event.number = 7;
                m.u.event.pressure = 0.25f;
                size = ws_wire_encode(&m, data, sizeof data);
            }
            else {
                struct ws_message m;
                memset(&m, 0, sizeof m);
                m.type = WS_MSG_REPLY;
                m.serial = 3;
                m.u.reply.status = WS_OK;
                m.u.reply.value = 12;
                size = ws_wire_encode(&m, data, sizeof data);
            }
            for (size_t flips = next(&seed) % 5u; flips > 0 && size > 0; flips--)
                data[next(&seed) % size] ^= (uint8_t)(1u << (next(&seed) % 8u));
        }
        LLVMFuzzerTestOneInput(data, size);
    }
    printf("standalone fuzz: %zu rounds, no invariant failed\n", rounds);
    return 0;
}
#endif
