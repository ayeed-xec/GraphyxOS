/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "check.h"
#include "jobwire.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

static void *test_alloc(void *ctx, size_t size)
{
    (void)ctx;
    return malloc(size);
}

static void *test_realloc(void *ctx, void *ptr, size_t size)
{
    (void)ctx;
    return realloc(ptr, size);
}

static void test_free(void *ctx, void *ptr)
{
    (void)ctx;
    free(ptr);
}

static const struct jobwire_alloc test_mem = {NULL, test_alloc, test_realloc, test_free};

static const char *const test_argv[] = {"/bin/job", "-x", "two words", NULL};
static const char *const test_envp[] = {"A=1", "B=2", NULL};

static void make_spec(struct jobwire_spec *spec)
{
    memset(spec, 0, sizeof(*spec));
    spec->program = "/bin/job";
    spec->argv = test_argv;
    spec->envp = test_envp;
    spec->root_directory = "/private/var/root";
    spec->working_directory = "/tmp";
    spec->umask_set = true;
    spec->umask_value = 022;
    spec->user_set = true;
    spec->uid = 501;
    spec->group_set = true;
    spec->gid = 20;
    spec->init_groups = true;
    spec->user_name = "alice";
    spec->stdin_path = "/dev/null";
    spec->stdout_path = "/var/log/out";
    spec->stderr_path = "/var/log/err";
    spec->limits[JOBWIRE_LIMIT_NOFILE].have_soft = true;
    spec->limits[JOBWIRE_LIMIT_NOFILE].soft = 256;
    spec->limits[JOBWIRE_LIMIT_CORE].have_hard = true;
    spec->limits[JOBWIRE_LIMIT_CORE].hard = 0;
    spec->limits[JOBWIRE_LIMIT_STACK].have_soft = true;
    spec->limits[JOBWIRE_LIMIT_STACK].soft = 8 * 1024 * 1024;
    spec->limits[JOBWIRE_LIMIT_STACK].have_hard = true;
    spec->limits[JOBWIRE_LIMIT_STACK].hard = 8 * 1024 * 1024;
    spec->nice_set = true;
    spec->nice_value = 5;
}

static void test_roundtrip(void)
{
    struct jobwire_spec spec;
    struct jobwire_spec out;
    unsigned char *bytes = NULL;
    size_t length = 0;
    int r;

    make_spec(&spec);
    r = jobwire_encode(&test_mem, &spec, &bytes, &length);
    CHECK_INT(r, 0);
    CHECK(bytes != NULL && length > 4);
    if (bytes == NULL) {
        return;
    }
    r = jobwire_decode(&test_mem, bytes, length, &out);
    CHECK_INT(r, 0);
    CHECK(out.program != NULL && strcmp(out.program, "/bin/job") == 0);
    CHECK(out.argv != NULL && out.argv[0] != NULL && strcmp(out.argv[0], "/bin/job") == 0);
    CHECK(out.argv != NULL && out.argv[2] != NULL && strcmp(out.argv[2], "two words") == 0 &&
          out.argv[3] == NULL);
    CHECK(out.envp != NULL && out.envp[1] != NULL && strcmp(out.envp[1], "B=2") == 0 &&
          out.envp[2] == NULL);
    CHECK(out.root_directory != NULL && strcmp(out.root_directory, "/private/var/root") == 0);
    CHECK(out.working_directory != NULL && strcmp(out.working_directory, "/tmp") == 0);
    CHECK(out.umask_set && out.umask_value == 022);
    CHECK(out.user_set && out.uid == 501);
    CHECK(out.group_set && out.gid == 20);
    CHECK(out.init_groups);
    CHECK(out.user_name != NULL && strcmp(out.user_name, "alice") == 0);
    CHECK(out.stdin_path != NULL && strcmp(out.stdin_path, "/dev/null") == 0);
    CHECK(out.stdout_path != NULL && strcmp(out.stdout_path, "/var/log/out") == 0);
    CHECK(out.stderr_path != NULL && strcmp(out.stderr_path, "/var/log/err") == 0);
    CHECK(out.limits[JOBWIRE_LIMIT_NOFILE].have_soft &&
          out.limits[JOBWIRE_LIMIT_NOFILE].soft == 256 &&
          !out.limits[JOBWIRE_LIMIT_NOFILE].have_hard);
    CHECK(!out.limits[JOBWIRE_LIMIT_CORE].have_soft && out.limits[JOBWIRE_LIMIT_CORE].have_hard &&
          out.limits[JOBWIRE_LIMIT_CORE].hard == 0);
    CHECK(out.limits[JOBWIRE_LIMIT_STACK].have_soft &&
          out.limits[JOBWIRE_LIMIT_STACK].soft == 8 * 1024 * 1024 &&
          out.limits[JOBWIRE_LIMIT_STACK].have_hard &&
          out.limits[JOBWIRE_LIMIT_STACK].hard == 8 * 1024 * 1024);
    CHECK(out.nice_set && out.nice_value == 5);
    jobwire_spec_free(&test_mem, &out);
    free(bytes);
}

static void test_rejections(void)
{
    struct jobwire_spec spec;
    struct jobwire_spec out;
    unsigned char *bytes = NULL;
    size_t length = 0;
    size_t cut;
    int r;

    make_spec(&spec);
    spec.program = "relative";
    CHECK(jobwire_encode(&test_mem, &spec, &bytes, &length) != 0);
    spec.program = "/bin/job";
    spec.umask_set = true;
    spec.umask_value = 01000;
    CHECK(jobwire_encode(&test_mem, &spec, &bytes, &length) != 0);
    make_spec(&spec);
    r = jobwire_encode(&test_mem, &spec, &bytes, &length);
    CHECK_INT(r, 0);
    if (r != 0 || bytes == NULL) {
        return;
    }
    for (cut = 0; cut < length; cut++) {
        CHECK(jobwire_decode(&test_mem, bytes, cut, &out) != 0);
    }
    bytes[0] = 'X';
    CHECK(jobwire_decode(&test_mem, bytes, length, &out) != 0);
    bytes[0] = 'G';
    bytes[length - 1] = 0x7f;
    CHECK(jobwire_decode(&test_mem, bytes, length, &out) != 0);
    free(bytes);
}

static void test_failure_record(void)
{
    char rec[64];
    char expected[64];
    enum jobwire_step step = JOBWIRE_STEP_REQUEST;
    const char *bad = "JOBFAIL nosuch 1\n";
    int err = 0;
    int n;

    n = jobwire_format_failure(JOBWIRE_STEP_USER, EPERM, rec, sizeof(rec));
    snprintf(expected, sizeof(expected), JOBWIRE_FAIL_PREFIX "%d %d\n", (int)JOBWIRE_STEP_USER,
             EPERM);
    CHECK_INT(n, (int)strlen(expected));
    CHECK(strcmp(rec, expected) == 0);
    CHECK_INT(jobwire_parse_failure((const unsigned char *)rec, strlen(rec), &step, &err), 0);
    CHECK(step == JOBWIRE_STEP_USER);
    CHECK_INT(err, EPERM);
    CHECK(jobwire_parse_failure((const unsigned char *)"JOBFAIL user 1\nX",
                                strlen("JOBFAIL user 1\nX"), &step, &err) != 0);
    CHECK(jobwire_parse_failure((const unsigned char *)"nope", 4, &step, &err) != 0);
    CHECK(jobwire_parse_failure((const unsigned char *)bad, strlen(bad), &step, &err) != 0);
    CHECK(jobwire_parse_failure((const unsigned char *)"JOBFAIL user\n", strlen("JOBFAIL user\n"),
                                &step, &err) != 0);
    CHECK(jobwire_format_failure(JOBWIRE_STEP_USER, EPERM, rec, 4) < 0);
    CHECK(strcmp(jobwire_step_name(JOBWIRE_STEP_ROOT), "root") == 0);
    CHECK(strcmp(jobwire_step_name(JOBWIRE_STEP_EXEC), "exec") == 0);
    CHECK(strcmp(jobwire_step_name(JOBWIRE_STEP_STDERR), "stderr") == 0);
}

static void test_pipe(void)
{
    struct jobwire_spec spec;
    unsigned char *bytes = NULL;
    unsigned char *got = NULL;
    size_t length = 0;
    size_t got_len = 0;
    int pfd[2];
    int r;

    make_spec(&spec);
    CHECK_INT(jobwire_encode(&test_mem, &spec, &bytes, &length), 0);
    CHECK_INT(pipe(pfd), 0);
    CHECK_INT(jobwire_write_all(pfd[1], bytes, length), 0);
    close(pfd[1]);
    r = jobwire_read_fd(pfd[0], &test_mem, &got, &got_len);
    close(pfd[0]);
    CHECK_INT(r, 0);
    CHECK(got != NULL && got_len == length && memcmp(got, bytes, length) == 0);
    free(got);
    free(bytes);
}

static unsigned fuzz_next(unsigned *state)
{
    unsigned x = *state;

    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    *state = x;
    return x;
}

static void test_fuzz(void)
{
    struct jobwire_spec spec;
    struct jobwire_spec out;
    unsigned char *bytes = NULL;
    unsigned char *copy;
    size_t length = 0;
    unsigned state = 0x9e3779b9u;
    unsigned round;

    make_spec(&spec);
    CHECK_INT(jobwire_encode(&test_mem, &spec, &bytes, &length), 0);
    if (bytes == NULL) {
        return;
    }
    copy = malloc(length + 64);
    if (copy == NULL) {
        free(bytes);
        return;
    }
    for (round = 0; round < 5000; round++) {
        size_t n = length;
        unsigned flips = 1u + fuzz_next(&state) % 8u;
        unsigned i;

        memcpy(copy, bytes, length);
        if (round % 7 == 0) {
            n = fuzz_next(&state) % (length + 64);
            for (i = (unsigned)length; i < n; i++) {
                copy[i] = (unsigned char)fuzz_next(&state);
            }
        }
        for (i = 0; i < flips && n > 0; i++) {
            size_t pos = fuzz_next(&state) % n;

            copy[pos] ^= (unsigned char)(fuzz_next(&state) | 1u);
        }
        if (jobwire_decode(&test_mem, copy, n, &out) == 0) {
            jobwire_spec_free(&test_mem, &out);
        }
    }
    free(copy);
    free(bytes);
}

static long elapsed_ms(const struct timespec *start, const struct timespec *end)
{
    return (long)(end->tv_sec - start->tv_sec) * 1000 +
           (long)(end->tv_nsec - start->tv_nsec) / 1000000;
}

static void test_write_deadline(void)
{
    int sv[2];
    int small = 4096;
    int flags;
    unsigned char chunk[4096];
    unsigned char got[2];
    struct timespec start;
    struct timespec end;
    long took;
    int r = 0;
    int i;

    memset(chunk, 0x5a, sizeof(chunk));
    CHECK_INT(socketpair(AF_UNIX, SOCK_STREAM, 0, sv), 0);
    (void)setsockopt(sv[0], SOL_SOCKET, SO_SNDBUF, &small, sizeof(small));
    CHECK_INT(jobwire_write_deadline(sv[0], (const unsigned char *)"ok", 2, 1000), 0);
    CHECK_INT((int)read(sv[1], got, sizeof(got)), 2);
    CHECK(memcmp(got, "ok", 2) == 0);
    flags = fcntl(sv[0], F_GETFL, 0);
    CHECK(flags >= 0 && (flags & O_NONBLOCK) == 0);
    CHECK(clock_gettime(CLOCK_MONOTONIC, &start) == 0);
    for (i = 0; i < 2000; i++) {
        r = jobwire_write_deadline(sv[0], chunk, sizeof(chunk), 20);
        if (r != 0) {
            break;
        }
    }
    CHECK(clock_gettime(CLOCK_MONOTONIC, &end) == 0);
    CHECK_INT(r, ETIMEDOUT);
    took = elapsed_ms(&start, &end);
    CHECK(took >= 10);
    CHECK(took < 3000);
    flags = fcntl(sv[0], F_GETFL, 0);
    CHECK(flags >= 0 && (flags & O_NONBLOCK) == 0);
    close(sv[0]);
    close(sv[1]);
}

void run_jobwire_tests(void)
{
    test_roundtrip();
    test_rejections();
    test_failure_record();
    test_write_deadline();
    test_pipe();
    test_fuzz();
}
