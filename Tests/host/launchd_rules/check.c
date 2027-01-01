/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "check.h"

#include <stdlib.h>
#include <string.h>

int checks;
int failures;

static bool refused(struct test_memory *m)
{
    m->requests++;
    return m->fail_at != 0 && m->requests == m->fail_at;
}

static void *test_alloc(void *ctx, size_t size)
{
    struct test_memory *m = ctx;
    void *p = refused(m) ? NULL : malloc(size);

    m->live += p != NULL;
    return p;
}

static void *test_realloc(void *ctx, void *ptr, size_t size)
{
    struct test_memory *m = ctx;
    void *p = refused(m) ? NULL : realloc(ptr, size);

    m->live += p != NULL && ptr == NULL;
    return p;
}

static void test_free(void *ctx, void *ptr)
{
    struct test_memory *m = ctx;

    m->live -= ptr != NULL;
    free(ptr);
}

void test_memory_init(struct test_memory *m)
{
    memset(m, 0, sizeof(*m));
    m->mem = (struct alloc){m, test_alloc, test_realloc, test_free};
}

static void keep_line(void *ctx, enum log_level level, const char *line, size_t length)
{
    struct test_log *t = ctx;

    (void)level;
    t->lines++;
    memcpy(t->last, line, length);
    t->last[length] = '\0';
}

void test_log_init(struct test_log *t)
{
    memset(t, 0, sizeof(*t));
    t->platform.ctx = t;
    t->platform.log_write = keep_line;
    log_init(&t->log, &t->platform);
}

uint32_t test_random(uint32_t *seed)
{
    *seed ^= *seed << 13;
    *seed ^= *seed >> 17;
    *seed ^= *seed << 5;
    return *seed;
}

/* libFuzzer brings its own main (see fuzz.c). */
#ifndef RULES_LIBFUZZER
int main(void)
{
    run_target_tests();
    run_access_tests();
    run_session_tests();
    run_environment_tests();
    run_fuzz_tests();
    printf("launchd_rules: %d checks, %d failures\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
#endif
