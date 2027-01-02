/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * watch_paths.c while the files change between any two of its steps. When they stop, what it
 * said last has to be what files.c finds with its own lookup.
 */

#include "check.h"
#include "files.h"

#include <string.h>

#define IDS 36u

static enum watch_kind kind_of(uint32_t id)
{
    return (enum watch_kind)(1 + id % 4);
}

static void path_of(uint32_t id, char *path)
{
    static const char *const paths[] = {
        "/a", "/a/b", "/a/b/c", "/b/a/", "/c/../a/b", "/a/a/a", "/b", "/c/./b", "/a//c/c",
    };

    strcpy(path, paths[id / 4 % 9]);
}

/* What was said last is so. */
static bool compare(const struct files *f, uint32_t id, const char *path)
{
    const struct heard *heard = &f->heard[id];

    return heard->count != 0 && files_right(f, kind_of(id), path, heard);
}

static void ask_all(struct files *f)
{
    char path[32];

    for (uint32_t id = 0; id < IDS; id++) {
        path_of(id, path);
        CHECK_INT(files_ask(f, 1 + id, kind_of(1 + id), path), 0);
    }
}

/* Ids begin with 1, and the kind is that of the id. */
static void path_of_id(uint32_t id, char *path)
{
    path_of(id - 1, path);
}

/*
 * single: one change at a time, which must not be said twice.
 */
static void model(uint32_t seed, int64_t tick_ns, size_t limit, bool single, int rounds)
{
    struct files *f = files_new(tick_ns, limit);
    struct files_truth truths[IDS + 1];
    struct heard before[IDS + 1];
    int wrong = failures;
    char path[32];

    f->seed = seed * 2654435761u + 1;
    for (int i = 0; i < 60; i++) {
        files_change_something(f);
    }
    ask_all(f);
    CHECK_INT(files_run(f, 20000), 0);
    for (int round = 0; round < rounds && failures == wrong; round++) {
        for (uint32_t id = 1; id <= IDS; id++) {
            path_of_id(id, path);
            truths[id] = files_truth(f, path);
        }
        memcpy(before, f->heard, sizeof(before));
        if (single) {
            size_t changes = f->changes;

            /* Somewhere in the middle of the looks at what a first one made due. */
            while (f->changes == changes) {
                f->change_one_in = 1 + next_random(&f->seed) % 200;
                CHECK_INT(files_run(f, 1), 0);
                f->change_one_in = 0;
                files_pass(f, 20);
            }
        }
        else {
            f->change_one_in = 1 + next_random(&f->seed) % 60;
            CHECK_INT(files_run(f, next_random(&f->seed) % 1500), 0);
            f->change_one_in = 0;
        }
        CHECK_INT(files_run(f, 20000), 0);
        for (uint32_t id = 1; id <= IDS; id++) {
            struct files_truth now;
            bool same_truth;
            bool same_stamp;

            path_of_id(id, path);
            now = files_truth(f, path);
            same_truth = memcmp(&now, &truths[id], sizeof(now)) == 0;
            same_stamp = memcmp(f->heard[id].stamp, before[id].stamp, WATCH_STAMP_BYTES) == 0;
            CHECK(compare(f, id, path));
            if (kind_of(id) == WATCH_CHANGE || kind_of(id) == WATCH_CONTENT) {
                CHECK(same_truth == same_stamp);
            }
            if (single && f->changes == 1) {
                CHECK(f->heard[id].count - before[id].count <= 1);
            }
            if (failures != wrong) {
                printf("    seed %u tick %lld limit %zu round %d id %u %s kind %d\n", seed,
                       (long long)tick_ns, limit, round, id, path, (int)kind_of(id));
                break;
            }
        }
        /* Another program finds the same, so launchd sees no change after a restart. */
        if (round % 8 == 7 && failures == wrong) {
            memcpy(before, f->heard, sizeof(before));
            files_restart(f);
            ask_all(f);
            CHECK_INT(files_run(f, 20000), 0);
            for (uint32_t id = 1; id <= IDS; id++) {
                CHECK_INT(f->heard[id].count, 1);
                CHECK(memcmp(f->heard[id].stamp, before[id].stamp, WATCH_STAMP_BYTES) == 0);
            }
        }
        f->changes = 0;
    }
    files_free(f);
}

void run_model_tests(void)
{
    static const int64_t ticks[] = {1000, 10000000, 1000000000, 2000000000};

    for (uint32_t seed = 1; seed <= 400 && failures == 0; seed++) {
        size_t limit = seed % 5 == 0 ? WATCH_DESCRIPTORS_SPARE + seed % 9 : 128;

        model(seed, ticks[seed % 4], limit, seed % 3 == 0, 40);
    }
}
