/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "check.h"
#include "environment.h"
#include "fake_platform.h"
#include "jobwire.h"
#include "launchd.h"

#include <errno.h>
#include <fcntl.h>
#include <stddef.h>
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
    spec->limits[JOBWIRE_LIMIT_CORE].hard_lowers = true;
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
    CHECK(out.limits[JOBWIRE_LIMIT_CORE].hard_lowers &&
          !out.limits[JOBWIRE_LIMIT_STACK].hard_lowers &&
          !out.limits[JOBWIRE_LIMIT_NOFILE].hard_lowers);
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

static const uint32_t test_groups[] = {20, 12, 61, 0xfffffffeu};

static void make_bundle_spec(struct jobwire_spec *spec)
{
    uint32_t i;

    memset(spec, 0, sizeof(*spec));
    spec->envp = test_envp;
    spec->working_directory = "/";
    spec->user_set = true;
    spec->uid = 501;
    spec->group_set = true;
    spec->gid = 20;
    spec->groups_set = true;
    spec->groups = test_groups;
    spec->ngroups = 4;
    spec->bundle_path = "/Applications/Foo.app/Contents/XPCServices/worker.xpc";
    spec->service_name = "com.example.worker";
    for (i = 0; i < 8; i++) {
        spec->client_token[i] = 0x01020304u * (i + 1);
    }
    spec->client_changed_ids = true;
}

/* Encodes spec, and returns the result of decoding it again into *out. */
static int recode(const struct jobwire_spec *spec, struct jobwire_spec *out)
{
    unsigned char *bytes = NULL;
    size_t length = 0;
    int r = jobwire_encode(&test_mem, spec, &bytes, &length);

    if (r == 0) {
        r = jobwire_decode(&test_mem, bytes, length, out);
        free(bytes);
    }
    return r;
}

static void test_bundle_roundtrip(void)
{
    static const char *const no_argv[] = {NULL};
    struct jobwire_spec spec;
    struct jobwire_spec out;
    size_t n;

    make_bundle_spec(&spec);
    CHECK_INT(recode(&spec, &out), 0);
    CHECK(out.program == NULL && out.argv != NULL && out.argv[0] == NULL);
    CHECK(out.bundle_path != NULL && strcmp(out.bundle_path, spec.bundle_path) == 0);
    CHECK(out.service_name != NULL && strcmp(out.service_name, spec.service_name) == 0);
    CHECK(memcmp(out.client_token, spec.client_token, sizeof(out.client_token)) == 0);
    CHECK(out.client_changed_ids);
    jobwire_spec_free(&test_mem, &out);
    spec.client_changed_ids = false;
    CHECK_INT(recode(&spec, &out), 0);
    CHECK(!out.client_changed_ids);
    CHECK(out.groups_set && out.ngroups == 4);
    CHECK(out.groups != NULL && memcmp(out.groups, test_groups, sizeof(test_groups)) == 0);
    CHECK(out.envp != NULL && out.envp[0] != NULL && strcmp(out.envp[0], "A=1") == 0);
    jobwire_spec_free(&test_mem, &out);
    CHECK(out.groups == NULL && out.bundle_path == NULL && out.service_name == NULL);
    spec.argv = no_argv;
    CHECK_INT(recode(&spec, &out), 0);
    jobwire_spec_free(&test_mem, &out);

    /* The groups of any job: none is not the same as not set. */
    make_spec(&spec);
    CHECK_INT(recode(&spec, &out), 0);
    CHECK(!out.groups_set && out.ngroups == 0);
    jobwire_spec_free(&test_mem, &out);
    spec.groups_set = true;
    for (n = 0; n <= JOBWIRE_MAX_GROUPS + 1; n++) {
        uint32_t groups[JOBWIRE_MAX_GROUPS + 1];
        size_t i;

        for (i = 0; i <= JOBWIRE_MAX_GROUPS; i++) {
            groups[i] = (uint32_t)(1000 + i);
        }
        spec.groups = n == 0 ? NULL : groups;
        spec.ngroups = n;
        if (n > JOBWIRE_MAX_GROUPS) {
            CHECK_INT(recode(&spec, &out), EINVAL);
            break;
        }
        CHECK_INT(recode(&spec, &out), 0);
        CHECK(out.groups_set && out.ngroups == n);
        CHECK(n == 0 || (out.groups != NULL && memcmp(out.groups, groups, n * 4) == 0));
        jobwire_spec_free(&test_mem, &out);
    }
    spec.groups = NULL;
    spec.ngroups = 1;
    CHECK_INT(recode(&spec, &out), EINVAL);
}

/* A request is for a program or for a bundle, and whole. */
static void test_bundle_encode_rejections(void)
{
    struct jobwire_spec good;
    struct jobwire_spec spec;
    struct jobwire_spec out;

    make_bundle_spec(&good);
#define REFUSED(change)                                                                            \
    do {                                                                                           \
        spec = good;                                                                               \
        change;                                                                                    \
        CHECK_INT(recode(&spec, &out), EINVAL);                                                    \
    } while (0)
    REFUSED(spec.program = "/bin/job");
    REFUSED(spec.argv = test_argv);
    REFUSED(spec.bundle_path = NULL);
    REFUSED(spec.bundle_path = "");
    REFUSED(spec.bundle_path = "Foo.app/w.xpc");
    REFUSED(spec.service_name = NULL);
    REFUSED(spec.service_name = "");
    REFUSED(spec.root_directory = "/private");
    REFUSED(spec.user_set = false);
    REFUSED(spec.group_set = false);
    REFUSED(spec.groups_set = false);
    make_spec(&good);
    REFUSED(spec.service_name = "com.example.worker");
    REFUSED(spec.bundle_path = "/w.xpc");
    REFUSED(spec.program = NULL);
    REFUSED(spec.argv = NULL);
    /* A job of a user's domain has nothing that only root may ask for. */
    REFUSED(spec.for_user = true);
    memset(&good, 0, sizeof(good));
    good.program = "/bin/job";
    good.argv = test_argv;
    good.for_user = true;
    good.user_set = true;
    good.uid = 501;
    good.nice_set = true;
    good.nice_value = 3;
    good.limits[0].have_soft = true;
    CHECK_INT(recode(&good, &out), 0);
    CHECK(out.for_user && out.user_set && out.uid == 501);
    jobwire_spec_free(&test_mem, &out);
    REFUSED(spec.user_set = false);
    REFUSED(spec.group_set = true);
    REFUSED(spec.init_groups = true);
    REFUSED(spec.groups_set = true);
    REFUSED(spec.user_name = "root");
    REFUSED(spec.root_directory = "/tmp");
    REFUSED(spec.nice_value = -1);
#undef REFUSED
}

/* The frame with a tag, or length when there is none. */
static size_t find_frame(const unsigned char *bytes, size_t length, unsigned char tag, size_t *size)
{
    size_t at = 4;

    while (at + 5 <= length) {
        *size = 5 + ((size_t)bytes[at + 1] | (size_t)bytes[at + 2] << 8);
        if (bytes[at] == tag) {
            return at;
        }
        at += *size;
    }
    return length;
}

enum { WIRE_PROGRAM = 1, WIRE_ARG = 2, WIRE_ROOT = 4, WIRE_UID = 7, WIRE_GID = 8 };
enum { WIRE_GROUPS = 16, WIRE_BUNDLE = 17, WIRE_SERVICE = 18, WIRE_CLIENT = 19 };

/* Decodes bytes with a frame put in front of all others. */
static int decode_with(const unsigned char *bytes, size_t length, unsigned char tag,
                       const char *payload, size_t size)
{
    unsigned char *copy = malloc(length + 5 + size);
    struct jobwire_spec out;
    int r;

    if (copy == NULL) {
        return -1;
    }
    memcpy(copy, bytes, 4);
    copy[4] = tag;
    copy[5] = (unsigned char)size;
    copy[6] = (unsigned char)(size >> 8);
    copy[7] = 0;
    copy[8] = 0;
    memcpy(copy + 9, payload, size);
    memcpy(copy + 9 + size, bytes + 4, length - 4);
    r = jobwire_decode(&test_mem, copy, length + 5 + size, &out);
    if (r == 0) {
        jobwire_spec_free(&test_mem, &out);
    }
    free(copy);
    return r;
}

static void test_bundle_decode_rejections(void)
{
    static const unsigned char needed[] = {WIRE_UID,    WIRE_GID,     WIRE_GROUPS,
                                           WIRE_BUNDLE, WIRE_SERVICE, WIRE_CLIENT};
    static const char zeros[128];
    struct jobwire_spec spec;
    struct jobwire_spec out;
    unsigned char *bytes = NULL;
    unsigned char *copy;
    size_t length = 0;
    size_t size;
    size_t i;

    make_bundle_spec(&spec);
    CHECK_INT(jobwire_encode(&test_mem, &spec, &bytes, &length), 0);
    copy = malloc(length);
    if (bytes == NULL || copy == NULL) {
        CHECK(false);
        free(bytes);
        free(copy);
        return;
    }
    for (i = 0; i < length; i++) {
        /* A copy of its own length, so that a read past the end is seen. */
        unsigned char *cut = malloc(i + 1);

        if (cut == NULL) {
            break;
        }
        memcpy(cut, bytes, i);
        CHECK_INT(jobwire_decode(&test_mem, cut, i, &out), EPROTO);
        free(cut);
    }
    for (i = 0; i < sizeof(needed); i++) {
        size_t at = find_frame(bytes, length, needed[i], &size);

        CHECK(at < length);
        memcpy(copy, bytes, at);
        memcpy(copy + at, bytes + at + size, length - at - size);
        CHECK_INT(jobwire_decode(&test_mem, copy, length - size, &out), EPROTO);
        /* the same frame twice */
        CHECK_INT(decode_with(bytes, length, needed[i], (const char *)bytes + at + 5, size - 5),
                  EPROTO);
    }
    CHECK_INT(decode_with(bytes, length, WIRE_PROGRAM, "/bin/sh", 7), EPROTO);
    CHECK_INT(decode_with(bytes, length, WIRE_ARG, "x", 1), EPROTO);
    CHECK_INT(decode_with(bytes, length, WIRE_ROOT, "/", 1), EPROTO);
    CHECK_INT(decode_with(bytes, length, 20, "", 0), EPROTO);
    free(copy);
    free(bytes);

    /* The new frames in the request of a program: only groups are allowed. */
    make_spec(&spec);
    bytes = NULL;
    CHECK_INT(jobwire_encode(&test_mem, &spec, &bytes, &length), 0);
    if (bytes == NULL) {
        return;
    }
    CHECK_INT(decode_with(bytes, length, WIRE_BUNDLE, "/w.xpc", 6), EPROTO);
    CHECK_INT(decode_with(bytes, length, WIRE_SERVICE, "w", 1), EPROTO);
    CHECK_INT(decode_with(bytes, length, WIRE_CLIENT, zeros, 32), EPROTO);
    for (size = 0; size <= 72; size++) {
        CHECK_INT(decode_with(bytes, length, WIRE_GROUPS, zeros, size),
                  size % 4 == 0 && size <= 64 ? 0 : EPROTO);
    }
    free(bytes);
}

struct failing {
    long live;
    long calls;
    long fail_at;
};

static void *failing_alloc(void *ctx, size_t size)
{
    struct failing *f = ctx;
    void *p = ++f->calls == f->fail_at ? NULL : malloc(size);

    f->live += p != NULL;
    return p;
}

static void *failing_realloc(void *ctx, void *ptr, size_t size)
{
    struct failing *f = ctx;
    void *p = ++f->calls == f->fail_at ? NULL : realloc(ptr, size);

    f->live += p != NULL && ptr == NULL;
    return p;
}

static void failing_free(void *ctx, void *ptr)
{
    struct failing *f = ctx;

    f->live -= ptr != NULL;
    free(ptr);
}

static void test_bundle_no_memory(void)
{
    static const struct jobwire_spec empty;
    struct failing f = {0, 0, 0};
    struct jobwire_alloc mem = {&f, failing_alloc, failing_realloc, failing_free};
    struct jobwire_spec spec;
    struct jobwire_spec out;
    unsigned char *bytes = NULL;
    size_t length = 0;
    int r = ENOMEM;

    make_bundle_spec(&spec);
    for (f.fail_at = 1; f.fail_at < 100 && r != 0; f.fail_at++) {
        f.calls = 0;
        r = jobwire_encode(&mem, &spec, &bytes, &length);
        CHECK(r == 0 || (r == ENOMEM && f.live == 0));
    }
    CHECK_INT(r, 0);
    r = ENOMEM;
    for (f.fail_at = 1; f.fail_at < 100 && r != 0; f.fail_at++) {
        f.calls = 0;
        r = jobwire_decode(&mem, bytes, length, &out);
        CHECK(r == 0 || (r == ENOMEM && f.live == 1 && memcmp(&out, &empty, sizeof(out)) == 0));
    }
    CHECK_INT(r, 0);
    CHECK(f.fail_at > 9);
    jobwire_spec_free(&mem, &out);
    mem.free(mem.ctx, bytes);
    CHECK_INT(f.live, 0);
}

/* Each has a frame of its own that says yes, once. */
static void test_flags(void)
{
    enum { FIRST = 21, COUNT = 2, UNKNOWN = 24 };
    static const size_t offsets[COUNT] = {
        offsetof(struct jobwire_spec, low_priority_io),
        offsetof(struct jobwire_spec, low_priority_background_io),
    };
    struct jobwire_spec spec;
    struct jobwire_spec out;
    unsigned char *bytes = NULL;
    size_t length = 0;
    size_t size;

    for (unsigned set = 0; set < 1u << COUNT; set++) {
        for (int bundle = 0; bundle < 2; bundle++) {
            if (bundle != 0) {
                make_bundle_spec(&spec);
            }
            else {
                make_spec(&spec);
            }
            for (int i = 0; i < COUNT; i++) {
                *((bool *)((char *)&spec + offsets[i])) = (set >> i & 1) != 0;
            }
            CHECK_INT(recode(&spec, &out), 0);
            for (int i = 0; i < COUNT; i++) {
                CHECK_INT(*((bool *)((char *)&out + offsets[i])), set >> i & 1);
            }
            jobwire_spec_free(&test_mem, &out);
        }
    }

    make_spec(&spec);
    CHECK_INT(jobwire_encode(&test_mem, &spec, &bytes, &length), 0);
    if (bytes == NULL) {
        return;
    }
    for (unsigned char tag = FIRST; tag < FIRST + COUNT; tag++) {
        CHECK(find_frame(bytes, length, tag, &size) == length);
        CHECK_INT(decode_with(bytes, length, tag, "\1", 1), 0);
        CHECK_INT(decode_with(bytes, length, tag, "\0", 1), EPROTO);
        CHECK_INT(decode_with(bytes, length, tag, "\2", 1), EPROTO);
        CHECK_INT(decode_with(bytes, length, tag, "", 0), EPROTO);
        CHECK_INT(decode_with(bytes, length, tag, "\1\1", 2), EPROTO);
    }
    CHECK_INT(decode_with(bytes, length, UNKNOWN, "\1", 1), EPROTO);
    free(bytes);
    bytes = NULL;
    spec.low_priority_io = true;
    spec.low_priority_background_io = true;
    CHECK_INT(jobwire_encode(&test_mem, &spec, &bytes, &length), 0);
    for (unsigned char tag = FIRST; bytes != NULL && tag < FIRST + COUNT; tag++) {
        CHECK_INT(decode_with(bytes, length, tag, "\1", 1), EPROTO);
    }
    free(bytes);
}

/* What the kernel and libxpc are told: both numbers, or no frame. */
static void test_transactions(void)
{
    enum { TAG = 23 };
    struct jobwire_spec spec;
    struct jobwire_spec out;
    unsigned char *bytes = NULL;
    size_t length = 0;
    size_t size;

    for (int bundle = 0; bundle < 2; bundle++) {
        if (bundle != 0) {
            make_bundle_spec(&spec);
        }
        else {
            make_spec(&spec);
        }
        spec.track_flags = 0x80000003u;
        spec.idle_s = UINT32_MAX;
        CHECK_INT(recode(&spec, &out), 0);
        CHECK_INT(out.track_flags, 0x80000003u);
        CHECK_INT(out.idle_s, UINT32_MAX);
        jobwire_spec_free(&test_mem, &out);
        /* Without transactions nobody can say when it is idle. */
        spec.track_flags = 0;
        CHECK_INT(recode(&spec, &out), 0);
        CHECK(out.track_flags == 0 && out.idle_s == 0);
        jobwire_spec_free(&test_mem, &out);
    }

    CHECK_INT(jobwire_encode(&test_mem, &spec, &bytes, &length), 0);
    if (bytes == NULL) {
        return;
    }
    CHECK(find_frame(bytes, length, TAG, &size) == length);
    CHECK_INT(decode_with(bytes, length, TAG, "\0\0\0\1\0\0\0\0", 8), 0);
    CHECK_INT(decode_with(bytes, length, TAG, "\0\0\0\0\0\0\0\0", 8), EPROTO);
    CHECK_INT(decode_with(bytes, length, TAG, "\0\0\0\1\0\0\0", 7), EPROTO);
    CHECK_INT(decode_with(bytes, length, TAG, "\0\0\0\1\0\0\0\0\0", 9), EPROTO);
    free(bytes);
    bytes = NULL;
    spec.track_flags = 1;
    CHECK_INT(jobwire_encode(&test_mem, &spec, &bytes, &length), 0);
    if (bytes != NULL) {
        CHECK_INT(decode_with(bytes, length, TAG, "\0\0\0\1\0\0\0\0", 8), EPROTO);
    }
    free(bytes);
}

static void test_failure_record(void)
{
    static const char *const bad[] = {
        "nope",
        "JOBFAIL nosuch 1\n",
        "JOBFAIL 3\n",
        "JOBFAIL 3 1",
        "JOBFAIL 3 1\nX",
        "JOBFAIL 3 1 \n",
        "JOBFAIL 3 1 a\033[2Jb\n",
        "JOBFAIL 3 1 two\nlines\n",
        "JOBFAIL 99 1\n",
    };
    char rec[JOBWIRE_FAILURE_MAX];
    char expected[64];
    char reason[JOBWIRE_REASON_MAX];
    char longest[200];
    enum jobwire_step step = JOBWIRE_STEP_REQUEST;
    int err = 0;
    int n;

    n = jobwire_format_failure(JOBWIRE_STEP_USER, EPERM, NULL, rec, sizeof(rec));
    snprintf(expected, sizeof(expected), JOBWIRE_FAIL_PREFIX "%d %d\n", (int)JOBWIRE_STEP_USER,
             EPERM);
    CHECK_INT(n, (int)strlen(expected));
    CHECK(strcmp(rec, expected) == 0);
    CHECK_INT(jobwire_parse_failure((const unsigned char *)rec, strlen(rec), &step, &err, reason),
              0);
    CHECK(step == JOBWIRE_STEP_USER);
    CHECK_INT(err, EPERM);
    CHECK(reason[0] == '\0');

    /* With a reason, and with one that is too long. */
    n = jobwire_format_failure(JOBWIRE_STEP_BUNDLE, EINVAL, "no name (at all)", rec, sizeof(rec));
    CHECK_INT(jobwire_parse_failure((const unsigned char *)rec, (size_t)n, &step, &err, reason), 0);
    CHECK(step == JOBWIRE_STEP_BUNDLE && err == EINVAL);
    CHECK(strcmp(reason, "no name (at all)") == 0);
    memset(longest, 'x', sizeof(longest) - 1);
    longest[sizeof(longest) - 1] = '\0';
    n = jobwire_format_failure(JOBWIRE_STEP_EXEC, 1000000, longest, rec, sizeof(rec));
    CHECK(n > 0 && n < JOBWIRE_FAILURE_MAX);
    CHECK_INT(jobwire_parse_failure((const unsigned char *)rec, (size_t)n, &step, &err, reason), 0);
    CHECK_INT(strlen(reason), JOBWIRE_REASON_MAX - 1);

    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        CHECK(jobwire_parse_failure((const unsigned char *)bad[i], strlen(bad[i]), &step, &err,
                                    reason) != 0);
    }
    /* A NUL ends no record early. */
    CHECK(jobwire_parse_failure((const unsigned char *)"JOBFAIL 3 1\n\0X", 14, &step, &err,
                                reason) != 0);
    CHECK(jobwire_format_failure(JOBWIRE_STEP_USER, EPERM, NULL, rec, 4) < 0);
    CHECK(strcmp(jobwire_step_name(JOBWIRE_STEP_ROOT), "root") == 0);
    CHECK(strcmp(jobwire_step_name(JOBWIRE_STEP_EXEC), "exec") == 0);
    CHECK(strcmp(jobwire_step_name(JOBWIRE_STEP_IO), "io") == 0);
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

static void fuzz_request(const struct jobwire_spec *spec)
{
    struct jobwire_spec out;
    unsigned char *bytes = NULL;
    unsigned char *copy;
    size_t length = 0;
    unsigned state = 0x9e3779b9u;
    unsigned round;

    CHECK_INT(jobwire_encode(&test_mem, spec, &bytes, &length), 0);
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
            CHECK((out.program != NULL) != (out.bundle_path != NULL));
            CHECK((out.service_name != NULL) == (out.bundle_path != NULL));
            CHECK(out.ngroups <= JOBWIRE_MAX_GROUPS);
            jobwire_spec_free(&test_mem, &out);
        }
    }
    free(copy);
    free(bytes);
}

static void test_fuzz(void)
{
    struct jobwire_spec spec;

    make_spec(&spec);
    fuzz_request(&spec);
    spec.low_priority_io = true;
    spec.low_priority_background_io = true;
    spec.track_flags = 3;
    spec.idle_s = 60;
    fuzz_request(&spec);
    make_bundle_spec(&spec);
    fuzz_request(&spec);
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

/* A text of so many bytes that begins with start. */
static char *long_text(const struct alloc *mem, const char *start, size_t length)
{
    char *text = mem->alloc(mem->ctx, length + 1);

    if (text == NULL) {
        abort();
    }
    memset(text, 'x', length);
    memcpy(text, start, strlen(start));
    text[length] = '\0';
    return text;
}

/* Lets the text at *slot grow to at most max, for as long as the definition is taken. */
static void grow(const struct alloc *mem, const struct definition *def, char **slot,
                 const char *start, size_t max)
{
    size_t taken = strlen(start);
    size_t refused = max + 1;

    while (refused - taken > 1) {
        size_t middle = taken + (refused - taken) / 2;

        *slot = long_text(mem, start, middle);
        if (environment_leaves_room(def)) {
            taken = middle;
        }
        else {
            refused = middle;
        }
        mem->free(mem->ctx, *slot);
    }
    *slot = long_text(mem, start, taken);
}

/* Adds texts to a list of the definition until one more is not taken. */
static void fill(const struct alloc *mem, const struct definition *def, char **list, size_t *count,
                 size_t max_count, size_t max_length)
{
    while (*count < max_count) {
        size_t at = (*count)++;
        char start[32];

        snprintf(start, sizeof(start), "/%zu=", at);
        grow(mem, def, &list[at], start, max_length);
        if (!environment_leaves_room(def)) {
            /* Not even one without a value. */
            (*count)--;
            mem->free(mem->ctx, list[at]);
            list[at] = NULL;
            return;
        }
    }
}

/*
 * The largest definition and the most variables that launchd takes, sent as posix.c sends
 * them. many: as many strings as there can be, else as long ones.
 */
static void test_largest(bool many)
{
    static const char *const starts[] = {"/program", "/working", "/root", "/in", "/out", "/err"};
    struct fake_platform f;
    struct domain domain;
    struct service service;
    struct definition *def = &service.def;
    struct spawn_request req;
    struct jobwire_spec spec;
    struct jobwire_spec out;
    struct alloc mem;
    unsigned char *bytes = NULL;
    size_t length = 0;
    size_t nvariables = many ? ENVIRONMENT_VARIABLES_MAX : 4;
    size_t count = 0;
    char *value;

    fake_platform_init(&f);
    mem = platform_alloc(&f.p);
    domain_init_system(&domain);
    memset(&service, 0, sizeof(service));
    service.domain = &domain;
    memset(def->label, 'l', sizeof(def->label) - 1);

    /* The variables of the domain, until not one byte more goes in. */
    value = long_text(&mem, "", JOBWIRE_MAX_STRING);
    for (size_t i = 0; i < nvariables; i++) {
        size_t most = (ENVIRONMENT_TOTAL_MAX - domain.environment.bytes) / (nvariables - i);
        char name[32];
        size_t around = (size_t)snprintf(name, sizeof(name), "D%zu", i) + 2;

        if (most > JOBWIRE_MAX_STRING + 1) {
            most = JOBWIRE_MAX_STRING + 1;
        }
        value[most - around] = '\0';
        CHECK_INT(environment_set(&domain.environment, &mem, name, value), 0);
        value[most - around] = 'x';
    }
    mem.free(mem.ctx, value);
    CHECK_INT(domain.environment.bytes, ENVIRONMENT_TOTAL_MAX);

    def->argv = mem.alloc(mem.ctx, MAX_ARGV * sizeof(char *));
    def->envp = mem.alloc(mem.ctx, (MAX_ENV + 1) * sizeof(char *));
    memset(def->argv, 0, MAX_ARGV * sizeof(char *));
    memset(def->envp, 0, (MAX_ENV + 1) * sizeof(char *));
    {
        char **const paths[] = {&def->program,    &def->working_directory, &def->root_directory,
                                &def->stdin_path, &def->stdout_path,       &def->stderr_path};
        const size_t share =
            JOBWIRE_DEFINITION_BYTES / (MAX_ARGV + MAX_ENV) - 2 * JOBWIRE_STRING_BYTES;

        for (size_t i = 0; i < sizeof(paths) / sizeof(paths[0]); i++) {
            *paths[i] = long_text(&mem, starts[i], strlen(starts[i]));
        }
        fill(&mem, def, def->argv, &def->nargv, MAX_ARGV - 1, many ? share : MAX_STRING - 1);
        fill(&mem, def, def->envp, &def->nenvp, MAX_ENV, many ? share : MAX_STRING - 1);
    }
    CHECK(environment_leaves_room(def));
    CHECK(!many || (def->nargv == MAX_ARGV - 1 && def->nenvp == MAX_ENV));

    CHECK_INT(spawn_request_build(&f.p, &service, &req), 0);
    memset(&spec, 0, sizeof(spec));
    spec.program = req.program;
    spec.argv = (const char *const *)req.argv;
    spec.envp = (const char *const *)req.envp;
    spec.working_directory = req.working_directory;
    spec.root_directory = req.root_directory;
    spec.stdin_path = req.stdin_path;
    spec.stdout_path = req.stdout_path;
    spec.stderr_path = req.stderr_path;
    CHECK_INT(jobwire_encode(&test_mem, &spec, &bytes, &length), 0);
    if (bytes != NULL) {
        CHECK(length <= JOBWIRE_MAX_BYTES && length > JOBWIRE_MAX_BYTES / 100 * 90);
        CHECK_INT(jobwire_decode(&test_mem, bytes, length, &out), 0);
        while (out.envp != NULL && out.envp[count] != NULL) {
            CHECK(strcmp(out.envp[count], req.envp[count]) == 0);
            count++;
        }
        CHECK(req.envp[count] == NULL && count > nvariables + def->nenvp);
        /* xnu counts a pointer and a NUL for each. */
        for (length = 0; count-- > 0;) {
            length += strlen(req.envp[count]) + 1 + sizeof(char *);
        }
        for (size_t i = 0; i < def->nargv; i++) {
            length += strlen(def->argv[i]) + 1 + sizeof(char *);
        }
        CHECK(length < JOBWIRE_MAX_BYTES);
        jobwire_spec_free(&test_mem, &out);
        free(bytes);
    }
    spawn_request_free(&mem, &req);
    definition_free(&mem, def);
    domain_free(&mem, &domain);
    CHECK_INT(f.live, 0);
    fake_platform_free(&f);
}

/* The place of a frame's bytes in a request: the frame that holds `text` and nothing else. */
static unsigned char *frame_of(unsigned char *bytes, size_t length, const char *text)
{
    size_t size = strlen(text);

    for (size_t at = 9; at + size <= length; at++) {
        const unsigned char *n = bytes + at - 4;

        if (memcmp(bytes + at, text, size) == 0 &&
            ((uint32_t)n[0] | (uint32_t)n[1] << 8 | (uint32_t)n[2] << 16 | (uint32_t)n[3] << 24) ==
                size) {
            return bytes + at;
        }
    }
    return NULL;
}

/* Each limit of the wire: what is at it passes, and one more does not. */
static void test_at_the_limits(void)
{
    static const char *many[JOBWIRE_MAX_ARGS + 2];
    static char text[JOBWIRE_MAX_STRING + 2];
    struct jobwire_spec spec;
    struct jobwire_spec out;
    unsigned char *bytes = NULL;
    unsigned char *more;
    unsigned char *frame;
    size_t length = 0;
    size_t count;

    /* Arguments. */
    make_spec(&spec);
    for (size_t i = 0; i < JOBWIRE_MAX_ARGS + 1; i++) {
        many[i] = i == 0 ? "first-argument" : "a";
    }
    spec.argv = many;
    CHECK_INT(jobwire_encode(&test_mem, &spec, &bytes, &length), E2BIG);
    many[JOBWIRE_MAX_ARGS] = NULL;
    CHECK_INT(jobwire_encode(&test_mem, &spec, &bytes, &length), 0);
    CHECK_INT(jobwire_decode(&test_mem, bytes, length, &out), 0);
    for (count = 0; out.argv != NULL && out.argv[count] != NULL; count++) {
    }
    CHECK_INT(count, JOBWIRE_MAX_ARGS);
    jobwire_spec_free(&test_mem, &out);
    /* One more than the encoder writes: the first argument's frame twice. */
    frame = frame_of(bytes, length, "first-argument");
    CHECK(frame != NULL);
    if (frame != NULL) {
        size_t size = 5 + strlen("first-argument");
        size_t at = (size_t)(frame - bytes) - 5;

        more = malloc(length + size);
        memcpy(more, bytes, at + size);
        memcpy(more + at + size, bytes + at, length - at);
        CHECK(jobwire_decode(&test_mem, more, length + size, &out) != 0);
        free(more);
    }
    test_free(NULL, bytes);

    /* A string. */
    make_spec(&spec);
    memset(text, 'w', JOBWIRE_MAX_STRING + 1);
    text[0] = '/';
    spec.working_directory = text;
    CHECK_INT(jobwire_encode(&test_mem, &spec, &bytes, &length), E2BIG);
    text[JOBWIRE_MAX_STRING] = '\0';
    CHECK_INT(jobwire_encode(&test_mem, &spec, &bytes, &length), 0);
    CHECK_INT(jobwire_decode(&test_mem, bytes, length, &out), 0);
    CHECK(out.working_directory != NULL && strlen(out.working_directory) == JOBWIRE_MAX_STRING);
    jobwire_spec_free(&test_mem, &out);
    frame = frame_of(bytes, length, text);
    CHECK(frame != NULL);
    if (frame != NULL) {
        size_t at = (size_t)(frame - bytes);
        uint32_t size = JOBWIRE_MAX_STRING + 1;

        more = malloc(length + 1);
        memcpy(more, bytes, at);
        more[at] = 'w';
        memcpy(more + at + 1, bytes + at, length - at);
        more[at - 4] = (unsigned char)size;
        more[at - 3] = (unsigned char)(size >> 8);
        more[at - 2] = (unsigned char)(size >> 16);
        more[at - 1] = (unsigned char)(size >> 24);
        CHECK(jobwire_decode(&test_mem, more, length + 1, &out) != 0);
        free(more);
    }
    test_free(NULL, bytes);

    /* A request cut anywhere, in a block of just its size: no byte after it is read. */
    make_spec(&spec);
    CHECK_INT(jobwire_encode(&test_mem, &spec, &bytes, &length), 0);
    for (size_t cut = 0; cut < length; cut++) {
        more = malloc(cut != 0 ? cut : 1);
        memcpy(more, bytes, cut);
        CHECK(jobwire_decode(&test_mem, more, cut, &out) != 0);
        free(more);
    }
    test_free(NULL, bytes);
}

void run_jobwire_tests(void)
{
    test_largest(false);
    test_largest(true);
    test_roundtrip();
    test_rejections();
    test_at_the_limits();
    test_bundle_roundtrip();
    test_bundle_encode_rejections();
    test_bundle_decode_rejections();
    test_bundle_no_memory();
    test_flags();
    test_transactions();
    test_failure_record();
    test_write_deadline();
    test_pipe();
    test_fuzz();
}
