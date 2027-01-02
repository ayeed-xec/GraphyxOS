/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The parsers of fseventsd and its library under libFuzzer, one for each FUZZ_TARGET: 1 the request
 * that any program sends, with the stream that is made of it; 2 the kernel's records; 3 a batch,
 * as the library reads it.
 */

#include "changes.h"
#include "device.h"
#include "ids.h"
#include "streams.h"
#include "wire.h"

#include "alloc.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int LLVMFuzzerTestOneInput(const unsigned char *data, size_t size);

#define REQUIRE(condition)                                                                         \
    do {                                                                                           \
        if (!(condition)) {                                                                        \
            fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #condition);                        \
            abort();                                                                               \
        }                                                                                          \
    } while (0)

static bool is_path(const char *path, size_t bytes)
{
    return path[0] == '/' && bytes <= WIRE_PATH_BYTES && strlen(path) + 1 == bytes;
}

static void read_batch(const void *bytes, size_t length, bool must)
{
    struct batch_reader reader;
    struct wire_batch head;
    struct wire_event event;
    const char *path;
    uint32_t count = 0;

    if (!batch_open(&reader, bytes, length, &head)) {
        REQUIRE(!must);
        return;
    }
    while (batch_next(&reader, &event, &path)) {
        REQUIRE(is_path(path, event.path_bytes));
        count++;
    }
    REQUIRE(count == head.count);
}

static void *take(void *context, size_t size)
{
    (void)context;
    return malloc(size);
}

static void *resize(void *context, void *memory, size_t size)
{
    (void)context;
    return realloc(memory, size);
}

static void give(void *context, void *memory)
{
    (void)context;
    free(memory);
}

static enum sight look(void *context, const struct client *client, const char *directory, bool list)
{
    (void)context;
    (void)client;
    (void)list;
    return (enum sight)(strlen(directory) % 3);
}

static uint64_t latest(void *context)
{
    (void)context;
    return 0;
}

static bool send_it(void *context, void *port, const void *batch, size_t length)
{
    (void)context;
    (void)port;
    read_batch(batch, length, true);
    return true;
}

static void flushed(void *context, void *port, uint64_t sequence)
{
    (void)context;
    (void)port;
    (void)sequence;
}

static struct streams streams;
static struct ids ids;

static void begin(void)
{
    static const struct alloc memory = {NULL, take, resize, give};
    static const struct stream_ops ops = {
        .look = look, .latest = latest, .send = send_it, .flushed = flushed};

    if (streams.out == NULL) {
        ids_start(&ids, 0, 1000);
        REQUIRE(streams_init(&streams, &memory, &ops, &ids) == 0);
    }
}

static void request(const void *bytes, size_t size)
{
    static const struct client client = {.pid = 50, .uid = 501, .gid = 20};
    struct wire_request head;
    const char *paths;
    struct stream *stream;
    struct device_event event = {.type = DEVICE_DELETE, .files = 1};
    size_t used = 0;

    if (!wire_read_request(bytes, size, &head, &paths)) {
        return;
    }
    REQUIRE(head.path_count > 0 && head.path_count <= WIRE_PATHS_MAX);
    for (uint32_t i = 0; i < head.path_count; i++) {
        REQUIRE(is_path(paths + used, strlen(paths + used) + 1));
        used += strlen(paths + used) + 1;
    }
    REQUIRE(used == head.path_bytes);
    begin();
    if (stream_add(&streams, &client, &head, paths, NULL, 0, &stream) == 0) {
        event.file[0] = (struct device_file){paths, strlen(paths), true, 1, 1, 0040755, 502};
        streams_event(&streams, &event, 1);
        stream_flush(&streams, stream, &client);
        (void)streams_run(&streams, 2);
        stream_remove(&streams, stream);
    }
    REQUIRE(streams.count == 0 && streams.users == NULL && streams.routes.root == NULL);
}

static void records(const void *bytes, size_t size)
{
    struct device_event event;
    enum device_result result;
    size_t at = 0, before = 0;

    begin();
    while ((result = device_next(bytes, size, &at, &event)) == DEVICE_EVENT) {
        REQUIRE(at > before && at <= size);
        before = at;
        for (unsigned i = 0; i < event.files; i++) {
            REQUIRE(is_path(event.file[i].path, event.file[i].length + 1));
        }
        streams_event(&streams, &event, 1);
    }
}

int LLVMFuzzerTestOneInput(const unsigned char *data, size_t size)
{
    /* A copy of the exact size, so that one byte too many is found. */
    void *const copy = malloc(size);

    if (size > 0) {
        memcpy(copy, data, size);
    }
    switch (FUZZ_TARGET) {
    case 1:
        request(copy, size);
        break;
    case 2:
        records(copy, size);
        break;
    default:
        read_batch(copy, size, false);
        break;
    }
    free(copy);
    return 0;
}
