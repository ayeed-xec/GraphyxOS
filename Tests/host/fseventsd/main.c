/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * check <fuzz ms> <seed>: the parts of fseventsd that need no kernel. The records are written here
 * by the layout of bsd/sys/fsevents.h, and a naive comparison of paths judges the table of routes.
 */

#include "../launchd/check.h"
#include "alloc.h"
#include "device.h"
#include "ids.h"
#include "routes.h"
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
            wrong += route_add(&table, &routes[n], paths[n]) != 0;
        }
        if (i % 20 == 0) {
            int want = 0;

            random_path(path, 7);
            for (int s = 0; s < STREAMS; s++) {
                want += routes[s].node != NULL && is_below(path, paths[s]);
            }
            wrong += found_at(&table, path) != want;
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
    unsigned char message[64];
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
    batch_finish(&batch, 1);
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
    batch_finish(&batch, 9);
    CHECK_INT(batch.used % 8, 0);
    CHECK(memchr(batch_bytes + sizeof(head), 0xee, batch.used - sizeof(head)) == NULL);
    CHECK(batch_open(&reader, batch_bytes, batch.used, &head));
    CHECK_INT(head.count, 40);
    CHECK_INT(head.sequence, 9);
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

    /* A client that does not answer: the batch stays as it is in size, and says that it lost. */
    while (!batch.lost) {
        batch_add(&batch, &(struct wire_event){.id = id++}, "/a/file", 7);
        CHECK(batch.used <= WIRE_BATCH_MAX);
    }
    CHECK_INT(batch.count, 0);
    batch_add(&batch, &(struct wire_event){.id = id}, "/b", 2);
    CHECK_INT(batch.count, 0);
    CHECK_INT(batch.last_id, id);
    batch_begin(&batch);
    batch_add(&batch, &(struct wire_event){.id = id + 1}, "/b", 2);
    CHECK_INT(batch.count, 1);
    CHECK(!batch.lost);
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
                batch_finish(&batch, 3);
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
    test_requests();
    test_batches();
    fuzz_records((unsigned)strtoul(argv[1], NULL, 10));
    fuzz_messages((unsigned)strtoul(argv[1], NULL, 10));
    printf("fseventsd: %d checks, %d failures\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
