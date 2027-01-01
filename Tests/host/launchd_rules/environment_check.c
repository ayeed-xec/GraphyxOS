/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The variables of a domain against a model that is a plain array of names and
 * values, with random operations and every allocation refused in turn, and the
 * environment of a job against setting its variables one after the other.
 */

#include "check.h"
#include "environment.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define NAMES 40
#define VALUE_MAX 24

struct model {
    char name[1024][16];
    char value[1024][VALUE_MAX];
    size_t count;
};

static size_t model_find(const struct model *m, const char *name)
{
    size_t i = 0;

    while (i < m->count && strcmp(m->name[i], name) != 0) {
        i++;
    }
    return i;
}

static void model_set(struct model *m, const char *name, const char *value)
{
    size_t i = model_find(m, name);

    snprintf(m->name[i], sizeof(m->name[i]), "%s", name);
    snprintf(m->value[i], sizeof(m->value[i]), "%s", value);
    m->count += i == m->count;
}

static void model_unset(struct model *m, const char *name)
{
    for (size_t i = model_find(m, name) + 1; i < m->count; i++) {
        memcpy(m->name[i - 1], m->name[i], sizeof(m->name[i]));
        memcpy(m->value[i - 1], m->value[i], sizeof(m->value[i]));
    }
    m->count--;
}

static bool same_list(const struct model *m, char *const *entries)
{
    char want[16 + VALUE_MAX];

    for (size_t i = 0; i < m->count; i++) {
        snprintf(want, sizeof(want), "%s=%s", m->name[i], m->value[i]);
        if (entries[i] == NULL || strcmp(entries[i], want) != 0) {
            return false;
        }
    }
    return entries == NULL ? m->count == 0 : entries[m->count] == NULL;
}

static bool same_state(const struct model *m, const struct environment *env)
{
    size_t bytes = 0;

    for (size_t i = 0; i < m->count; i++) {
        bytes += strlen(m->name[i]) + strlen(m->value[i]) + 2;
    }
    return env->count == m->count && env->bytes == bytes &&
           (env->entries == NULL) == (m->count == 0) && same_list(m, env->entries);
}

/* Names that begin alike, so that a prefix is not taken for the name. */
static void pick_name(uint32_t *seed, char name[16])
{
    unsigned n = test_random(seed) % NAMES;

    snprintf(name, 16, n % 2 != 0 ? "A%u" : "A%uB", n / 2);
}

static void test_model(bool refuse)
{
    static struct model model[3];
    static struct model result;
    struct environment env[3];
    struct test_memory m;
    uint32_t seed = 0x1234567u;

    memset(model, 0, sizeof(model));
    memset(env, 0, sizeof(env));
    test_memory_init(&m);
    for (int step = 0; step < 30000; step++) {
        size_t which = test_random(&seed) % 3;
        char name[16];
        char value[VALUE_MAX];
        const char *got;
        unsigned action = test_random(&seed) % 16;
        int error;

        pick_name(&seed, name);
        snprintf(value, sizeof(value), "%.*s=%u", (int)(test_random(&seed) % 9), "abcdefgh",
                 test_random(&seed) % 100);
        m.fail_at = refuse && test_random(&seed) % 2 != 0 ? m.requests + 1 + (long)(seed % 2) : 0;
        if (action < 7) {
            error = environment_set(&env[which], &m.mem, name, value);
            CHECK(error == 0 || (error == ENOMEM && m.fail_at != 0));
            if (error == 0) {
                model_set(&model[which], name, value);
            }
        }
        else if (action < 14) {
            bool there = model_find(&model[which], name) < model[which].count;

            CHECK_INT(environment_unset(&env[which], &m.mem, name), there ? 0 : ENOENT);
            if (there) {
                model_unset(&model[which], name);
            }
        }
        else {
            const struct environment *const domains[] = {&env[0], &env[1]};
            char **merged = NULL;

            /* env[2] stands for the base in one half and for the job's own in the other. */
            bool as_base = action == 14;
            const char *const *third = (const char *const *)env[2].entries;

            error = environment_merge(&m.mem, as_base ? third : NULL, domains, 2,
                                      as_base ? NULL : third, &merged);
            CHECK(error == 0 || (error == ENOMEM && m.fail_at != 0 && merged == NULL));
            memset(&result, 0, sizeof(result));
            for (size_t i = 0; i < 3; i++) {
                const struct model *from = &model[as_base ? (i + 2) % 3 : i];

                for (size_t k = 0; k < from->count; k++) {
                    model_set(&result, from->name[k], from->value[k]);
                }
            }
            if (error == 0) {
                CHECK(merged != NULL && same_list(&result, merged));
                m.mem.free(m.mem.ctx, merged);
            }
        }
        CHECK(same_state(&model[which], &env[which]));
        pick_name(&seed, name);
        got = environment_get(&env[which], name);
        if (model_find(&model[which], name) == model[which].count) {
            CHECK(got == NULL);
        }
        else {
            CHECK(got != NULL &&
                  strcmp(got, model[which].value[model_find(&model[which], name)]) == 0);
        }
    }
    for (size_t i = 0; i < 3; i++) {
        environment_free(&env[i], &m.mem);
        CHECK(env[i].entries == NULL && env[i].count == 0 && env[i].bytes == 0);
        environment_free(&env[i], &m.mem);
    }
    CHECK_INT(m.live, 0);
}

static void test_names(void)
{
    struct environment env = {NULL, 0, 0};
    struct test_memory m;

    test_memory_init(&m);
    CHECK_INT(environment_set(&env, &m.mem, "", "x"), EINVAL);
    CHECK_INT(environment_set(&env, &m.mem, "A=B", "x"), EINVAL);
    CHECK_INT(environment_set(&env, &m.mem, "=", "x"), EINVAL);
    CHECK_INT(m.requests, 0);
    CHECK(environment_get(&env, "A") == NULL);
    CHECK_INT(environment_unset(&env, &m.mem, "A"), ENOENT);

    CHECK_INT(environment_set(&env, &m.mem, "A", "B=c"), 0);
    CHECK(environment_get(&env, "A=B") == NULL);
    CHECK(environment_get(&env, "") == NULL);
    CHECK_INT(environment_unset(&env, &m.mem, "A=B"), ENOENT);
    /* A value taken from the entry it replaces. */
    CHECK_INT(environment_set(&env, &m.mem, "A", environment_get(&env, "A") + 2), 0);
    CHECK(strcmp(environment_get(&env, "A"), "c") == 0);
    CHECK_INT(environment_set(&env, &m.mem, "A", ""), 0);
    CHECK(strcmp(environment_get(&env, "A"), "") == 0);
    environment_free(&env, &m.mem);
    CHECK_INT(m.live, 0);
}

static void test_limits(void)
{
    static char big[ENVIRONMENT_TOTAL_MAX + 2];
    struct environment env = {NULL, 0, 0};
    struct test_memory m;
    char name[16];
    size_t left;

    test_memory_init(&m);
    for (int i = 0; i < ENVIRONMENT_VARIABLES_MAX; i++) {
        snprintf(name, sizeof(name), "V%d", i);
        CHECK_INT(environment_set(&env, &m.mem, name, "1"), 0);
    }
    CHECK_INT(environment_set(&env, &m.mem, "W", "1"), E2BIG);
    CHECK_INT(environment_set(&env, &m.mem, "V7", "2"), 0);
    CHECK_INT(env.count, ENVIRONMENT_VARIABLES_MAX);
    CHECK(env.entries[env.count] == NULL);
    CHECK_INT(environment_unset(&env, &m.mem, "V0"), 0);
    CHECK_INT(environment_set(&env, &m.mem, "W", "1"), 0);
    CHECK(strcmp(env.entries[env.count - 1], "W=1") == 0);
    environment_free(&env, &m.mem);

    /* "A=" and NUL are 3 bytes. One string is not larger than a request can carry. */
    memset(big, 'x', sizeof(big) - 1);
    big[JOBWIRE_MAX_STRING - 1] = '\0';
    CHECK_INT(environment_set(&env, &m.mem, "A", big), E2BIG);
    CHECK_INT(environment_set(&env, &m.mem, big, "A"), E2BIG);
    CHECK(env.entries == NULL && env.count == 0 && env.bytes == 0);
    big[JOBWIRE_MAX_STRING - 2] = '\0';
    CHECK_INT(environment_set(&env, &m.mem, "A", big), 0);
    CHECK_INT(env.bytes, JOBWIRE_MAX_STRING + 1);
    CHECK_INT(environment_set(&env, &m.mem, "B", big), 0);
    CHECK_INT(environment_set(&env, &m.mem, "C", big), 0);
    /* All of it exactly full, and one more. */
    big[JOBWIRE_MAX_STRING - 2] = 'x';
    left = ENVIRONMENT_TOTAL_MAX - env.bytes - 3;
    big[left] = '\0';
    CHECK_INT(environment_set(&env, &m.mem, "D", big), 0);
    CHECK_INT(env.bytes, ENVIRONMENT_TOTAL_MAX);
    CHECK_INT(environment_set(&env, &m.mem, "E", ""), E2BIG);
    big[left] = 'x';
    big[left + 1] = '\0';
    CHECK_INT(environment_set(&env, &m.mem, "D", big), E2BIG);
    CHECK_INT(env.bytes, ENVIRONMENT_TOTAL_MAX);
    /* What the old value held is free for the new one. */
    big[left] = '\0';
    CHECK_INT(environment_set(&env, &m.mem, "D", big), 0);
    big[left] = 'x';
    big[left + 1] = 'x';
    CHECK_INT(environment_set(&env, &m.mem, big, ""), E2BIG);
    CHECK_INT(environment_set(&env, &m.mem, "B", big), E2BIG);
    environment_free(&env, &m.mem);
    CHECK_INT(m.live, 0);
}

static void check_merged(const char *const *base, const struct environment *const *domains,
                         size_t ndomains, const char *const *own, const char *const *want)
{
    struct test_memory m;
    char **merged = NULL;
    size_t i = 0;

    test_memory_init(&m);
    CHECK_INT(environment_merge(&m.mem, base, domains, ndomains, own, &merged), 0);
    CHECK_INT(m.live, 1);
    for (; want[i] != NULL && merged[i] != NULL; i++) {
        CHECK(strcmp(merged[i], want[i]) == 0);
    }
    CHECK(want[i] == NULL && merged[i] == NULL);
    m.mem.free(m.mem.ctx, merged);
    CHECK_INT(m.live, 0);
}

#define LIST(...) ((const char *const[]){__VA_ARGS__, NULL})

static void test_merge_by_hand(void)
{
    static const char *const nothing[] = {NULL};
    struct environment outer = {NULL, 0, 0};
    struct environment inner = {NULL, 0, 0};
    const struct environment *const domains[] = {&outer, &inner};
    struct test_memory m;

    test_memory_init(&m);
    check_merged(NULL, NULL, 0, NULL, nothing);
    check_merged(nothing, domains, 2, nothing, nothing);
    environment_set(&outer, &m.mem, "PATH", "/outer");
    environment_set(&outer, &m.mem, "O", "o");
    environment_set(&inner, &m.mem, "PATH", "/inner");
    environment_set(&inner, &m.mem, "I", "i");
    check_merged(LIST("PATH=/base", "B=b"), domains, 2, LIST("O=own", "J=j"),
                 LIST("PATH=/inner", "B=b", "O=own", "I=i", "J=j"));
    check_merged(NULL, domains, 2, LIST("PATH=/own"), LIST("PATH=/own", "O=o", "I=i"));
    /* Two in the base: the first; two of the job's own: the last. */
    check_merged(LIST("X=1", "X=2"), NULL, 0, LIST("Y=1", "Y=2"), LIST("X=1", "Y=2"));
    check_merged(LIST("X=1", "X=2"), NULL, 0, LIST("X=3"), LIST("X=3"));
    /* No variables, in what comes from outside. */
    check_merged(LIST("", "novalue", "=x", "A="), NULL, 0, LIST("=", "B==", "A"),
                 LIST("A=", "B=="));
    /* Names that begin alike are different. */
    check_merged(LIST("AB=1", "A=1", "ABC=1"), NULL, 0, LIST("A=2"), LIST("AB=1", "A=2", "ABC=1"));
    environment_free(&outer, &m.mem);
    environment_free(&inner, &m.mem);
    CHECK_INT(m.live, 0);
}

/* Each allocation of a first setting, a later one and a merge refused in turn. */
static void test_refused_memory(void)
{
    struct environment env = {NULL, 0, 0};
    const struct environment *const domains[] = {&env};
    struct test_memory m;
    char **merged = NULL;
    char *entry;
    int refusals = 0;

    test_memory_init(&m);
    for (int step = 0; step < 4; step++) {
        for (long nth = 1;; nth++) {
            size_t count = env.count;
            size_t bytes = env.bytes;
            long live = m.live;
            int error;

            entry = count != 0 ? env.entries[0] : NULL;
            m.fail_at = m.requests + nth;
            error =
                step == 3
                    ? environment_merge(&m.mem, LIST("X=1"), domains, 1, LIST("Y=1"), &merged)
                    : environment_set(&env, &m.mem, step == 1 ? "B" : "A", step == 2 ? "2" : "1");
            if (error == 0) {
                break;
            }
            refusals++;
            CHECK_INT(error, ENOMEM);
            CHECK(env.count == count && env.bytes == bytes && m.live == live && merged == NULL);
            CHECK(count == 0 ? env.entries == NULL : env.entries[0] == entry);
        }
    }
    /* The entry and the array; the entry; the entry; the work space and the block. */
    CHECK_INT(refusals, 6);
    m.mem.free(m.mem.ctx, merged);
    environment_free(&env, &m.mem);
    CHECK_INT(m.live, 0);
}

static double milliseconds(void)
{
    struct timespec now;

    clock_gettime(CLOCK_MONOTONIC, &now);
    return (double)now.tv_sec * 1e3 + (double)now.tv_nsec / 1e6;
}

/* count entries whose names have the same first half of width bytes. */
static char **make_entries(size_t count, int width, char letter)
{
    char **entries = calloc(count + 1, sizeof(*entries));

    for (size_t i = 0; i < count; i++) {
        entries[i] = malloc((size_t)width + 24);
        memset(entries[i], letter, (size_t)width);
        snprintf(entries[i] + width - 8, 24, "%08zu=v", (i * 7919) % count);
    }
    return entries;
}

static void free_entries(char **entries)
{
    for (size_t i = 0; entries[i] != NULL; i++) {
        free(entries[i]);
    }
    free(entries);
}

static double time_merge(char **base, const struct environment *env, char **own, int rounds,
                         size_t want)
{
    struct test_memory m;
    double start = milliseconds();
    size_t count = 0;

    test_memory_init(&m);
    for (int i = 0; i < rounds; i++) {
        char **merged = NULL;

        CHECK_INT(environment_merge(&m.mem, (const char *const *)base, &env, env != NULL,
                                    (const char *const *)own, &merged),
                  0);
        for (count = 0; merged[count] != NULL; count++) {
        }
        m.mem.free(m.mem.ctx, merged);
    }
    CHECK_INT(count, want);
    CHECK_INT(m.live, 0);
    return (milliseconds() - start) / rounds;
}

/*
 * The time of the largest domain with a job of 512 variables, printed. What is
 * asserted is the growth: 200000 entries are 20 seconds and more for anything
 * quadratic and a fraction of one for a sort.
 */
static void test_time(void)
{
    struct environment env = {NULL, 0, 0};
    struct test_memory m;
    char **domain = make_entries(512, 500, 'd');
    char **own = make_entries(512, 500, 'o');
    char **many = make_entries(200000, 16, 'm');
    double start;
    double large;

    test_memory_init(&m);
    start = milliseconds();
    for (size_t i = 0; i < 512; i++) {
        char *equals = strchr(domain[i], '=');

        *equals = '\0';
        CHECK_INT(environment_set(&env, &m.mem, domain[i], equals + 1), 0);
        *equals = '=';
    }
    printf("launchd_rules: 512 sets of 500-byte names %.3f ms", milliseconds() - start);
    printf(", merge of 512 and 512 %.3f ms", time_merge(NULL, &env, own, 100, 1024));
    printf(", of 512 and the same 512 %.3f ms", time_merge(NULL, &env, domain, 100, 512));
    large = time_merge(many, NULL, NULL, 1, 200000);
    printf(", of 200000 %.0f ms\n", large);
    CHECK(large < 8000);
    environment_free(&env, &m.mem);
    CHECK_INT(m.live, 0);
    free_entries(domain);
    free_entries(own);
    free_entries(many);
}

void run_environment_tests(void)
{
    test_model(false);
    test_model(true);
    test_names();
    test_limits();
    test_merge_by_hand();
    test_refused_memory();
    test_time();
}
