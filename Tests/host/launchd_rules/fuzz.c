/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Any bytes as a target, as a sequence of settings, and as the environment of a
 * merge. The suite runs it with bytes from a seeded generator. With libFuzzer:
 *   clang -g -O1 -fsanitize=fuzzer,address,undefined -DRULES_LIBFUZZER \
 *     -IServices/launchd/src Tests/host/launchd_rules/{check,fuzz}.c \
 *     Services/launchd/src/{target,environment,log}.c -o <new directory>/fuzz
 */

#include "check.h"
#include "environment.h"
#include "target.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>

#define TEXT_MAX 700
#define PIECES_MAX 32

/* A failure has to stop libFuzzer; the suite only counts it. */
#ifdef RULES_LIBFUZZER
#define REQUIRE(cond)                                                                              \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            abort();                                                                               \
        }                                                                                          \
    } while (0)
#else
#define REQUIRE(cond) CHECK(cond)
#endif

static void fuzz_target(const char *text)
{
    struct target target;
    char back[TARGET_MAX];
    int error = target_parse(text, &target);

    REQUIRE(error == 0 || error == EINVAL || error == ENOTSUP);
    if (error != 0) {
        return;
    }
    /* One text for one target. */
    REQUIRE(target_format(&target, back) == strlen(text));
    REQUIRE(strcmp(back, text) == 0);
    REQUIRE(target.label[0] == '\0' || target_label_valid(target.label));
    REQUIRE(target.kind == DOMAIN_PID ? target.pid > 0 : target.pid == 0);
    REQUIRE(target.uid != (uid_t)-1);
}

static size_t name_length(const char *entry)
{
    const char *equals = strchr(entry, '=');

    return equals != NULL ? (size_t)(equals - entry) : 0;
}

static void check_unique(char *const *entries)
{
    for (size_t i = 0; entries != NULL && entries[i] != NULL; i++) {
        REQUIRE(name_length(entries[i]) > 0);
        for (size_t k = 0; k < i; k++) {
            REQUIRE(strncmp(entries[i], entries[k], name_length(entries[i]) + 1) != 0);
        }
    }
}

static void fuzz_environment(char *text, size_t length)
{
    const char *pieces[PIECES_MAX + 1];
    size_t count = 0;
    struct environment env = {NULL, 0, 0};
    const struct environment *const domains[] = {&env};
    struct test_memory m;
    char **merged = NULL;

    test_memory_init(&m);
    for (char *at = text; at < text + length && count < PIECES_MAX; at += strlen(at) + 1) {
        pieces[count++] = at;
    }
    pieces[count] = NULL;
    for (size_t i = 0; i + 1 < count; i += 2) {
        int error = environment_set(&env, &m.mem, pieces[i], pieces[i + 1]);
        bool valid = pieces[i][0] != '\0' && strchr(pieces[i], '=') == NULL;

        REQUIRE(error == (valid ? 0 : EINVAL));
        if (valid) {
            const char *got = environment_get(&env, pieces[i]);

            REQUIRE(got != NULL && strcmp(got, pieces[i + 1]) == 0);
        }
        if (i % 6 == 4) {
            environment_unset(&env, &m.mem, pieces[i - 2]);
            REQUIRE(environment_get(&env, pieces[i - 2]) == NULL);
        }
    }
    check_unique(env.entries);
    REQUIRE(environment_merge(&m.mem, pieces, domains, 1, pieces + count / 2, &merged) == 0);
    check_unique(merged);
    m.mem.free(m.mem.ctx, merged);
    environment_free(&env, &m.mem);
    REQUIRE(m.live == 0);
}

int LLVMFuzzerTestOneInput(const uint8_t *bytes, size_t length)
{
    char *text;

    if (length > TEXT_MAX) {
        length = TEXT_MAX;
    }
    /* From the heap and of the exact size, so that ASan sees one byte too many. */
    text = malloc(length + 1);
    if (text == NULL) {
        return 0;
    }
    if (length != 0) {
        memcpy(text, bytes, length);
    }
    text[length] = '\0';
    fuzz_target(text);
    fuzz_environment(text, length);
    free(text);
    return 0;
}

#ifndef RULES_LIBFUZZER
void run_fuzz_tests(void)
{
    static const char *const starts[] = {
        "system",
        "system/",
        "user/",
        "gui/",
        "pid/",
        "login/",
        "session/",
        "user/5",
        "gui/0",
        "A=",
        "user/4294967",
        "pid/21474836",
        "system/com.example",
    };
    static const char likely[] = "0123456789/=AB \n\x7f\xff-+.";
    uint32_t seed = 0xfeedbeefu;
    uint8_t bytes[TEXT_MAX];

    for (int round = 0; round < 60000; round++) {
        const char *start = starts[test_random(&seed) % (sizeof(starts) / sizeof(starts[0]))];
        size_t length = strlen(start);
        size_t more = test_random(&seed) % (round % 16 == 0 ? 400 : 12);

        memcpy(bytes, start, length);
        for (; more > 0; more--) {
            /* With the NUL at the end of likely, which parts the settings. */
            bytes[length++] = test_random(&seed) % 8 == 0
                                  ? (uint8_t)test_random(&seed)
                                  : (uint8_t)likely[test_random(&seed) % sizeof(likely)];
        }
        LLVMFuzzerTestOneInput(bytes, length);
    }
}
#endif
