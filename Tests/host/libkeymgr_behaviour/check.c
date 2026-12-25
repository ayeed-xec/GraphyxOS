// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "../../../Libraries/libkeymgr/keymgr.c"

#ifdef __APPLE__
#define EXTRA_IMAGE "/usr/lib/libbz2.1.0.dylib"
#else
#define EXTRA_IMAGE "libm.so.6"
#endif

enum { WANTED = 128 };

static char text[65536];
static char failures[8192];
static size_t failures_used;
static char *wanted[WANTED];
static char matched[WANTED];
static int wanted_count;
static int passed;
static int failed;

static void must(int ok, const char *what)
{
    if (!ok) {
        printf("setup-failed %s\n", what);
        exit(1);
    }
}

__attribute__((format(printf, 1, 2))) static void fail(const char *fmt, ...)
{
    va_list ap;

    failed++;
    if (failures_used >= sizeof(failures))
        return;
    va_start(ap, fmt);
    failures_used +=
        (size_t)vsnprintf(failures + failures_used, sizeof(failures) - failures_used, fmt, ap);
    va_end(ap);
}

void *keymgr_globals(size_t size, void (*init)(void *))
{
    static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
    static void *block;
    void *found;

    pthread_mutex_lock(&lock);
    if (block == NULL) {
        block = calloc(1, size);
        must(block != NULL, "calloc");
        init(block);
    }
    found = block;
    pthread_mutex_unlock(&lock);
    return found;
}

static void checks_emit(const char *line)
{
    size_t name = strcspn(line, " ");

    for (int i = 0; i < wanted_count; i++) {
        const char *want = strchr(wanted[i], ' ') + 1;
        int claims = (int)(want - wanted[i]) - 1;

        if (strncmp(want, line, name) != 0 || want[name] != ' ')
            continue;
        matched[i] = 1;
        if (strcmp(want, line) == 0) {
            passed++;
            printf("ok %.*s (claims %.*s)\n", (int)name, line, claims, wanted[i]);
        }
        else
            fail("FAIL %.*s (claims %.*s)\n  wanted: %s\n  got:    %s\n", (int)name, line, claims,
                 wanted[i], want, line);
        return;
    }
    fail("FAIL no expected line for: %s\n", line);
}

#include "../../probes/keymgr/api/checks.h"

static long set_and_unlock(int key, void *value)
{
    _keymgr_set_and_unlock_processwide_ptr(key, value);
    return 0;
}

static long unlock(int key)
{
    _keymgr_unlock_processwide_ptr(key);
    return 0;
}

static long set_per_thread(int key, void *value)
{
    _keymgr_set_per_thread_data(key, value);
    return 0;
}

int main(int argc, char **argv)
{
    void *found[N_NAMES] = {
        [N_GET] = (void *)_keymgr_get_and_lock_processwide_ptr,
        [N_SET] = (void *)set_and_unlock,
        [N_UNLOCK] = (void *)unlock,
        [N_TGET] = (void *)_keymgr_get_per_thread_data,
        [N_TSET] = (void *)set_per_thread,
    };
    FILE *file;

    must(argc == 3, "usage: check <expected lines> <label>");
    file = fopen(argv[1], "r");
    must(file != NULL, "open the expected lines");
    must(fread(text, 1, sizeof(text) - 1, file) > 0, "read the expected lines");
    fclose(file);
    for (char *line = strtok(text, "\n"); line != NULL; line = strtok(NULL, "\n")) {
        if (line[0] == '#')
            continue;
        must(wanted_count < WANTED && strchr(line, ' ') != NULL, "an expected line");
        wanted[wanted_count++] = line;
    }
    bind_names(found);
    run_checks();
    for (int i = 0; i < wanted_count; i++)
        if (!matched[i])
            fail("FAIL no line printed for: %s\n", wanted[i]);
    fputs(failures, stdout);
    printf("libkeymgr_behaviour%s: %d passed, %d failed\n", argv[2], passed, failed);
    return failed != 0;
}
