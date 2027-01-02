/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * check <fuzz ms> <seed>: the parts of fseventsd that need no kernel. The records are written here
 * by the layout of bsd/sys/fsevents.h, and a naive comparison of paths judges the table of routes.
 */

#include "../launchd/check.h"
#include "alloc.h"
#include "changes.h"
#include "device.h"
#include "ids.h"
#include "routes.h"
#include "saved.h"
#include "streams.h"
#include "wire.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

int checks;
int failures;

static uint64_t state;

static uint32_t random_below(uint32_t limit)
{
    state ^= state << 13;
    state ^= state >> 7;
    state ^= state << 17;
    return (uint32_t)(state >> 32) % limit;
}

static double now_ms(void)
{
    struct timespec t;

    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec * 1e3 + (double)t.tv_nsec / 1e6;
}

/* ---- records ---- */

struct buffer {
    unsigned char bytes[8192];
    size_t length;
};

static void put(struct buffer *b, const void *data, size_t size)
{
    memcpy(b->bytes + b->length, data, size);
    b->length += size;
}

static void put16(struct buffer *b, uint16_t value)
{
    put(b, &value, sizeof(value));
}

static void put32(struct buffer *b, uint32_t value)
{
    put(b, &value, sizeof(value));
}

static void begin(struct buffer *b, uint32_t type, uint32_t pid)
{
    put32(b, type);
    put32(b, pid);
}

static void put_bytes(struct buffer *b, uint16_t kind, const void *data, size_t size)
{
    put16(b, kind);
    put16(b, (uint16_t)size);
    put(b, data, size);
}

static void put_path(struct buffer *b, const char *path)
{
    put_bytes(b, 2, path, strlen(path) + 1);
}

static void put_info(struct buffer *b, uint64_t ino, uint32_t dev, uint32_t mode, uint32_t uid)
{
    put16(b, 12);
    put16(b, 24);
    put(b, &ino, sizeof(ino));
    put32(b, dev);
    put32(b, mode);
    put32(b, uid);
    put32(b, 0);
}

static void finish(struct buffer *b, uint64_t time)
{
    put_bytes(b, 5, &time, sizeof(time));
    put16(b, 0xb33f);
}

static void three_records(struct buffer *b)
{
    b->length = 0;
    begin(b, 0, 77);
    put_path(b, "/a/b");
    put_info(b, 1ull << 40, 16777217, 0100644, 501);
    finish(b, 1000);
    begin(b, 0x1003, 78);
    put_path(b, "/a/b");
    put_info(b, 23, 16777217, 0100600, 0);
    put_path(b, "/a/c");
    finish(b, 1001);
    begin(b, 999, 0);
    put16(b, 0xb33f);
}

static void test_records(void)
{
    static struct buffer b;
    struct device_event e;
    size_t at = 0;
    size_t middle;

    three_records(&b);
    CHECK_INT(device_next(b.bytes, b.length, &at, &e), DEVICE_EVENT);
    CHECK_INT(e.type, 0);
    CHECK_INT(e.flags, 0);
    CHECK_INT(e.pid, 77);
    CHECK_INT(e.time, 1000);
    CHECK_INT(e.files, 1);
    CHECK(strcmp(e.file[0].path, "/a/b") == 0);
    CHECK_INT(e.file[0].length, 4);
    CHECK(e.file[0].known);
    CHECK_INT(e.file[0].ino, 1ll << 40);
    CHECK_INT(e.file[0].dev, 16777217);
    CHECK_INT(e.file[0].mode, 0100644);
    CHECK_INT(e.file[0].uid, 501);
    middle = at;
    CHECK_INT(device_next(b.bytes, b.length, &at, &e), DEVICE_EVENT);
    CHECK_INT(e.type, 3);
    CHECK_INT(e.flags, 1);
    CHECK_INT(e.files, 2);
    CHECK_INT(e.file[0].ino, 23);
    CHECK(strcmp(e.file[1].path, "/a/c") == 0);
    CHECK(!e.file[1].known);
    CHECK_INT(device_next(b.bytes, b.length, &at, &e), DEVICE_EVENT);
    CHECK_INT(e.type, 999);
    CHECK_INT(e.files, 0);
    CHECK_INT(device_next(b.bytes, b.length, &at, &e), DEVICE_END);

    /* Cut anywhere inside the first record. */
    for (size_t length = 1; length < middle; length++) {
        at = 0;
        CHECK_INT(device_next(b.bytes, length, &at, &e), DEVICE_MALFORMED);
        CHECK_INT(at, 0);
    }
}

static enum device_result with(uint16_t kind, const void *data, size_t size)
{
    static struct buffer b;
    struct device_event e;
    size_t at = 0;

    b.length = 0;
    begin(&b, 0, 1);
    put_bytes(&b, kind, data, size);
    finish(&b, 1);
    return device_next(b.bytes, b.length, &at, &e);
}

static void test_bad_records(void)
{
    static char path[1100];

    CHECK_INT(with(2, "/", 2), DEVICE_EVENT);
    CHECK_INT(with(2, "a", 2), DEVICE_MALFORMED);
    CHECK_INT(with(2, "/a", 2), DEVICE_MALFORMED);
    CHECK_INT(with(2, "/\0a", 4), DEVICE_MALFORMED);
    CHECK_INT(with(2, "", 0), DEVICE_MALFORMED);
    CHECK_INT(with(12, path, 24), DEVICE_MALFORMED); /* of no path */
    CHECK_INT(with(5, path, 4), DEVICE_MALFORMED);
    CHECK_INT(with(0x77, path, 40), DEVICE_EVENT);
    memset(path, 'x', sizeof(path));
    path[0] = '/';
    path[1023] = 0;
    CHECK_INT(with(2, path, 1024), DEVICE_EVENT);
    path[1023] = 'x';
    path[1024] = 0;
    CHECK_INT(with(2, path, 1025), DEVICE_MALFORMED);
}

/* Whatever the bytes are, what comes out lies inside of them; the copy has no spare byte. */
static void fuzz_records(unsigned ms)
{
    const double until = now_ms() + ms;
    static struct buffer b;
    unsigned long runs = 0, events = 0, wrong = 0;

    while (now_ms() < until) {
        for (int i = 0; i < 1000; i++, runs++) {
            struct device_event e;
            unsigned char *copy;
            size_t length, at = 0;

            three_records(&b);
            for (uint32_t n = random_below(4); n > 0; n--) {
                b.bytes[random_below((uint32_t)b.length)] = (unsigned char)random_below(256);
            }
            length = random_below(4) == 0 ? random_below((uint32_t)b.length) : b.length;
            copy = malloc(length + 1);
            memcpy(copy + 1, b.bytes, length); /* and not where a word begins */
            while (device_next(copy + 1, length, &at, &e) == DEVICE_EVENT) {
                events++;
                for (unsigned f = 0; f < e.files; f++) {
                    wrong +=
                        e.file[f].path[0] != '/' || strlen(e.file[f].path) != e.file[f].length ||
                        (const unsigned char *)e.file[f].path < copy + 1 ||
                        (const unsigned char *)e.file[f].path + e.file[f].length >= copy + 1 + at;
                }
            }
            free(copy);
        }
    }
    CHECK_INT(wrong, 0);
    CHECK(events > 0);
    printf("fseventsd: fuzzer: %lu buffers, %lu events\n", runs, events);
}

/* ---- numbers ---- */

static void test_ids(void)
{
    const uint64_t clock = 1800000000ull;
    struct ids ids;
    uint64_t end, last;

    CHECK(ids_start(&ids, 0, clock));
    CHECK_INT(ids.next, clock << 20);
    end = ids_wanted(&ids);
    CHECK_INT(end, (clock << 20) + IDS_BLOCK);
    ids_reserved(&ids, end);
    CHECK_INT(ids_wanted(&ids), 0);
    last = 0;
    for (uint64_t i = 0; i < IDS_BLOCK / 2; i++) {
        const uint64_t id = ids_take(&ids);

        CHECK(id > last);
        last = id;
    }
    CHECK(ids_wanted(&ids) > end);
    CHECK(!ids.unsaved);

    /* A power cut now: the next session starts at the end of the block, or at a later clock. */
    CHECK(ids_start(&ids, end, clock));
    CHECK_INT(ids.next, end);
    CHECK(ids_start(&ids, end, clock + 100));
    CHECK_INT(ids.next, (clock + 100) << 20);
    /* The clock is not set, or went back. */
    CHECK(ids_start(&ids, end, 0));
    CHECK_INT(ids.next, end);

    /* The disk does not take it: numbers go on, and nobody may keep them. */
    CHECK_INT(ids_take(&ids), end);
    CHECK(ids.unsaved);
    CHECK_INT(ids_take(&ids), end + 1);

    /* An older answer of the disk changes nothing. */
    ids_start(&ids, 0, clock);
    ids_reserved(&ids, (clock << 20) + 10);
    ids_reserved(&ids, (clock << 20) + 5);
    CHECK_INT(ids.reserved, (clock << 20) + 10);

    /* What no session can have saved. */
    CHECK(!ids_start(&ids, UINT64_MAX, clock));
    CHECK_INT(ids.next, clock << 20);
    CHECK(ids.unsaved);
    CHECK(ids_start(&ids, 0, UINT64_MAX));
    CHECK_INT(ids.next, 1);
    /* Exact as floating point in 200 years. */
    CHECK(ids_start(&ids, 0, clock + 200ull * 366 * 86400));
    CHECK(ids.next > clock << 20 && ids.next < IDS_LIMIT);
}

/* ---- routes ---- */

static long alive;
static long until_failure = -1;

static void *take_memory(void *ctx, size_t size)
{
    (void)ctx;
    if (until_failure == 0) {
        return NULL;
    }
    until_failure -= until_failure > 0;
    alive++;
    return malloc(size);
}

static void *resize_memory(void *ctx, void *ptr, size_t size)
{
    (void)ctx;
    alive += ptr == NULL;
    return realloc(ptr, size);
}

static void free_memory(void *ctx, void *ptr)
{
    (void)ctx;
    alive -= ptr != NULL;
    free(ptr);
}

static const struct alloc memory = {NULL, take_memory, resize_memory, free_memory};

static void count(void *context, struct route *route)
{
    (void)route;
    ++*(int *)context;
}

static int found_at(const struct routes *table, const char *path)
{
    int n = 0;

    route_find(table, path, strlen(path), count, &n);
    return n;
}

static int below(const struct routes *table, const char *path)
{
    int n = 0;

    route_below(table, path, strlen(path), count, &n);
    return n;
}

static void test_routes(void)
{
    static const char *const bad[] = {"",     "a",     "a/b", "//", "/a/",   "/a//b",
                                      "/./a", "/a/..", "/..", "/.", "/a/./b"};
    static char longest[1100];
    struct routes table = {.mem = &memory};
    struct route one = {0}, two = {0}, all = {0};

    CHECK_INT(found_at(&table, "/a"), 0);
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        CHECK_INT(route_add(&table, &one, bad[i]), EINVAL);
    }
    memset(longest, 'x', sizeof(longest));
    longest[0] = '/';
    longest[1024] = 0;
    CHECK_INT(route_add(&table, &one, longest), EINVAL);
    longest[1023] = 0;
    CHECK_INT(route_add(&table, &one, longest), 0);
    CHECK_INT(found_at(&table, longest), 1);
    route_remove(&table, &one);
    CHECK_INT(alive, 0);

    CHECK_INT(route_add(&table, &one, "/a/b"), 0);
    CHECK_INT(route_add(&table, &two, "/a/b/c"), 0);
    CHECK_INT(route_add(&table, &all, "/"), 0);
    CHECK_INT(found_at(&table, "/"), 1);
    CHECK_INT(found_at(&table, "/a"), 1);
    CHECK_INT(found_at(&table, "/a/b"), 2);
    CHECK_INT(found_at(&table, "/a/bc"), 1);
    CHECK_INT(found_at(&table, "/a/b/c/d/e"), 3);
    CHECK_INT(found_at(&table, "/b/a/b"), 1);
    route_remove(&table, &one);
    route_remove(&table, &one);
    CHECK_INT(found_at(&table, "/a/b/c"), 2);
    route_remove(&table, &all);
    route_remove(&table, &two);
    CHECK_INT(alive, 0);

    /* Those that want to hear of a change above them. */
    CHECK_INT(below(&table, "/"), 0);
    one.root = two.root = true;
    CHECK_INT(route_add(&table, &one, "/a/b"), 0);
    CHECK_INT(route_add(&table, &two, "/a/b/c/d"), 0);
    CHECK_INT(route_add(&table, &all, "/a/c"), 0);
    CHECK_INT(below(&table, "/"), 2);
    CHECK_INT(below(&table, "/a"), 2);
    CHECK_INT(below(&table, "/a/b"), 2);
    CHECK_INT(below(&table, "/a/b/c"), 1);
    CHECK_INT(below(&table, "/a/b/c/d"), 1);
    CHECK_INT(below(&table, "/a/b/c/d/e"), 0);
    CHECK_INT(below(&table, "/a/c"), 0);
    route_remove(&table, &one);
    CHECK_INT(below(&table, "/a"), 1);
    route_remove(&table, &two);
    CHECK_INT(below(&table, "/a"), 0);
    route_remove(&table, &all);
    one.root = two.root = false;
    CHECK_INT(alive, 0);

    /* Memory ends at each place; nothing of a path that did not fit stays. */
    for (long n = 0;; n++) {
        int error;

        until_failure = n;
        error = route_add(&table, &one, "/p/q/r/s");
        until_failure = -1;
        if (error == 0) {
            CHECK(n >= 5);
            break;
        }
        CHECK_INT(error, ENOMEM);
        CHECK_INT(alive, 0);
    }
    route_remove(&table, &one);
    CHECK_INT(alive, 0);
}

static void random_path(char *to, uint32_t deepest)
{
    const uint32_t depth = random_below(deepest + 1);

    strcpy(to, "/");
    for (uint32_t i = 0; i < depth; i++) {
        static const char *const names[] = {"a", "b", "ab", "x.y", "...", "A"};

        strcat(to, i > 0 ? "/" : "");
        strcat(to, names[random_below(6)]);
    }
}

static int is_below(const char *path, const char *top)
{
    const size_t length = strlen(top);

    return length == 1 ||
           (strncmp(path, top, length) == 0 && (path[length] == 0 || path[length] == '/'));
}

/* A thousand streams that come and go, against a comparison with each path. */
static void model_routes(void)
{
    enum { STREAMS = 1000 };
    static struct route routes[STREAMS];
    static char paths[STREAMS][64];
    struct routes table = {.mem = &memory};
    int wrong = 0;

    for (int i = 0; i < 20000; i++) {
        const uint32_t n = random_below(STREAMS);
        char path[64];

        if (routes[n].node != NULL) {
            route_remove(&table, &routes[n]);
        }
        else {
            random_path(paths[n], 4);
            routes[n].root = random_below(4) == 0;
            wrong += route_add(&table, &routes[n], paths[n]) != 0;
        }
        if (i % 20 == 0) {
            int want = 0;

            random_path(path, 7);
            for (int s = 0; s < STREAMS; s++) {
                want += routes[s].node != NULL && is_below(path, paths[s]);
            }
            wrong += found_at(&table, path) != want;
            want = 0;
            random_path(path, 4);
            for (int s = 0; s < STREAMS; s++) {
                want += routes[s].node != NULL && routes[s].root && is_below(paths[s], path);
            }
            wrong += below(&table, path) != want;
        }
    }
    CHECK_INT(wrong, 0);
    for (int s = 0; s < STREAMS; s++) {
        route_remove(&table, &routes[s]);
    }
    CHECK_INT(alive, 0);
}

/* The cost must not depend on the number of streams. */
static void measure_routes(void)
{
    enum { MOST = 10000, EVENTS = 200000 };
    static struct route routes[MOST];
    struct routes table = {.mem = &memory};
    int made = 0;

    for (int streams = 1; streams <= MOST; streams *= 100) {
        static const char event[] = "/Users/somebody/Library/Caches/example/files/one";
        double begin_ms;
        int n = 0;

        for (; made < streams; made++) {
            char path[64];

            snprintf(path, sizeof(path), "/Users/somebody/Library/other%d", made);
            CHECK_INT(route_add(&table, &routes[made], path), 0);
        }
        begin_ms = now_ms();
        for (int i = 0; i < EVENTS; i++) {
            route_find(&table, event, sizeof(event) - 1, count, &n);
        }
        CHECK_INT(n, 0);
        printf("fseventsd: %d streams: %.0f ns for an event\n", streams,
               (now_ms() - begin_ms) * 1e6 / EVENTS);
    }
    while (made > 0) {
        route_remove(&table, &routes[--made]);
    }
    CHECK_INT(alive, 0);
}

static void test_saved(void)
{
    unsigned char bytes[SAVED_BYTES];

    saved_make(bytes, 1234567890123);
    CHECK_INT(saved_parse(bytes, sizeof(bytes)), 1234567890123);
    CHECK_INT(saved_parse(bytes, sizeof(bytes) - 1), 0);
    for (size_t i = 0; i < sizeof(bytes); i++) {
        bytes[i] ^= 0x10;
        CHECK_INT(saved_parse(bytes, sizeof(bytes)), 0);
        bytes[i] ^= 0x10;
    }
}

/* ---- messages ---- */

static size_t make_request(unsigned char *to, const char *paths, size_t bytes, uint32_t count_)
{
    const struct wire_request head = {.version = WIRE_VERSION,
                                      .since = UINT64_MAX,
                                      .latency = 1000,
                                      .path_count = count_,
                                      .path_bytes = (uint32_t)bytes};

    memcpy(to, &head, sizeof(head));
    memcpy(to + sizeof(head), paths, bytes);
    return sizeof(head) + bytes;
}

static bool reads(const char *paths, size_t bytes, uint32_t count_)
{
    static unsigned char message[WIRE_REQUEST_MAX + 64];
    struct wire_request head;
    const char *first;

    return wire_read_request(message, make_request(message, paths, bytes, count_), &head, &first);
}

static void test_requests(void)
{
    static const char two[] = "/a\0/b/c";
    static char many[WIRE_REQUEST_MAX];
    unsigned char message[72];
    struct wire_request head;
    const char *first;
    const size_t length = make_request(message, two, sizeof(two), 2);

    CHECK(wire_read_request(message, length, &head, &first));
    CHECK_INT(head.since, -1);
    CHECK_INT(head.path_count, 2);
    CHECK(strcmp(first, "/a") == 0 && strcmp(first + 3, "/b/c") == 0);
    for (size_t cut = 0; cut < length; cut++) {
        CHECK(!wire_read_request(message, cut, &head, &first));
    }
    CHECK(!wire_read_request(message, length + 1, &head, &first));
    message[0] ^= 2;
    CHECK(!wire_read_request(message, length, &head, &first));

    CHECK(!reads(two, sizeof(two), 1));
    CHECK(!reads(two, sizeof(two), 3));
    CHECK(!reads(two, sizeof(two), 0));
    CHECK(!reads(two, sizeof(two), UINT32_MAX));
    CHECK(!reads("a", 2, 1));
    CHECK(!reads("", 1, 1));
    CHECK(!reads("/a", 2, 1)); /* no 0 */
    for (size_t i = 0; i < sizeof(many); i++) {
        many[i] = i % 2 == 0 ? '/' : 0;
    }
    CHECK(reads(many, 2 * WIRE_PATHS_MAX, WIRE_PATHS_MAX));
    CHECK(!reads(many, 2 * (WIRE_PATHS_MAX + 1), WIRE_PATHS_MAX + 1));
    memset(many, 'x', 1100);
    many[0] = '/';
    many[1023] = 0;
    CHECK(reads(many, 1024, 1));
    many[1023] = 'x';
    many[1024] = 0;
    CHECK(!reads(many, 1025, 1));
}

static _Alignas(8) unsigned char batch_bytes[WIRE_BATCH_MAX];

static void test_batches(void)
{
    struct batch batch = {.bytes = batch_bytes};
    struct batch_reader reader;
    struct wire_batch head;
    struct wire_event event;
    const char *path;
    char name[64];
    uint64_t id = 100;
    int wrong = 0;

    memset(batch_bytes, 0xee, sizeof(batch_bytes));
    batch_begin(&batch);
    batch_finish(&batch, 77, 1);
    CHECK(batch_open(&reader, batch_bytes, batch.used, &head));
    CHECK(!batch_next(&reader, &event, &path));

    /* Names of each length, so that each padding is there. */
    for (int n = 1; n <= 40; n++) {
        memset(name, 'n', sizeof(name));
        name[0] = '/';
        name[n] = 0;
        batch_add(&batch, &(struct wire_event){.id = id++, .ino = 7, .flags = 0x100}, name,
                  (size_t)n);
    }
    batch_finish(&batch, 77, 9);
    CHECK_INT(batch.used % 8, 0);
    CHECK(memchr(batch_bytes + sizeof(head), 0xee, batch.used - sizeof(head)) == NULL);
    CHECK(batch_open(&reader, batch_bytes, batch.used, &head));
    CHECK_INT(head.count, 40);
    CHECK_INT(head.sequence, 9);
    CHECK_INT(head.session, 77);
    for (int n = 1; n <= 40; n++) {
        wrong += !batch_next(&reader, &event, &path) || event.id != (uint64_t)(99 + n) ||
                 event.flags != 0x100 || event.ino != 7 || strlen(path) != (size_t)n;
    }
    CHECK_INT(wrong, 0);
    CHECK(!batch_next(&reader, &event, &path));
    for (size_t cut = 0; cut < batch.used; cut++) {
        wrong += batch_open(&reader, batch_bytes, cut, &head);
    }
    CHECK_INT(wrong, 0);

    while (batch_fits(&batch, 7)) {
        batch_add(&batch, &(struct wire_event){.id = id++}, "/a/file", 7);
    }
    CHECK(batch.used <= WIRE_BATCH_MAX && batch.used > WIRE_BATCH_MAX - 32);
    batch_finish(&batch, 77, 10);
    CHECK(batch_open(&reader, batch_bytes, batch.used, &head));
    batch_begin(&batch);
    CHECK(batch_fits(&batch, WIRE_PATH_BYTES - 1));
}

static void fuzz_messages(unsigned ms)
{
    const double until = now_ms() + ms;
    struct batch batch = {.bytes = batch_bytes};
    unsigned long runs = 0, good = 0, wrong = 0;

    while (now_ms() < until) {
        for (int i = 0; i < 1000; i++, runs++) {
            static const char paths[] = "/a\0/b/c\0/";
            static unsigned char message[512];
            const bool request = random_below(2) == 0;
            size_t length;
            unsigned char *copy;

            if (request) {
                length = make_request(message, paths, sizeof(paths), 3);
            }
            else {
                batch_begin(&batch);
                batch_add(&batch, &(struct wire_event){.id = 1}, "/a", 2);
                batch_add(&batch, &(struct wire_event){.id = 2}, "/b/cdefgh", 9);
                batch_finish(&batch, 77, 3);
                length = batch.used;
                memcpy(message, batch_bytes, length);
            }
            for (uint32_t n = random_below(3); n > 0; n--) {
                message[random_below((uint32_t)length)] = (unsigned char)random_below(256);
            }
            length = random_below(4) == 0 ? random_below((uint32_t)length) : length;
            copy = malloc(length + 1);
            memcpy(copy + 1, message, length);
            if (request) {
                struct wire_request head;
                const char *path;

                if (wire_read_request(copy + 1, length, &head, &path)) {
                    good++;
                    for (uint32_t n = 0; n < head.path_count; n++) {
                        wrong += path[0] != '/';
                        path += strlen(path) + 1;
                    }
                    wrong += path != (char *)copy + 1 + length;
                }
            }
            else {
                struct batch_reader reader;
                struct wire_batch head;
                struct wire_event event;
                const char *path;

                if (batch_open(&reader, copy + 1, length, &head)) {
                    uint32_t events = 0;

                    good++;
                    for (; batch_next(&reader, &event, &path); events++) {
                        wrong += path[0] != '/' || strlen(path) + 1 != event.path_bytes;
                    }
                    wrong += events != head.count;
                }
            }
            free(copy);
        }
    }
    CHECK_INT(wrong, 0);
    CHECK(good > 0 && good < runs);
    printf("fseventsd: fuzzer: %lu messages, %lu accepted\n", runs, good);
}

/* ---- streams ---- */

#define CLIENTS 8

/* A client: what it was told, and how it behaves. */
struct peer {
    struct stream *stream;
    bool full;     /* its port takes nothing */
    uint64_t last; /* batch that it has not answered */
    unsigned batches, events, flushes;
    uint32_t flags; /* all of them */
    uint32_t last_flags;
    uint64_t last_id, last_ino;
    unsigned roots; /* so many were told */
    bool wants_roots;
    bool root_stale; /* the model: a watched path changed and the client was not told */
    bool stale[16];  /* the model: directory n changed and the client was not told */
    char path[WIRE_PATH_BYTES];
    bool disorder;
    bool secret; /* was told a path with "secret" in it */
};

static struct {
    struct streams all;
    struct ids ids;
    char hidden[64], unlisted[64], gone[64];
    uint64_t now, latest;
} D;

static bool under(const char *prefix, const char *path)
{
    const size_t n = strlen(prefix);

    return n > 0 && strncmp(prefix, path, n) == 0 && (path[n] == 0 || path[n] == '/');
}

static enum sight host_look(void *context, const struct client *client, const char *directory,
                            bool list)
{
    (void)context;
    if (under(D.gone, directory)) {
        return SIGHT_GONE;
    }
    if (client->uid != 0 &&
        (under(D.hidden, directory) || (list && under(D.unlisted, directory)))) {
        return SIGHT_NO;
    }
    return SIGHT_YES;
}

static bool host_send(void *context, void *port, const void *bytes, size_t length)
{
    struct peer *const peer = port;
    struct batch_reader reader;
    struct wire_batch head;
    struct wire_event event;
    const char *path;

    (void)context;
    if (peer->full) {
        return false;
    }
    CHECK(batch_open(&reader, bytes, length, &head));
    CHECK_INT(peer->last, 0);
    peer->last = head.sequence;
    peer->batches++;
    while (batch_next(&reader, &event, &path)) {
        peer->events++;
        peer->flags |= event.flags;
        peer->last_flags = event.flags;
        peer->secret |= strstr(path, "secret") != NULL;
        peer->last_ino = event.ino;
        if (event.id == 0) { /* a root has no number */
            peer->disorder |= event.flags != EVENT_ROOT_CHANGED;
            peer->roots++;
            peer->root_stale = false;
            snprintf(peer->path, sizeof(peer->path), "%s", path);
            continue;
        }
        peer->disorder |= event.id < peer->last_id;
        peer->last_id = event.id;
        snprintf(peer->path, sizeof(peer->path), "%s", path);
        if ((event.flags & EVENT_MUST_SCAN) != 0) {
            memset(peer->stale, 0, sizeof(peer->stale));
        }
        else if (strncmp(path, "/w/d", 4) == 0) {
            peer->stale[strtoul(path + 4, NULL, 10) % 16] = false;
        }
    }
    return true;
}

static void host_flushed(void *context, void *port, uint64_t sequence)
{
    (void)context;
    (void)sequence;
    ((struct peer *)port)->flushes++;
}

static uint64_t host_latest(void *context)
{
    (void)context;
    return D.latest;
}

static const struct stream_ops host_ops = {
    .latest = host_latest, .look = host_look, .send = host_send, .flushed = host_flushed};

static const struct client user = {.pid = 50, .uid = 501, .gid = 20};

static void streams_begin(void)
{
    memset(&D, 0, sizeof(D));
    ids_start(&D.ids, 0, 1000);
    ids_reserved(&D.ids, ids_wanted(&D.ids));
    CHECK_INT(streams_init(&D.all, &memory, &host_ops, &D.ids), 0);
    D.now = 1000;
}

static void streams_end(void)
{
    while (D.all.all != NULL) {
        stream_remove(&D.all, D.all.all);
    }
    CHECK_INT(D.all.count, 0);
    CHECK(D.all.active == NULL && D.all.routes.root == NULL);
    CHECK(D.all.users == NULL);
    free(D.all.changes);
    free(D.all.out);
}

static int watch(struct peer *peer, const char *paths, size_t bytes, uint32_t n, uint32_t flags,
                 uint64_t latency, uint64_t since)
{
    const struct wire_request head = {.version = WIRE_VERSION,
                                      .create_flags = flags,
                                      .since = since,
                                      .latency = latency,
                                      .path_count = n,
                                      .path_bytes = (uint32_t)bytes};

    memset(peer, 0, sizeof(*peer));
    return stream_add(&D.all, &user, &head, paths, peer, D.now, &peer->stream);
}

static void change(const char *path, int32_t pid, uint32_t uid)
{
    const struct device_event event = {
        .pid = pid, .files = 1, .file[0] = {path, strlen(path), true, 1, 1, 0, uid}};

    streams_event(&D.all, &event, D.now);
}

static void item(uint32_t type, const char *path, const char *to, uint32_t mode, uint64_t ino)
{
    struct device_event event = {.type = type,
                                 .pid = 1,
                                 .files = to != NULL ? 2 : 1,
                                 .file[0] = {path, strlen(path), true, ino, 1, mode, 501}};

    if (to != NULL) {
        event.file[1] = (struct device_file){.path = to, .length = strlen(to)};
    }
    streams_event(&D.all, &event, D.now);
}

static void answer(struct peer *peer)
{
    CHECK(stream_answer(peer->stream, &user, peer->last));
    peer->last = 0;
}

static void test_streams(void)
{
    struct peer a, b;
    uint64_t next;

    streams_begin();
    CHECK_INT(watch(&a, "/w", 3, 1, 0, 100, SINCE_NOW), 0);
    CHECK_INT(watch(&b, "/w/x\0/w", 8, 2, CREATE_NO_DEFER | CREATE_IGNORE_SELF, 100, SINCE_NOW), 0);
    CHECK(streams_run(&D.all, D.now) == UINT64_MAX);

    /* Latency, and joining by directory. */
    change("/other/f", 1, 501);
    change("/w/x/1", 1, 501);
    change("/w/x/2", 1, 501);
    next = streams_run(&D.all, D.now);
    CHECK_INT(next, D.now + 100);
    CHECK_INT(a.batches, 0);
    CHECK_INT(b.batches, 1); /* NoDefer after a quiet time */
    CHECK_INT(b.events, 1);
    CHECK(strcmp(b.path, "/w/x") == 0);
    CHECK_INT(b.flags, 0);
    D.now = next;
    CHECK(streams_run(&D.all, D.now) == UINT64_MAX);
    CHECK_INT(a.events, 1);
    CHECK_INT(a.last_id, D.ids.next - 1);

    /* One batch on its way at most; a wrong answer is none. */
    change("/w/y/1", 1, 501);
    D.now += 1000;
    streams_run(&D.all, D.now);
    CHECK_INT(a.batches, 1);
    CHECK(!stream_answer(a.stream, &user, a.last + 1));
    answer(&a);
    CHECK(!stream_answer(a.stream, &user, 1));
    streams_run(&D.all, D.now);
    CHECK_INT(a.batches, 2);
    CHECK(strcmp(a.path, "/w/y") == 0);
    answer(&a);
    answer(&b);
    streams_run(&D.all, D.now);
    answer(&b);

    /* Its own changes, and a change of the watched directory itself. */
    change("/w/z/1", 50, 501);
    change("/w", 1, 501);
    D.now += 1000;
    streams_run(&D.all, D.now);
    CHECK_INT(a.events, 4);
    CHECK_INT(b.events, 3);
    CHECK(strcmp(b.path, "/w") == 0);
    answer(&a);
    answer(&b);

    /* Flush: before the latency, and again when there is nothing. */
    change("/w/z/1", 1, 501);
    stream_flush(&D.all, a.stream, &user);
    streams_run(&D.all, D.now);
    CHECK_INT(a.events, 5);
    CHECK_INT(a.flushes, 1);
    stream_flush(&D.all, a.stream, &user);
    streams_run(&D.all, D.now);
    CHECK_INT(a.flushes, 1); /* waits for the answer */
    answer(&a);
    streams_run(&D.all, D.now);
    CHECK_INT(a.flushes, 2);
    change("/w/z/1", 1, 501);
    D.now += 1000;
    streams_run(&D.all, D.now);
    answer(&a);
    CHECK_INT(a.flushes, 2);

    /* Lost in the kernel: every stream hears it for each of its paths. */
    a.events = b.events = 0;
    D.now += 1000;
    streams_run(&D.all, D.now);
    answer(&b);
    b.events = 0;
    streams_dropped(&D.all);
    streams_run(&D.all, D.now);
    CHECK_INT(a.events, 1);
    CHECK_INT(b.events, 2);
    CHECK_INT(a.flags, EVENT_MUST_SCAN | EVENT_KERNEL_DROPPED);
    CHECK(!a.disorder && !b.disorder);
    streams_end();
}

static void test_rights(void)
{
    struct peer a;

    streams_begin();
    CHECK_INT(watch(&a, "/w", 3, 1, 0, 0, SINCE_NOW), 0);
    snprintf(D.hidden, sizeof(D.hidden), "/w/secret");
    change("/w/secret/f", 1, 0);
    streams_run(&D.all, D.now);
    CHECK_INT(a.batches, 0);

    /* Gone: who owned the file hears the name, and anybody else where to look. */
    snprintf(D.gone, sizeof(D.gone), "/w/p/q");
    change("/w/p/q/r/f", 1, 501);
    streams_run(&D.all, D.now);
    CHECK(strcmp(a.path, "/w/p/q/r") == 0);
    CHECK_INT(a.flags, 0);
    answer(&a);
    change("/w/p/q/r/f", 1, 0);
    streams_run(&D.all, D.now);
    CHECK(strcmp(a.path, "/w/p") == 0);
    CHECK_INT(a.flags, EVENT_MUST_SCAN);
    answer(&a);
    snprintf(D.gone, sizeof(D.gone), "/w/secret/q");
    change("/w/secret/q/f", 1, 0);
    streams_run(&D.all, D.now);
    CHECK(strcmp(a.path, "/w") == 0);
    answer(&a);
    /* Two owners in one directory are nobody in particular. */
    change("/w/secret/q/f", 1, 501);
    change("/w/secret/q/g", 1, 0);
    streams_run(&D.all, D.now);
    CHECK(strcmp(a.path, "/w") == 0);
    answer(&a);
    change("/w/secret/q/g", 1, 0);
    change("/w/secret/q/f", 1, 501);
    streams_run(&D.all, D.now);
    CHECK(strcmp(a.path, "/w") == 0);
    streams_end();
}

/* Runs, and answers if there was a batch. Returns the flags of the last event of it. */
static uint32_t told(struct peer *peer)
{
    peer->last_flags = 0;
    peer->events = 0;
    streams_run(&D.all, D.now);
    if (peer->last != 0) {
        answer(peer);
    }
    return peer->last_flags;
}

/* The values are those of the Mac (probe R481). */
static void test_items(void)
{
    enum { FILE_MODE = 0100644, FOLDER = 0040755, LINK = 0120755 };
    struct peer a, b;

    streams_begin();
    CHECK_INT(watch(&a, "/w", 3, 1, CREATE_FILE_EVENTS, 0, SINCE_NOW), 0);
    item(DEVICE_CREATE_FILE, "/w/a", NULL, FILE_MODE, 7);
    item(DEVICE_CONTENT_MODIFIED, "/w/a", NULL, FILE_MODE, 7);
    CHECK_INT(told(&a), 0x11100);
    CHECK_INT(a.events, 1);
    CHECK_INT(a.last_ino, 7);
    CHECK(strcmp(a.path, "/w/a") == 0);
    item(DEVICE_CHOWN, "/w/a", NULL, FILE_MODE, 7);
    CHECK_INT(told(&a), 0x14000);
    item(DEVICE_XATTR_MODIFIED, "/w/a", NULL, FILE_MODE, 7);
    item(DEVICE_XATTR_REMOVED, "/w/a", NULL, FILE_MODE, 7);
    CHECK_INT(told(&a), 0x18000);
    item(DEVICE_RENAME, "/w/a", "/w/b", FILE_MODE, 7);
    CHECK_INT(told(&a), 0x10800);
    CHECK_INT(a.events, 2);
    CHECK_INT(a.last_ino, 7);
    CHECK(strcmp(a.path, "/w/b") == 0);
    item(DEVICE_CREATE_DIR, "/w/sub", NULL, FOLDER, 8);
    CHECK_INT(told(&a), 0x20100);
    item(DEVICE_CREATE_FILE, "/w/sub/symbolic", NULL, LINK, 9);
    CHECK_INT(told(&a), 0x40100);
    item(DEVICE_STAT_CHANGED, "/w/sub", NULL, FOLDER, 8);
    CHECK_INT(told(&a), 0x20400);
    item(DEVICE_CREATE_FILE, "/w/sub/hard", NULL, FILE_MODE | DEVICE_HARD_LINK, 7);
    item(DEVICE_DELETE, "/w/sub/hard", NULL, FILE_MODE | DEVICE_HARD_LINK, 7);
    CHECK_INT(told(&a), 0x110300);
    item(DEVICE_CLONE, "/w/b", "/w/clone", FILE_MODE, 7);
    CHECK_INT(told(&a), 0x410000);
    CHECK_INT(a.last_ino, 0); /* the kernel does not say that of the copy */
    item(DEVICE_FINDER_INFO_CHANGED, "/w/b", NULL, FILE_MODE, 7);
    CHECK_INT(told(&a), 0x12000);
    /* A name that was a file and is a directory: two things. */
    item(DEVICE_DELETE, "/w/b", NULL, FILE_MODE, 7);
    item(DEVICE_CREATE_DIR, "/w/b", NULL, FOLDER, 10);
    CHECK_INT(told(&a), 0x20100);
    CHECK_INT(a.events, 2);

    /* A watched path itself is told by its name also to one who may not list its directory. */
    snprintf(D.unlisted, sizeof(D.unlisted), "/v");
    CHECK_INT(watch(&b, "/v/p", 5, 1, CREATE_FILE_EVENTS, 0, SINCE_NOW), 0);
    item(DEVICE_RENAME, "/v/p", "/v/q", FOLDER, 11);
    CHECK_INT(told(&b), 0x20800);
    CHECK(strcmp(b.path, "/v/p") == 0);
    stream_remove(&D.all, b.stream);
    /* Another name of such a directory is not told, but that there is something is. */
    CHECK_INT(watch(&b, "/v", 3, 1, CREATE_FILE_EVENTS, 0, SINCE_NOW), 0);
    item(DEVICE_CREATE_FILE, "/v/private-name", NULL, FILE_MODE, 12);
    CHECK_INT(told(&b), EVENT_MUST_SCAN);
    CHECK_INT(b.last_ino, 0);
    CHECK(strcmp(b.path, "/v") == 0);
    snprintf(D.hidden, sizeof(D.hidden), "/v");
    item(DEVICE_CREATE_FILE, "/v/private-name", NULL, FILE_MODE, 12);
    (void)told(&b);
    CHECK_INT(b.events, 0);
    /* Gone, and it was somebody else's. */
    snprintf(D.gone, sizeof(D.gone), "/w/sub");
    change("/w/sub/theirs", 1, 0);
    CHECK_INT(told(&a), EVENT_MUST_SCAN);
    CHECK(strcmp(a.path, "/w") == 0);
    change("/w/sub/mine", 1, 501);
    CHECK_INT(told(&a), EVENT_CREATED);
    CHECK(strcmp(a.path, "/w/sub/mine") == 0);
    streams_end();

    /* Its own are marked, unless another program did something to the same file. */
    streams_begin();
    CHECK_INT(watch(&a, "/w", 3, 1, CREATE_FILE_EVENTS | CREATE_MARK_SELF, 0, SINCE_NOW), 0);
    change("/w/f", 50, 501);
    CHECK_INT(told(&a), EVENT_CREATED | EVENT_OWN);
    change("/w/f", 50, 501);
    change("/w/f", 1, 501);
    CHECK_INT(told(&a), EVENT_CREATED);
    change("/w/f", 1, 501);
    change("/w/f", 50, 501);
    CHECK_INT(told(&a), EVENT_CREATED);
    streams_end();
}

/* A change to a directory that belongs to somebody else. */
static void folder(uint32_t type, const char *path, const char *to)
{
    struct device_event event = {.type = type,
                                 .pid = 1,
                                 .files = to != NULL ? 2 : 1,
                                 .file[0] = {path, strlen(path), true, 9, 1, 0040700, 502}};

    if (to != NULL) {
        event.file[1] = (struct device_file){.path = to, .length = strlen(to)};
    }
    streams_event(&D.all, &event, D.now);
}

/* Events wait while another directory takes the name of theirs. What can be looked up now is not
 * where they were. */
static void test_replaced(void)
{
    static const struct {
        uint32_t type;
        const char *path, *to;
    } ways[] = {
        {DEVICE_DELETE, "/w/x", NULL},         {DEVICE_RENAME, "/w/x", "/w/z"},
        {DEVICE_RENAME, "/w/new", "/w/x"},     {DEVICE_EXCHANGE, "/w/new", "/w/x"},
        {DEVICE_CREATE_DIR, "/w/x", NULL}, /* its removal may be read after it */
        {DEVICE_RENAME, "/w/x/y", "/w/x/old"}, {DEVICE_DELETE, "/w/x/y", NULL},
    };
    struct peer a, b, c;

    for (size_t i = 0; i < sizeof(ways) / sizeof(ways[0]); i++) {
        streams_begin();
        CHECK_INT(watch(&a, "/w", 3, 1, CREATE_FILE_EVENTS, 5000, SINCE_NOW), 0);
        CHECK_INT(watch(&b, "/w", 3, 1, 0, 5000, SINCE_NOW), 0);
        CHECK_INT(watch(&c, "/w/x/y", 7, 1, CREATE_FILE_EVENTS, 5000, SINCE_NOW), 0);
        change("/w/x/y/secret", 1, 502);
        change("/w/x/y/secret-dir/f", 1, 502);
        folder(ways[i].type, ways[i].path, ways[i].to);
        /* One of the same name that came later does not clear the first. */
        change("/w/x/y/secret", 1, 502);
        D.now += 10000;
        streams_run(&D.all, D.now);
        CHECK(!a.secret && !b.secret && !c.secret);
        CHECK((a.flags & EVENT_MUST_SCAN) != 0);
        CHECK((b.flags & EVENT_MUST_SCAN) != 0);
        CHECK((c.flags & EVENT_MUST_SCAN) != 0);
        streams_end();
    }
}

/* What was looked at is told only when all from before the look was read. */
static void test_confirm(void)
{
    struct peer a;

    streams_begin();
    CHECK_INT(watch(&a, "/w", 3, 1, CREATE_FILE_EVENTS, 0, SINCE_NOW), 0);
    D.latest = 10;
    D.all.read_time = 10;
    change("/w/x/f", 1, 502);
    CHECK_INT(told(&a), EVENT_CREATED); /* nothing new: at once */
    D.latest = 20;
    change("/w/x/mine", 1, 501);
    CHECK_INT(told(&a), EVENT_CREATED); /* its own file does not wait */
    change("/w/x/f", 1, 502);
    CHECK_INT(streams_run(&D.all, D.now), D.now + CONFIRM_MAX);
    CHECK_INT(a.last, 0);
    change("/w/x/f", 1, 502);
    change("/w/x/g", 1, 502);
    D.all.read_time = 20;
    CHECK_INT(told(&a), EVENT_CREATED);
    CHECK_INT(a.events, 1);
    CHECK_INT(told(&a), EVENT_CREATED); /* those that came after the look */
    CHECK_INT(a.events, 2);
    /* The directory was replaced before the look, and the daemon hears of it after. */
    D.latest = 30;
    change("/w/x/secret", 1, 502);
    streams_run(&D.all, D.now);
    folder(DEVICE_RENAME, "/w/x", "/w/y");
    D.all.read_time = 30;
    (void)told(&a);
    CHECK(!a.secret && (a.flags & EVENT_MUST_SCAN) != 0);
    (void)told(&a); /* the rename itself */
    CHECK_INT(a.events, 2);
    /* The kernel's latest event never comes: no name, but that there is something. */
    D.latest = 40;
    a.flags = 0;
    change("/w/v/secret", 1, 502);
    change("/w/v/mine", 1, 501);
    CHECK_INT(told(&a), 0);
    D.now += CONFIRM_MAX;
    CHECK_INT(told(&a), EVENT_CREATED);
    CHECK_INT(a.events, 2);
    CHECK(!a.secret && (a.flags & EVENT_MUST_SCAN) != 0);
    /* The client is another user when it is told than when it was looked at. */
    change("/w/v/secret", 1, 502);
    streams_run(&D.all, D.now);
    snprintf(D.hidden, sizeof(D.hidden), "/w/v");
    stream_flush(&D.all, a.stream, &(struct client){.pid = 50, .uid = 503, .gid = 20});
    D.all.read_time = 40;
    (void)told(&a);
    CHECK_INT(a.events, 0);
    CHECK(!a.disorder && D.all.active == NULL);
    streams_end();
}

static void test_changes(void)
{
    static struct changes changes;
    static uint64_t last[20000];
    unsigned long early = 0, exact = 0;
    char path[64] = "/a/b/c";
    size_t top = 0;

    CHECK(!changes_since(&changes, path, 6, 0, &top));
    changes_note(&changes, "/a/b", 5);
    CHECK(changes_since(&changes, path, 6, 4, &top));
    CHECK_INT(top, 2);
    CHECK(!changes_since(&changes, path, 6, 5, &top));
    CHECK(!changes_since(&changes, path, 2, 0, &top));
    CHECK(strcmp(path, "/a/b/c") == 0);
    changes_note(&changes, "/a", 6);
    CHECK(changes_since(&changes, path, 6, 4, &top));
    CHECK_INT(top, 1);
    /* More paths than it has room for: never an older answer than the truth. */
    for (uint64_t id = 7; id < 100000; id++) {
        const uint32_t n = random_below(20000), asked = random_below(20000);

        snprintf(path, sizeof(path), "/p/%u", n);
        changes_note(&changes, path, id);
        last[n] = id;
        snprintf(path, sizeof(path), "/p/%u", asked);
        early +=
            last[asked] > 10 && !changes_since(&changes, path, strlen(path), last[asked] - 1, &top);
        exact += !changes_since(&changes, path, strlen(path), last[asked], &top);
    }
    CHECK_INT(early, 0);
    CHECK(exact > 10000);
    changes.everywhere = 100000;
    CHECK(changes_since(&changes, path, strlen(path), 99999, &top));
    CHECK_INT(top, 1);
}

/* Paths inside one another are one route; what the client hears is the same. */
static void test_inside(void)
{
    static const char paths[] = "/w/x\0/w-a\0/w/x/y\0/w\0/w/x\0/w.b";
    struct peer a, b;

    streams_begin();
    CHECK_INT(watch(&a, paths, sizeof(paths), 6, 0, 0, SINCE_NOW), 0);
    CHECK_INT(D.all.users->routes, 3);
    CHECK_INT(watch(&b, paths, sizeof(paths), 6, CREATE_WATCH_ROOT, 0, SINCE_NOW), 0);
    CHECK_INT(D.all.users->routes, 6);
    change("/w/x/y/f", 1, 501);
    change("/w-a/f", 1, 501);
    change("/w.b/f", 1, 501);
    change("/w.c/f", 1, 501);
    streams_run(&D.all, D.now);
    CHECK_INT(a.events, 3);
    CHECK_INT(b.events, 3);
    answer(&a);
    answer(&b);
    folder(DEVICE_RENAME, "/w/x", "/else");
    (void)told(&b);
    CHECK_INT(b.roots, 3);
    if (a.last != 0) {
        answer(&a);
    }
    streams_dropped(&D.all);
    (void)told(&a);
    CHECK_INT(a.events, 6);
    CHECK_INT(watch(&a, "/w\0/w/../x", 11, 2, 0, 0, SINCE_NOW), EINVAL);
    streams_end();
}

static unsigned visits;

static void visit(void *context, struct route *route)
{
    (void)context;
    (void)route;
    visits++;
}

#define WORST_EVENT_US 250 /* allowed for one event, on the build without sanitizers */

/* The most that one user can ask for. */
static void test_worst(void)
{
    enum { EVENTS = 2000 };
    static struct peer many[STREAMS_USER_MAX];
    static char paths[WIRE_PATHS_MAX * 2];
    char path[64];
    unsigned refused = 0, dropped = 0;
    double begin_ms, us;
    size_t size;

    for (int i = 0; i < WIRE_PATHS_MAX; i++) {
        memcpy(paths + (size_t)2 * i, "/", 2);
    }
    /* As many paths as there can be: the limit of memory comes before that of streams. */
    streams_begin();
    for (int i = 0; i < STREAMS_USER_MAX; i++) {
        const int error = watch(&many[i], paths, sizeof(paths), WIRE_PATHS_MAX, 0, 1000, SINCE_NOW);

        CHECK(error == 0 || error == EAGAIN);
        refused += error != 0;
    }
    CHECK(refused > 0 && D.all.users->memory <= MEMORY_USER_MAX);
    /* As many streams as there can be, each over and over at the same place. */
    while (D.all.all != NULL) {
        stream_remove(&D.all, D.all.all);
    }
    for (int i = 0; i < STREAMS_USER_MAX; i++) {
        CHECK_INT(watch(&many[i], paths, 128, 64, CREATE_FILE_EVENTS, 1000, SINCE_NOW), 0);
    }
    CHECK_INT(watch(&many[0], "/", 2, 1, 0, 0, SINCE_NOW), EAGAIN);
    visits = 0;
    route_find(&D.all.routes, "/a/b", 4, visit, NULL);
    CHECK_INT(visits, STREAMS_USER_MAX);
    begin_ms = now_ms();
    for (int i = 0; i < EVENTS; i++) {
        snprintf(path, sizeof(path), "/Users/somebody/Library/Caches/example/%04d", i);
        change(path, 1, 501);
    }
    us = (now_ms() - begin_ms) * 1e3 / EVENTS;
    printf("fseventsd: %d streams of one user at /: %.0f us for an event\n", STREAMS_USER_MAX, us);
#ifdef __OPTIMIZE__
#if !__has_feature(address_sanitizer)
    CHECK(us < WORST_EVENT_US);
#endif
#endif
    /* Their memory has its limit, and who was over it hears that something is missing. */
    CHECK(D.all.users->memory <= MEMORY_USER_MAX);
    D.now += 10000;
    streams_run(&D.all, D.now);
    for (int i = 0; i < STREAMS_USER_MAX; i++) {
        dropped += (many[i].flags & EVENT_USER_DROPPED) != 0;
        CHECK(many[i].events > 0);
    }
    CHECK_INT(dropped, STREAMS_USER_MAX);
    size = D.all.users->memory;
    CHECK_INT(watch(&many[1], "/w", 3, 1, 0, 0, SINCE_NOW), EAGAIN);
    CHECK_INT(D.all.users->memory, size);
    streams_end();
    /* The paths of one user. */
    streams_begin();
    {
        static char many_paths[WIRE_PATHS_MAX * 7];

        for (int i = 0; i < WIRE_PATHS_MAX; i++) {
            snprintf(many_paths + (size_t)7 * i, 7, "/%05d", i);
        }
        for (int i = 0; i < ROUTES_USER_MAX / WIRE_PATHS_MAX; i++) {
            CHECK_INT(
                watch(&many[i], many_paths, sizeof(many_paths), WIRE_PATHS_MAX, 0, 0, SINCE_NOW),
                0);
        }
        CHECK_INT(watch(&many[100], "/w", 3, 1, 0, 0, SINCE_NOW), EAGAIN);
        stream_remove(&D.all, many[0].stream);
        CHECK_INT(watch(&many[100], "/w", 3, 1, 0, 0, SINCE_NOW), 0);
    }
    streams_end();
}

static void test_roots(void)
{
    static struct peer many[5]; /* as many paths as a user may have, and one stream more */
    static char paths[WIRE_REQUEST_MAX];
    size_t bytes = 0;
    struct peer a, b;

    streams_begin();
    CHECK_INT(watch(&a, "/w/x/y\0/w/z", 12, 2, CREATE_WATCH_ROOT, 1000, SINCE_NOW), 0);
    CHECK_INT(watch(&b, "/w/x/y\0/w/z", 12, 2, 0, 0, SINCE_NOW), 0);
    /* At once, whatever the latency; also when it happened above the path. */
    item(DEVICE_RENAME, "/w/x", "/w/other", 0040755, 5);
    CHECK_INT(told(&a), EVENT_ROOT_CHANGED);
    CHECK_INT(a.events, 1);
    CHECK(strcmp(a.path, "/w/x/y") == 0);
    CHECK_INT(b.batches, 0);
    item(DEVICE_RENAME, "/w/other", "/w/x", 0040755, 5);
    CHECK_INT(told(&a), EVENT_ROOT_CHANGED);
    /* A change in it, or of its attributes, is none of it. */
    item(DEVICE_CREATE_FILE, "/w/z/f", NULL, 0100644, 6);
    item(DEVICE_STAT_CHANGED, "/w/z", NULL, 0040755, 6);
    D.now += 2000;
    CHECK_INT(told(&a), 0);
    CHECK_INT(a.roots, 2);
    /* A port that takes nothing: what was not told is told later, by name. */
    a.full = true;
    item(DEVICE_DELETE, "/w/z", NULL, 0040755, 6);
    (void)told(&a);
    CHECK_INT(a.roots, 2);
    a.full = false;
    D.now += RETRY_TIME;
    (void)told(&a);
    CHECK_INT(a.roots, 3);
    CHECK((a.flags & EVENT_USER_DROPPED) != 0);
    /* Not for one who may not look there. */
    snprintf(D.hidden, sizeof(D.hidden), "/w");
    item(DEVICE_CREATE_DIR, "/w/z", NULL, 0040755, 6);
    D.now += 2000;
    (void)told(&a);
    CHECK_INT(a.roots, 3);
    CHECK(!a.disorder);
    streams_end();

    /* More than one batch of them, and the limit of one user. */
    streams_begin();
    for (int i = 0; i < 1000; i++) {
        bytes += (size_t)snprintf(paths + bytes, sizeof(paths) - bytes, "/r/%0100d", i) + 1;
    }
    CHECK(bytes < sizeof(paths));
    for (int i = 0; i < 4; i++) {
        CHECK_INT(watch(&many[i], paths, bytes, 1000, CREATE_WATCH_ROOT, 0, SINCE_NOW), 0);
    }
    CHECK_INT(watch(&many[4], paths, bytes, 1000, CREATE_WATCH_ROOT, 0, SINCE_NOW), EAGAIN);
    CHECK_INT(watch(&many[4], paths, bytes, 1000, 0, 0, SINCE_NOW), 0);
    item(DEVICE_RENAME, "/r", "/s", 0040755, 5);
    for (int turn = 0; turn < 10; turn++) {
        streams_run(&D.all, D.now);
        for (int i = 0; i < 4; i++) {
            if (many[i].last != 0) {
                answer(&many[i]);
            }
        }
    }
    for (int i = 0; i < 4; i++) {
        CHECK_INT(many[i].roots, 1000);
        CHECK(many[i].batches > 1);
    }
    CHECK_INT(many[4].roots, 0);
    streams_end();
}

static void test_overflow(void)
{
    static struct peer many[STREAMS_USER_MAX + 1];
    static char paths[WIRE_REQUEST_MAX];
    struct peer a, b;
    char path[1100];
    size_t bytes = 0;

    streams_begin();
    CHECK_INT(watch(&a, "/w", 3, 1, 0, 0, SINCE_NOW), 0);
    CHECK_INT(watch(&b, "/w", 3, 1, 0, 0, SINCE_NOW), 0);
    change("/w/first/f", 1, 501);
    streams_run(&D.all, D.now);
    answer(&b);
    for (int i = 0; i < 5000; i++) {
        snprintf(path, sizeof(path), "/w/%d/f", i);
        change(path, 1, 501);
        streams_run(&D.all, D.now);
        answer(&b);
    }
    CHECK_INT(b.events, 5001);
    CHECK_INT(b.flags, 0);
    CHECK_INT(a.batches, 1);
    answer(&a);
    streams_run(&D.all, D.now);
    CHECK_INT(a.events, 2);
    CHECK_INT(a.flags, EVENT_MUST_SCAN | EVENT_USER_DROPPED);
    CHECK_INT(a.last_id, D.ids.next - 1);
    answer(&a);

    /* More than one batch: every directory arrives once, in order. */
    a.events = 0;
    memset(path, 'n', sizeof(path));
    for (int i = 0; i < 1000; i++) {
        path[snprintf(path, sizeof(path), "/w/%04d", i)] = 'n';
        memcpy(path + 45, "/f", 3);
        change(path, 1, 501);
    }
    for (int i = 0; i < 2; i++) {
        streams_run(&D.all, D.now);
        answer(&a);
        answer(&b);
    }
    CHECK_INT(a.events, 1000);
    CHECK_INT(a.flags, EVENT_MUST_SCAN | EVENT_USER_DROPPED);
    CHECK(!a.disorder);

    /* Events that the kernel lost below one directory are that directory's. */
    b.events = 0;
    streams_event(&D.all,
                  &(struct device_event){.flags = DEVICE_DROPPED_BELOW,
                                         .files = 1,
                                         .file[0] = {.path = "/w/deep/dir", .length = 11}},
                  D.now);
    change("/w/deep/f", 1, 501);
    streams_run(&D.all, D.now);
    CHECK_INT(b.events, 1);
    CHECK_INT(b.flags, EVENT_MUST_SCAN);
    CHECK(strcmp(b.path, "/w/deep") == 0);
    answer(&b);
    answer(&a);

    /* A port that takes nothing is tried later, and a flush is not forgotten. */
    a.full = true;
    a.flags = 0;
    change("/w/x/f", 1, 501);
    stream_flush(&D.all, a.stream, &user);
    CHECK_INT(streams_run(&D.all, D.now), D.now + RETRY_TIME);
    CHECK_INT(a.flushes, 0);
    a.full = false;
    D.now += RETRY_TIME;
    streams_run(&D.all, D.now);
    CHECK_INT(a.flags, EVENT_MUST_SCAN | EVENT_USER_DROPPED);
    CHECK_INT(a.flushes, 1);
    streams_end();

    /* A scan of more paths than a batch holds, and the end of the history once. */
    streams_begin();
    for (int i = 0; i < 1000; i++) {
        bytes += (size_t)snprintf(paths + bytes, sizeof(paths) - bytes, "/%0100d", i) + 1;
    }
    CHECK_INT(watch(&a, paths, bytes, 1000, 0, 0, 5), 0);
    for (int i = 0; i < 2; i++) {
        CHECK((a.flags & EVENT_HISTORY_DONE) == 0);
        streams_run(&D.all, D.now);
        answer(&a);
    }
    CHECK_INT(a.events, 1001);
    CHECK_INT(a.flags, EVENT_MUST_SCAN | EVENT_HISTORY_DONE);
    /* Events are lost again in the middle of a scan: it begins anew. */
    streams_dropped(&D.all);
    streams_run(&D.all, D.now);
    answer(&a);
    streams_dropped(&D.all);
    a.events = 0;
    for (int i = 0; i < 2; i++) {
        streams_run(&D.all, D.now);
        answer(&a);
    }
    CHECK_INT(a.events, 1000);
    CHECK_INT(watch(&b, "/w", 3, 1, 0, 0, D.ids.next - 1), 0);
    streams_run(&D.all, D.now);
    CHECK_INT(b.events, 1);
    CHECK_INT(b.flags, EVENT_HISTORY_DONE);
    streams_end();

    /* Limits. */
    streams_begin();
    for (int i = 0; i < STREAMS_USER_MAX; i++) {
        CHECK_INT(watch(&many[i], "/w", 3, 1, 0, 0, SINCE_NOW), 0);
    }
    CHECK_INT(watch(&many[STREAMS_USER_MAX], "/w", 3, 1, 0, 0, SINCE_NOW), EAGAIN);
    stream_remove(&D.all, many[7].stream);
    CHECK_INT(watch(&many[7], "/w", 3, 1, 0, 0, SINCE_NOW), 0);
    stream_remove(&D.all, many[7].stream);
    CHECK_INT(watch(&a, "/w\0/w/../x", 11, 2, 0, 0, SINCE_NOW), EINVAL);
    CHECK_INT(watch(&a, "/w", 3, 1, CREATE_FULL_HISTORY, 0, SINCE_NOW), ENOTSUP);
    streams_end();
}

/*
 * Clients that answer, do not answer, flush, come and go. Whatever happens, when all is quiet
 * each of them was told of every directory that changed, by its name or by a scan, and of every
 * change of the watched path itself if it asked for that.
 */
static void fuzz_streams(unsigned ms)
{
    const double until = now_ms() + ms;
    static struct peer peers[CLIENTS];
    unsigned long steps = 0, untold = 0, disorder = 0, scans = 0;

    while (now_ms() < until) {
        streams_begin();
        memset(peers, 0, sizeof(peers));
        for (int step = 0; step < 3000; step++, steps++) {
            struct peer *const peer = &peers[random_below(CLIENTS)];
            const uint32_t what = random_below(100);

            if (what < 50) {
                const uint32_t n = random_below(16);
                char path[64];

                /* Some directories have many others in them, to fill the store. */
                snprintf(path, sizeof(path), "/w/d%u%s%u/f", n, n < 8 ? "/" : "/x",
                         random_below(4000));
                until_failure = random_below(50) == 0 ? 0 : -1;
                change(path, 1, 501 + random_below(2));
                until_failure = -1;
                D.latest += random_below(3) == 0;
                for (int i = 0; i < CLIENTS; i++) {
                    peers[i].stale[n] |= peers[i].stream != NULL;
                }
            }
            else if (what < 52) {
                until_failure = random_below(10) == 0 ? 0 : -1;
                item(DEVICE_DELETE, "/w/d3", NULL, 0040755, 3);
                until_failure = -1;
                for (int i = 0; i < CLIENTS; i++) {
                    peers[i].root_stale |= peers[i].stream != NULL && peers[i].wants_roots;
                }
            }
            else if (peer->stream == NULL) {
                const uint32_t flags = random_below(2) * CREATE_NO_DEFER |
                                       random_below(2) * CREATE_FILE_EVENTS |
                                       random_below(2) * CREATE_WATCH_ROOT;

                CHECK_INT(watch(peer, "/w\0/w/d3", 9, 2, flags, random_below(3) * 500,
                                random_below(3) == 0 ? 7 : SINCE_NOW),
                          0);
                peer->wants_roots = (flags & CREATE_WATCH_ROOT) != 0;
            }
            else if (what < 70 && peer->last != 0) {
                answer(peer);
            }
            else if (what < 73) {
                stream_flush(&D.all, peer->stream, &user);
            }
            else if (what < 75) {
                peer->full = !peer->full;
            }
            else if (what < 76) {
                stream_remove(&D.all, peer->stream);
                scans += (peer->flags & EVENT_USER_DROPPED) != 0;
                memset(peer, 0, sizeof(*peer));
            }
            else if (what == 77 && random_below(20) == 0) {
                streams_dropped(&D.all);
            }
            else if (what < 80) {
                char path[32];

                snprintf(path, sizeof(path), "/w/d%u", random_below(16));
                folder(DEVICE_DELETE, path, NULL);
                for (int i = 0; i < CLIENTS; i++) {
                    peers[i].root_stale |= peers[i].stream != NULL && peers[i].wants_roots &&
                                           strcmp(path, "/w/d3") == 0;
                }
            }
            else {
                D.now += random_below(400);
                D.all.read_time = random_below(2) == 0 ? D.latest : D.all.read_time;
                streams_run(&D.all, D.now);
            }
        }
        for (int i = 0; i < CLIENTS; i++) {
            peers[i].full = false;
        }
        for (int turn = 0; turn < 20; turn++) {
            D.now += RETRY_TIME;
            D.all.read_time = D.latest;
            for (int i = 0; i < CLIENTS; i++) {
                if (peers[i].last != 0) {
                    answer(&peers[i]);
                }
            }
            streams_run(&D.all, D.now);
        }
        CHECK(D.all.active == NULL);
        for (int i = 0; i < CLIENTS; i++) {
            disorder += peers[i].disorder;
            untold += peers[i].root_stale;
            for (int n = 0; n < 16; n++) {
                untold += peers[i].stale[n];
            }
        }
        streams_end();
    }
    CHECK_INT(untold, 0);
    CHECK_INT(disorder, 0);
    CHECK(scans > 0);
    printf("fseventsd: streams: %lu random steps\n", steps);
}

int main(int argc, char **argv)
{
    if (argc != 3) {
        fprintf(stderr, "usage: check <fuzz ms> <seed>\n");
        return 2;
    }
    state = strtoull(argv[2], NULL, 10) * 0x9e3779b97f4a7c15ull | 1;
    test_records();
    test_bad_records();
    test_ids();
    test_routes();
    model_routes();
    measure_routes();
    test_saved();
    test_requests();
    test_batches();
    test_streams();
    test_rights();
    test_items();
    test_roots();
    test_replaced();
    test_confirm();
    test_changes();
    test_inside();
    test_worst();
    test_overflow();
    fuzz_records((unsigned)strtoul(argv[1], NULL, 10));
    fuzz_messages((unsigned)strtoul(argv[1], NULL, 10));
    fuzz_streams((unsigned)strtoul(argv[1], NULL, 10));
    printf("fseventsd: %d checks, %d failures\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
