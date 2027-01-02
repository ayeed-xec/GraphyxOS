/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* The messages between launchd and launchd_sockets (sockets_wire.c). */

#include "check.h"
#include "sockets_wire.h"

#include <stdlib.h>
#include <string.h>

static struct sockets_request request;

static bool same_text(const char *a, const char *b)
{
    return a == NULL || b == NULL ? a == b : strcmp(a, b) == 0;
}

static void test_round_trip(void)
{
    static const struct socket_entry entries[] = {
        {.id = 7,
         .type = SOCKET_DATAGRAM,
         .family = SOCKET_IPV6,
         .protocol = 17,
         .node = "host.example",
         .service = "domain"},
        {.id = 0xfffffffe,
         .type = SOCKET_STREAM,
         .family = SOCKET_UNIX,
         .path = "/tmp/x",
         .mode_set = true,
         .mode = 0600,
         .owner_set = true,
         .owner = 0xfffffffe,
         .group_set = true,
         .group = 20},
        {.id = 1,
         .type = SOCKET_SEQPACKET,
         .family = SOCKET_ANY,
         .connects = true,
         .node = "a",
         .service = "1"},
    };
    size_t size = sockets_request_size(entries, 3);
    unsigned char *bytes = malloc(size);

    CHECK(size == SOCKETS_HEADER_BYTES + 3 * SOCKETS_ENTRY_BYTES + 12 + 6 + 6 + 2);
    sockets_request_encode(SOCKETS_MAKE, entries, 3, bytes);
    CHECK(sockets_request_length(bytes) == size);
    CHECK(sockets_request_decode(bytes, size, &request));
    CHECK(request.kind == SOCKETS_MAKE && request.count == 3);
    for (size_t i = 0; i < 3; i++) {
        const struct socket_entry *a = &entries[i];
        const struct socket_entry *b = &request.entries[i];

        CHECK(a->id == b->id && a->type == b->type && a->family == b->family &&
              a->protocol == b->protocol && a->connects == b->connects);
        CHECK(same_text(a->node, b->node) && same_text(a->service, b->service) &&
              same_text(a->path, b->path));
        CHECK(a->mode_set == b->mode_set && a->mode == b->mode && a->owner_set == b->owner_set &&
              a->owner == b->owner && a->group_set == b->group_set && a->group == b->group);
    }
    /* One byte less or more is another message. */
    for (size_t length = 0; length < size; length++) {
        CHECK(!sockets_request_decode(bytes, length, &request));
    }
    free(bytes);
}

/* What the program would do with one entry, changed in one way. */
static bool allowed(enum sockets_request_kind kind, struct socket_entry entry)
{
    unsigned char bytes[SOCKETS_REQUEST_MAX];
    size_t size = sockets_request_size(&entry, 1);

    if (size == 0) {
        return false;
    }
    sockets_request_encode(kind, &entry, 1, bytes);
    return sockets_request_decode(bytes, size, &request);
}

static void test_refused(void)
{
    const struct socket_entry path = {.type = SOCKET_STREAM, .family = SOCKET_UNIX, .path = "/a/b"};
    const struct socket_entry port = {
        .type = SOCKET_STREAM, .family = SOCKET_IPV4, .service = "80"};
    struct socket_entry e;
    char text[SOCKET_PATH_MAX + 1];
    static struct socket_entry many[JOB_SOCKETS_MAX + 1];

    CHECK(allowed(SOCKETS_MAKE, path) && allowed(SOCKETS_MAKE, port));
    CHECK(allowed(SOCKETS_REMOVE, path) && !allowed(SOCKETS_REMOVE, port));
    CHECK(!allowed((enum sockets_request_kind)3, path));
    memset(text, 'a', sizeof(text));
    text[0] = '/';
    text[SOCKET_PATH_MAX - 1] = '\0';
    e = path;
    e.path = text;
    CHECK(strlen(text) == 103 && allowed(SOCKETS_MAKE, e));
    text[SOCKET_PATH_MAX - 1] = 'a';
    text[SOCKET_PATH_MAX] = '\0';
    CHECK(!allowed(SOCKETS_MAKE, e));
    e.path = "a/b";
    CHECK(!allowed(SOCKETS_MAKE, e));
    e.path = "/a/";
    CHECK(!allowed(SOCKETS_MAKE, e));
    e.path = "";
    CHECK(!allowed(SOCKETS_MAKE, e));
    e = path;
    e.family = SOCKET_IPV4;
    CHECK(!allowed(SOCKETS_MAKE, e));
    e = path;
    e.mode = 01000;
    CHECK(!allowed(SOCKETS_MAKE, e));
    e = port;
    e.family = SOCKET_ANY;
    CHECK(!allowed(SOCKETS_MAKE, e));
    e.connects = true;
    CHECK(!allowed(SOCKETS_MAKE, e));
    e.node = "h";
    CHECK(allowed(SOCKETS_MAKE, e));
    CHECK(sockets_request_size(many, 0) == 0);
    CHECK(sockets_request_size(many, JOB_SOCKETS_MAX) != 0);
    CHECK(sockets_request_size(many, JOB_SOCKETS_MAX + 1) == 0);
}

static void test_answer(void)
{
    const struct socket_answer in = {0x01020304, 48, 0xfffffffffffffff1ull, 2};
    unsigned char bytes[SOCKETS_ANSWER_BYTES];
    struct socket_answer out;

    socket_answer_encode(&in, bytes);
    CHECK(socket_answer_decode(bytes, &out));
    CHECK(out.id == in.id && out.error == 48 && out.device == in.device && out.inode == 2);
    bytes[0] ^= 1;
    CHECK(!socket_answer_decode(bytes, &out));
    bytes[0] ^= 1;
    bytes[9] = 1;
    CHECK(!socket_answer_decode(bytes, &out));
}

/* Bytes that are nearly right, in blocks of their exact size so that ASan sees a step too far. */
static void test_fuzz(void)
{
    uint64_t seed = 424;
    size_t good = 0;

    for (int round = 0; round < 40000; round++) {
        struct socket_entry entries[3];
        size_t count = 1 + next_random(&seed) % 3;
        size_t size;
        unsigned char *bytes;

        memset(entries, 0, sizeof(entries));
        for (size_t i = 0; i < count; i++) {
            entries[i].type = SOCKET_STREAM;
            entries[i].family = i % 2 == 0 ? SOCKET_UNIX : SOCKET_IPV4;
            entries[i].path = i % 2 == 0 ? "/tmp/socket" : NULL;
            entries[i].service = i % 2 == 0 ? NULL : "80";
        }
        size = sockets_request_size(entries, count);
        bytes = malloc(size);
        sockets_request_encode(SOCKETS_MAKE, entries, count, bytes);
        for (uint32_t n = next_random(&seed) % 4; n != 0; n--) {
            bytes[next_random(&seed) % size] = (unsigned char)next_random(&seed);
        }
        if (sockets_request_decode(bytes, size, &request)) {
            good++;
            for (size_t i = 0; i < request.count; i++) {
                const struct socket_entry *e = &request.entries[i];

                CHECK((e->path != NULL) == (e->family == SOCKET_UNIX) ||
                      request.kind == SOCKETS_REMOVE);
                CHECK(e->path == NULL || (e->path[0] == '/' && strlen(e->path) < SOCKET_PATH_MAX));
            }
        }
        free(bytes);
    }
    CHECK(good > 5000 && good < 40000);
}

void run_wire_tests(void)
{
    test_round_trip();
    test_refused();
    test_answer();
    test_fuzz();
}
