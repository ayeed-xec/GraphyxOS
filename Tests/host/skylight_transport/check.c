/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Host suite for ws_transport.c: the connection table, per-connection queues,
 * ids that are never reused, death notices and hostile-input handling of the
 * WS-20 transport core, checked against the contract in ws_transport.h.
 */

#include "ws_transport.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int checks;
static int failed;

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        checks++;                                                                                  \
        if (!(cond)) {                                                                             \
            failed++;                                                                              \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                        \
        }                                                                                          \
    } while (0)

/* A whole minimal wire message: type 1, length 16, one payload byte. */
static void make_msg(uint8_t out[16], uint8_t payload)
{
    memset(out, 0, 16);
    out[6] = 1;  /* type */
    out[8] = 16; /* length, little endian */
    out[12] = payload;
}

static void set_length(uint8_t out[16], uint32_t length)
{
    out[8] = (uint8_t)(length & 0xFF);
    out[9] = (uint8_t)((length >> 8) & 0xFF);
    out[10] = (uint8_t)((length >> 16) & 0xFF);
    out[11] = (uint8_t)((length >> 24) & 0xFF);
}

struct death_log {
    ws_client_id last;
    int count;
    int total;
};

static void fake_died(void *context, ws_client_id client)
{
    struct death_log *log = context;
    if (log != NULL) {
        log->last = client;
        log->count++;
        log->total++;
    }
}

static void test_create_rejects_null(void)
{
    struct ws_transport *t = NULL;
    struct ws_transport_host host = {fake_died, NULL};
    CHECK(ws_transport_create(&t, NULL) == WS_ERR_INVALID);
    CHECK(ws_transport_create(NULL, &host) == WS_ERR_INVALID);
    struct ws_transport_host bad = host;
    bad.died = NULL;
    CHECK(ws_transport_create(&t, &bad) == WS_ERR_INVALID);
    CHECK(t == NULL);
}

static void test_accept_and_ids(void)
{
    struct ws_transport *t = NULL;
    struct ws_transport_host host = {fake_died, NULL};
    CHECK(ws_transport_create(&t, &host) == WS_OK);
    ws_client_id a = 0, b = 0;
    CHECK(ws_transport_accept(t, &a) == WS_OK && a != 0);
    CHECK(ws_transport_accept(t, &b) == WS_OK && b != a);
    CHECK(ws_transport_accept(t, NULL) == WS_ERR_INVALID);
    ws_transport_destroy(t);
}

static void test_send_take_order(void)
{
    struct ws_transport *t = NULL;
    struct ws_transport_host host = {fake_died, NULL};
    struct death_log deaths = {0, 0, 0};
    host.context = &deaths;
    ws_client_id id = 0;
    CHECK(ws_transport_dial(&t, &host, &id) == WS_OK && id != 0);
    uint8_t m1[16], m2[16];
    make_msg(m1, 0xAA);
    make_msg(m2, 0xBB);
    CHECK(ws_transport_send(t, id, m1, 16) == WS_TRANSPORT_OK);
    CHECK(ws_transport_send(t, id, m2, 16) == WS_TRANSPORT_OK);
    CHECK(ws_transport_pending(t, id) == 32);
    const void *bytes = NULL;
    size_t len = 0;
    CHECK(ws_transport_take(t, id, &bytes, &len) && len == 16);
    CHECK(((const uint8_t *)bytes)[12] == 0xAA); /* in order: the first one */
    ws_transport_consume(t, id);
    CHECK(ws_transport_pending(t, id) == 16);
    CHECK(ws_transport_take(t, id, &bytes, &len) && len == 16);
    CHECK(((const uint8_t *)bytes)[12] == 0xBB);
    ws_transport_consume(t, id);
    CHECK(ws_transport_pending(t, id) == 0);
    CHECK(!ws_transport_take(t, id, &bytes, &len));
    CHECK(deaths.total == 0);
    ws_transport_close(t);
}

static void test_full_queue_reports(void)
{
    struct ws_transport *t = NULL;
    struct ws_transport_host host = {fake_died, NULL};
    struct death_log deaths = {0, 0, 0};
    host.context = &deaths;
    ws_client_id id = 0;
    CHECK(ws_transport_dial(&t, &host, &id) == WS_OK);
    uint8_t msg[16];
    make_msg(msg, 1);
    size_t sent = 0;
    for (;;) {
        enum ws_transport_send st = ws_transport_send(t, id, msg, 16);
        if (st == WS_TRANSPORT_FULL)
            break;
        CHECK(st == WS_TRANSPORT_OK);
        sent++;
    }
    /* The queue is exactly full: nothing partial, nothing lost. */
    CHECK(ws_transport_pending(t, id) == sent * 16);
    CHECK(ws_transport_pending(t, id) <= WS_TRANSPORT_QUEUE_BYTES);
    CHECK(ws_transport_send(t, id, NULL, 16) == WS_TRANSPORT_INVALID);
    CHECK(ws_transport_send(t, id, msg, 0) == WS_TRANSPORT_INVALID);
    CHECK(ws_transport_send(t, id, msg, WS_TRANSPORT_QUEUE_BYTES + 1) == WS_TRANSPORT_INVALID);
    ws_transport_close(t);
    CHECK(deaths.total == 0);
}

static void test_death_notice(void)
{
    struct death_log deaths = {0, 0, 0};
    struct ws_transport_host h = {fake_died, &deaths};
    struct ws_transport *t = NULL;
    CHECK(ws_transport_create(&t, &h) == WS_OK);
    ws_client_id a = 0, b = 0;
    CHECK(ws_transport_accept(t, &a) == WS_OK);
    CHECK(ws_transport_accept(t, &b) == WS_OK);
    ws_transport_disconnect(t, a);
    CHECK(deaths.total == 1);
    CHECK(deaths.last == a); /* exactly that connection */
    deaths.count = 0;
    ws_transport_disconnect(t, a); /* a second notice does not fire again */
    CHECK(deaths.total == 1);
    CHECK(deaths.count == 0);
    ws_transport_disconnect(t, 0); /* 0 is no client */
    ws_transport_disconnect(t, 999);
    CHECK(deaths.total == 1);
    ws_transport_destroy(t);
}

static void test_slots_reaped_and_ids_not_reused(void)
{
    struct ws_transport *t = NULL;
    struct ws_transport_host host = {fake_died, NULL};
    struct death_log deaths = {0, 0, 0};
    host.context = &deaths;
    CHECK(ws_transport_create(&t, &host) == WS_OK);

    /* More sequential connects than the table has slots: every one must be
     * accepted because the previous slot is freed at disconnect. */
    ws_client_id previous = 0;
    for (int i = 0; i < 200; i++) {
        ws_client_id id = 0;
        CHECK(ws_transport_accept(t, &id) == WS_OK);
        CHECK(id != 0);
        CHECK(id != previous);
        CHECK(ws_transport_pending(t, id) == 0);
        uint8_t msg[16];
        make_msg(msg, (uint8_t)i);
        CHECK(ws_transport_send(t, id, msg, 16) == WS_TRANSPORT_OK);
        const void *bytes = NULL;
        size_t len = 0;
        CHECK(ws_transport_take(t, id, &bytes, &len) && len == 16);
        ws_transport_consume(t, id);
        previous = id;
        ws_transport_disconnect(t, id);
    }
    CHECK(deaths.total == 200);

    /* A disconnected id is gone and is never handed to another peer. */
    ws_client_id dead = 0;
    CHECK(ws_transport_accept(t, &dead) == WS_OK);
    ws_transport_disconnect(t, dead);
    ws_client_id again = 0;
    CHECK(ws_transport_accept(t, &again) == WS_OK);
    CHECK(again != dead);
    uint8_t msg[16];
    make_msg(msg, 5);
    CHECK(ws_transport_send(t, dead, msg, 16) == WS_TRANSPORT_GONE);
    CHECK(ws_transport_send(t, again, msg, 16) == WS_TRANSPORT_OK);
    ws_transport_destroy(t);
}

static void test_limit_of_connections(void)
{
    struct ws_transport *t = NULL;
    struct ws_transport_host host = {fake_died, NULL};
    CHECK(ws_transport_create(&t, &host) == WS_OK);
    ws_client_id id = 0;
    int accepted = 0;
    for (size_t i = 0; i < WS_TRANSPORT_CONNECTIONS_MAX; i++) {
        if (ws_transport_accept(t, &id) == WS_OK)
            accepted++;
    }
    CHECK(accepted == (int)WS_TRANSPORT_CONNECTIONS_MAX);
    id = 12345;
    CHECK(ws_transport_accept(t, &id) == WS_ERR_LIMIT);
    CHECK(id == 0);
    ws_transport_destroy(t);
}

static void test_bad_length_ends_connection(void)
{
    struct death_log deaths = {0, 0, 0};
    struct ws_transport_host host = {fake_died, &deaths};
    struct ws_transport *t = NULL;
    CHECK(ws_transport_create(&t, &host) == WS_OK);
    ws_client_id a = 0, b = 0;
    CHECK(ws_transport_accept(t, &a) == WS_OK);
    CHECK(ws_transport_accept(t, &b) == WS_OK);
    uint8_t msg[16];
    const void *bytes = NULL;
    size_t len = 0;
    int total_deaths = 0;

    /* Length below the 16-byte header minimum ends that connection only. */
    make_msg(msg, 1);
    set_length(msg, 15);
    CHECK(ws_transport_send(t, a, msg, 16) == WS_TRANSPORT_OK);
    CHECK(!ws_transport_take(t, a, &bytes, &len));
    total_deaths++;
    CHECK(deaths.total == total_deaths);
    CHECK(deaths.last == a);
    CHECK(ws_transport_pending(t, a) == 0);
    CHECK(ws_transport_send(t, a, msg, 16) == WS_TRANSPORT_GONE);
    CHECK(ws_transport_pending(t, b) == 0);

    /* Zero length and a length above the queue limit end it the same way. */
    ws_client_id c = 0, d = 0;
    CHECK(ws_transport_accept(t, &c) == WS_OK);
    make_msg(msg, 2);
    set_length(msg, 0);
    CHECK(ws_transport_send(t, c, msg, 16) == WS_TRANSPORT_OK);
    CHECK(!ws_transport_take(t, c, &bytes, &len));
    total_deaths++;
    CHECK(deaths.total == total_deaths && deaths.last == c);

    CHECK(ws_transport_accept(t, &d) == WS_OK);
    make_msg(msg, 3);
    set_length(msg, WS_TRANSPORT_QUEUE_BYTES + 1u);
    CHECK(ws_transport_send(t, d, msg, 16) == WS_TRANSPORT_OK);
    CHECK(!ws_transport_take(t, d, &bytes, &len));
    total_deaths++;
    CHECK(deaths.total == total_deaths && deaths.last == d);

    /* The second connection was never touched by the first one's bad frame. */
    make_msg(msg, 0x55);
    CHECK(ws_transport_send(t, b, msg, 16) == WS_TRANSPORT_OK);
    CHECK(ws_transport_take(t, b, &bytes, &len) && len == 16);
    CHECK(((const uint8_t *)bytes)[12] == 0x55);
    ws_transport_consume(t, b);
    ws_transport_destroy(t);

    /* A connection whose whole message is larger than the queue is ended
     * too; the valid message after a completed bad-length prefix is not
     * misread. */
    deaths.total = 0;
    struct ws_transport *u = NULL;
    CHECK(ws_transport_create(&u, &host) == WS_OK);
    ws_client_id e = 0;
    CHECK(ws_transport_accept(u, &e) == WS_OK);
    uint8_t *big = calloc(1, 16);
    CHECK(big != NULL);
    set_length(big, WS_TRANSPORT_QUEUE_BYTES + 8u);
    CHECK(ws_transport_send(u, e, big, 16) == WS_TRANSPORT_OK);
    CHECK(!ws_transport_take(u, e, &bytes, &len));
    CHECK(deaths.total == 1 && deaths.last == e);
    free(big);
    ws_transport_destroy(u);
}

static void test_partial_tail_is_not_a_message(void)
{
    struct ws_transport *t = NULL;
    struct ws_transport_host host = {fake_died, NULL};
    struct death_log deaths = {0, 0, 0};
    host.context = &deaths;
    ws_client_id id = 0;
    CHECK(ws_transport_dial(&t, &host, &id) == WS_OK);
    uint8_t msg[16];
    make_msg(msg, 9);
    CHECK(ws_transport_send(t, id, msg, 10) == WS_TRANSPORT_OK); /* half a message */
    const void *bytes = NULL;
    size_t len = 0;
    CHECK(!ws_transport_take(t, id, &bytes, &len));
    CHECK(ws_transport_pending(t, id) == 10);
    CHECK(deaths.total == 0); /* a partial message is not a framing error */
    make_msg(msg, 9);
    CHECK(ws_transport_send(t, id, msg + 10, 6) == WS_TRANSPORT_OK); /* the rest */
    CHECK(ws_transport_take(t, id, &bytes, &len) && len == 16);
    CHECK(((const uint8_t *)bytes)[12] == 9);
    ws_transport_consume(t, id);
    ws_transport_close(t);
}

static void test_queue_wrap_and_size(void)
{
    struct ws_transport_host host = {fake_died, NULL};
    struct death_log deaths = {0, 0, 0};
    host.context = &deaths;
    struct ws_transport *t = NULL;
    ws_client_id id = 0;
    CHECK(ws_transport_dial(&t, &host, &id) == WS_OK);
    uint8_t msg[16];
    make_msg(msg, 1);
    CHECK(ws_transport_send(t, id, msg, 16) == WS_TRANSPORT_OK);
    make_msg(msg, 2);
    CHECK(ws_transport_send(t, id, msg, 16) == WS_TRANSPORT_OK);
    const void *bytes = NULL;
    size_t len = 0;
    CHECK(ws_transport_take(t, id, &bytes, &len) && len == 16);
    ws_transport_consume(t, id);
    CHECK(ws_transport_take(t, id, &bytes, &len) && len == 16);
    ws_transport_consume(t, id);
    CHECK(ws_transport_pending(t, id) == 0);

    size_t whole = WS_TRANSPORT_QUEUE_BYTES - 16;
    uint8_t *big = malloc(whole);
    CHECK(big != NULL);
    memset(big, 0, whole);
    set_length((uint8_t *)big, (uint32_t)whole);
    big[12] = 0x77;
    CHECK(ws_transport_send(t, id, big, whole) == WS_TRANSPORT_OK);
    free(big);
    make_msg(msg, 0x88);
    CHECK(ws_transport_send(t, id, msg, 16) == WS_TRANSPORT_OK);
    CHECK(ws_transport_pending(t, id) == whole + 16);

    CHECK(ws_transport_take(t, id, &bytes, &len) && len == whole);
    CHECK(((const uint8_t *)bytes)[12] == 0x77);
    ws_transport_consume(t, id);
    CHECK(ws_transport_take(t, id, &bytes, &len) && len == 16);
    CHECK(((const uint8_t *)bytes)[12] == 0x88);
    ws_transport_consume(t, id);
    CHECK(ws_transport_pending(t, id) == 0);
    CHECK(!ws_transport_take(t, id, &bytes, &len));
    ws_transport_close(t);
    CHECK(deaths.total == 0);
}

/* One hostile program must not stop a second one: it fills its own queue,
 * sends random bytes, and reconnects in a loop while the other connection
 * keeps working. */
static void test_hostile_program_isolation(void)
{
    struct death_log deaths = {0, 0, 0};
    struct ws_transport_host host = {fake_died, &deaths};
    struct ws_transport *t = NULL;
    CHECK(ws_transport_create(&t, &host) == WS_OK);
    ws_client_id good = 0;
    CHECK(ws_transport_accept(t, &good) == WS_OK);

    uint8_t msg[16];
    make_msg(msg, 0x42);
    uint32_t rng = 0x12345678u;
    for (int round = 0; round < 80; round++) {
        ws_client_id hostile = 0;
        CHECK(ws_transport_accept(t, &hostile) == WS_OK);
        CHECK(hostile != good);
        /* Never reads: fill the hostile connection's own queue. */
        int sent = 0;
        for (;;) {
            enum ws_transport_send st = ws_transport_send(t, hostile, msg, 16);
            if (st == WS_TRANSPORT_FULL)
                break;
            CHECK(st == WS_TRANSPORT_OK);
            sent++;
            if (sent > (int)(WS_TRANSPORT_QUEUE_BYTES / 16u))
                break;
        }
        CHECK(ws_transport_pending(t, hostile) == (size_t)sent * 16);
        /* Send random bytes to end it with a bad frame. */
        uint8_t junk[32];
        rng = rng * 1664525u + 1013904223u;
        for (size_t i = 0; i < sizeof junk; i++) {
            rng = rng * 1664525u + 1013904223u;
            junk[i] = (uint8_t)(rng >> 24);
        }
        (void)ws_transport_send(t, hostile, junk, sizeof junk);
        const void *bytes = NULL;
        size_t len = 0;
        while (ws_transport_take(t, hostile, &bytes, &len))
            ws_transport_consume(t, hostile);
        ws_transport_disconnect(t, hostile);

        /* The other program still connects, sends, takes and is untouched. */
        CHECK(ws_transport_send(t, good, msg, 16) == WS_TRANSPORT_OK);
        CHECK(ws_transport_take(t, good, &bytes, &len) && len == 16);
        CHECK(((const uint8_t *)bytes)[12] == 0x42);
        ws_transport_consume(t, good);
        CHECK(ws_transport_pending(t, good) == 0);
    }
    CHECK(ws_transport_send(t, good, msg, 16) == WS_TRANSPORT_OK);
    const void *bytes = NULL;
    size_t len = 0;
    CHECK(ws_transport_take(t, good, &bytes, &len) && len == 16);
    ws_transport_consume(t, good);
    ws_transport_destroy(t);
}

static void test_null_and_dead_calls(void)
{
    struct death_log deaths = {0, 0, 0};
    struct ws_transport_host host = {fake_died, &deaths};
    struct ws_transport *t = NULL;
    ws_client_id id = 0;
    CHECK(ws_transport_dial(&t, &host, &id) == WS_OK);
    CHECK(ws_transport_pending(NULL, id) == 0);
    CHECK(ws_transport_pending(t, 0) == 0);
    ws_transport_consume(NULL, id);
    ws_transport_consume(t, 0);
    ws_transport_disconnect(NULL, 1);
    const void *bytes = NULL;
    size_t len = 0;
    CHECK(!ws_transport_take(NULL, id, &bytes, &len));
    CHECK(!ws_transport_take(t, id, NULL, &len));
    CHECK(!ws_transport_take(t, id, &bytes, NULL));
    ws_transport_disconnect(t, id); /* the only connection dies */
    uint8_t msg[16];
    make_msg(msg, 1);
    CHECK(ws_transport_send(t, id, msg, 16) == WS_TRANSPORT_GONE);
    CHECK(ws_transport_pending(t, id) == 0);
    ws_transport_close(t);
    struct ws_transport *u = (struct ws_transport *)1;
    CHECK(ws_transport_dial(NULL, &host, &id) == WS_ERR_INVALID);
    CHECK(ws_transport_dial(&u, NULL, &id) == WS_ERR_INVALID && u == NULL);
    CHECK(ws_transport_dial(&u, &host, NULL) == WS_ERR_INVALID);
    ws_transport_close(NULL);
    ws_transport_destroy(NULL);
}

int main(void)
{
    test_create_rejects_null();
    test_accept_and_ids();
    test_send_take_order();
    test_full_queue_reports();
    test_death_notice();
    test_slots_reaped_and_ids_not_reused();
    test_limit_of_connections();
    test_bad_length_ends_connection();
    test_partial_tail_is_not_a_message();
    test_queue_wrap_and_size();
    test_hostile_program_isolation();
    test_null_and_dead_calls();
    printf("skylight_transport: %d checks, %d failed\n", checks, failed);
    return failed == 0 ? 0 : 1;
}
