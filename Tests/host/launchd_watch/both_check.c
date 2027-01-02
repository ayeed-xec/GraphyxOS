/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * watch.c and watch_paths.c with each other: files change, paths come and go, and the program
 * dies, at any time. Then every owner knows what its path is, and was told of a change when
 * there was one and only then.
 */

#include "check.h"
#include "files.h"
#include "side.h"

#include <string.h>

#define OWNERS 16u

static struct files *files;
static struct fake_helper *connected;
static size_t taken; /* of what launchd sent to it */

static void to_launchd(struct files *f, const unsigned char *bytes, size_t length)
{
    (void)f;
    if (connected->open) {
        fake_helper_says(&side_platform, connected, bytes, length, 0);
    }
}

/* The two run for that long. */
static void run(uint64_t ms)
{
    for (uint64_t passed = 0; passed <= ms; passed += 20) {
        struct fake_helper *h;

        side_turn();
        h = side_program();
        if (h != connected) {
            /* The end of the old one, and a new one. */
            files_restart(files);
            connected = h;
            taken = 0;
        }
        if (h != NULL && taken < h->nsent) {
            CHECK_INT(watch_paths_take(files->paths, h->sent + taken, h->nsent - taken), 0);
            taken = h->nsent;
        }
        CHECK_INT(files_run(files, 20), 0);
        side_platform.now_ms += 20;
    }
}

static void both(uint32_t seed)
{
    static const char *const paths[] = {"/a", "/a/b", "/b/c", "/a/b/c", "/c/a", "/b"};
    struct owner owners[OWNERS];
    int wrong = failures;

    memset(owners, 0, sizeof(owners));
    side_open();
    connected = NULL;
    taken = 0;
    files = files_new(seed % 2 != 0 ? 1000 : 1000000000, 128);
    files->seed = seed * 2654435761u + 1;
    files->said = to_launchd;
    for (int i = 0; i < 40; i++) {
        files_change_something(files);
    }
    for (int round = 0; round < 14 && failures == wrong; round++) {
        struct files_truth truths[OWNERS];
        size_t changes[OWNERS];
        size_t fresh[OWNERS];
        bool asked[OWNERS] = {false};
        uint32_t kill = next_random(&files->seed) % 3;

        for (uint32_t i = 0; i < OWNERS; i++) {
            if (owners[i].watch.id != 0 && next_random(&files->seed) % 6 == 0) {
                side_remove(&owners[i]);
            }
            if (owners[i].watch.id == 0 && next_random(&files->seed) % 4 != 0) {
                CHECK_INT(side_add(&owners[i], 501, (enum watch_kind)(1 + i % 4),
                                   paths[next_random(&files->seed) % 6]),
                          0);
            }
        }
        run(9000);
        for (uint32_t i = 0; i < OWNERS; i++) {
            truths[i] = files_truth(files, owners[i].path);
            changes[i] = owners[i].changes;
            fresh[i] = owners[i].fresh;
        }
        files->change_one_in = round % 4 == 3 ? 0 : 20 + next_random(&files->seed) % 400;
        run(next_random(&files->seed) % 400);
        /* Some want to know what their path is now, at any moment and any number of times. */
        for (uint32_t n = next_random(&files->seed) % 12; n != 0; n--) {
            uint32_t i = next_random(&files->seed) % OWNERS;

            if (owners[i].watch.kind == WATCH_EXISTS || owners[i].watch.kind == WATCH_NOT_EMPTY) {
                watch_look(&side_runtime, &owners[i].watch);
                asked[i] = true;
            }
            if (n % 3 == 0) {
                run(next_random(&files->seed) % 60);
            }
        }
        if (kill != 0 && side_program() != NULL) {
            if (kill == 1) {
                fake_helper_ends(&side_platform, side_program(), 9);
            }
            else {
                fake_helper_says(&side_platform, side_program(), "damaged by something", 20, 0);
            }
        }
        run(next_random(&files->seed) % 400);
        files->change_one_in = 0;
        /* The longest wait for a new program here is 8 s, and 5 s are to look again. */
        run(side_platform.nhelpers < 5 ? 24000 : 75000);
        for (uint32_t i = 0; i < OWNERS; i++) {
            const struct owner *o = &owners[i];
            struct files_truth now = files_truth(files, o->path);
            struct heard heard = {
                .has_content = o->has_content, .length = o->length, .fill = o->fill};

            if (o->watch.id == 0) {
                continue;
            }
            memcpy(heard.stamp, o->stamp, sizeof(heard.stamp));
            CHECK_INT(o->firsts, 1);
            CHECK(files_right(files, o->watch.kind, o->path, &heard));
            if (o->watch.kind == WATCH_EXISTS || o->watch.kind == WATCH_NOT_EMPTY) {
                CHECK(o->holds == (o->stamp[0] != 0));
                /* Each got its answer, whatever became of the program. */
                CHECK(!asked[i] || o->fresh > fresh[i]);
                CHECK_INT(o->watch.look, 0);
            }
            else {
                CHECK_INT(o->fresh, 0);
                if (memcmp(&now, &truths[i], sizeof(now)) != 0) {
                    CHECK(o->changes > changes[i]);
                }
            }
            if (round % 4 == 3) {
                CHECK_INT(o->changes, changes[i]);
            }
            if (failures != wrong) {
                printf("    seed %u round %d owner %u %s\n", seed, round, i, o->path);
                break;
            }
        }
    }
    side_close();
    files_free(files);
}

void run_both_tests(void)
{
    for (uint32_t seed = 1; seed <= 40 && failures == 0; seed++) {
        both(seed);
    }
}
